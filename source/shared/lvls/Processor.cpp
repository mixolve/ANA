#include "Processor.h"

#include <algorithm>
#include <cmath>
#include <chrono>

namespace ana::lvls
{
namespace
{
constexpr float loudnessFrameStepSeconds = 0.1f;
constexpr float absoluteLoudnessGate = -70.0f;
constexpr float loudnessHistogramLow = -70.0f;
constexpr float loudnessHistogramStep = 0.1f;
constexpr float aes17RmsReferenceOffset = 3.01029995664f;
constexpr float midSideCompensationGain = 0.5f;
constexpr size_t loudnessRangeFrameStride = 10;

float decibels(const float gain) noexcept
{
    return juce::Decibels::gainToDecibels(std::max(gain, 1.0e-6f), LvlsProcessor::minimumDecibels);
}

float powerDecibels(const float power) noexcept
{
    return power > 1.0e-12f ? 10.0f * std::log10(power) : LvlsProcessor::minimumDecibels;
}

float lufsFromPower(const float power) noexcept
{
    return juce::jmax(LvlsProcessor::minimumDecibels, -0.691f + powerDecibels(power));
}

void configureHighShelf(LvlsProcessor::Biquad& filter,
                        const double sampleRate,
                        const double frequency,
                        const double quality,
                        const double gainDecibels) noexcept
{
    const auto k = std::tan(juce::MathConstants<double>::pi * frequency / sampleRate);
    const auto highFrequencyGain = std::pow(10.0, gainDecibels / 20.0);
    const auto transitionGain = std::pow(highFrequencyGain, 0.499666774155);
    const auto denominator = 1.0 + k / quality + k * k;

    filter.b0 = static_cast<float>((highFrequencyGain + transitionGain * k / quality + k * k)
                                   / denominator);
    filter.b1 = static_cast<float>(2.0 * (k * k - highFrequencyGain) / denominator);
    filter.b2 = static_cast<float>((highFrequencyGain - transitionGain * k / quality + k * k)
                                   / denominator);
    filter.a1 = static_cast<float>(2.0 * (k * k - 1.0) / denominator);
    filter.a2 = static_cast<float>((1.0 - k / quality + k * k) / denominator);
    filter.reset();
}

void configureHighPass(LvlsProcessor::Biquad& filter,
                       const double sampleRate,
                       const double frequency,
                       const double quality) noexcept
{
    const auto k = std::tan(juce::MathConstants<double>::pi * frequency / sampleRate);
    const auto denominator = 1.0 + k / quality + k * k;

    // BS.1770 specifies a unity-normalised double zero at DC for this stage.
    filter.b0 = 1.0f;
    filter.b1 = -2.0f;
    filter.b2 = 1.0f;
    filter.a1 = static_cast<float>(2.0 * (k * k - 1.0) / denominator);
    filter.a2 = static_cast<float>((1.0 - k / quality + k * k) / denominator);
    filter.reset();
}
}

float LvlsProcessor::Biquad::process(const float input) noexcept
{
    const auto output = b0 * input + z1;
    z1 = b1 * input - a1 * output + z2;
    z2 = b2 * input - a2 * output;
    return output;
}

void LvlsProcessor::prepare(const double newSampleRate, const int maximumBlockSamples) noexcept
{
    sampleRate = std::max(1.0, newSampleRate);
    measuredBatches = 0;
    serialTaskMicroseconds = parallelTaskMicroseconds = 0.0;
    useThreadPool = true;
    loudnessFrameSampleCount = static_cast<uint32_t>(std::max(1.0, std::round(sampleRate * loudnessFrameStepSeconds)));
    const auto maximumRmsWindowSamples = static_cast<size_t>(std::ceil(sampleRate * 3.0));
    for (auto& history : rmsPowerHistory)
        history.assign(maximumRmsWindowSamples, 0.0f);
    for (auto& meter : loudness)
        meter.loudnessPowerHistory.resize(maximumRmsWindowSamples);
    positiveHalfWavePowerHistory.assign(maximumRmsWindowSamples, 0.0);
    negativeHalfWavePowerHistory.assign(maximumRmsWindowSamples, 0.0);
    momentaryWindowSamples = static_cast<size_t>(std::max(1.0, std::round(sampleRate * 0.4)));
    shortTermWindowSamples = static_cast<size_t>(std::max(1.0, std::round(sampleRate * 3.0)));
    const auto oversamplingStages = sampleRate < 96000.0 ? size_t { 2 }
        : sampleRate < 192000.0 ? size_t { 1 } : size_t { 0 };
    truePeakOversampler = std::make_unique<juce::dsp::Oversampling<float>>(
        2, oversamplingStages,
        juce::dsp::Oversampling<float>::filterHalfBandFIREquiripple, true, true);
    truePeakMaximumInputBlockSamples = static_cast<size_t>(std::max(1, maximumBlockSamples));
    truePeakOversampler->initProcessing(truePeakMaximumInputBlockSamples);
    configureKWeighting();
    reset();
}

void LvlsProcessor::Loudness::reset() noexcept
{
    publishedMomentaryLufs.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    publishedShortTermLufs.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    publishedIntegratedLufs.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    publishedMomentaryMaximumLufs.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    publishedShortTermMaximumLufs.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    publishedIntegratedMaximumLufs.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    momentaryPowerSum = 0.0;
    shortTermPowerSum = 0.0;
    momentaryLufsPower = 0.0f;
    shortTermLufsPower = 0.0f;
    integratedLoudnessEnergies.fill(0.0);
    integratedLoudnessCounts.fill(0);
}

void LvlsProcessor::reset() noexcept
{
    for (auto& filter : highShelves)
        filter.reset();
    for (auto& filter : highPasses)
        filter.reset();
    if (truePeakOversampler != nullptr)
        truePeakOversampler->reset();
    for (auto& value : publishedPeakDecibels)
        value.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    publishedPositiveHalfWavePercent.store(-1.0f, std::memory_order_relaxed);
    publishedHalfWaveRmsDifference.store(0.0f, std::memory_order_relaxed);
    for (auto& value : publishedWholeRmsDecibels)
        value.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    wholeRmsPowerSums.fill(0.0);
    wholeRmsSampleCount = 0;
    wholePositiveHalfWavePowerSum = 0.0;
    wholeNegativeHalfWavePowerSum = 0.0;
    negativeHalfWavePowerSum = 0.0;
    std::fill(negativeHalfWavePowerHistory.begin(), negativeHalfWavePowerHistory.end(), 0.0);
    positiveHalfWavePowerSum = 0.0;
    std::fill(positiveHalfWavePowerHistory.begin(), positiveHalfWavePowerHistory.end(), 0.0);
    for (auto& value : publishedRmsDecibels)
        value.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    for (auto& value : publishedPeakMaximumDecibels)
        value.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    for (auto& value : publishedPeakHoldDecibels)
        value.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    for (auto& value : publishedRmsMaximumDecibels)
        value.store(LvlsProcessor::minimumDecibels, std::memory_order_relaxed);
    publishedLoudnessRange.store(0.0f, std::memory_order_relaxed);
    for (auto& history : rmsPowerHistory)
        std::fill(history.begin(), history.end(), 0.0f);
    rmsPowerSums.fill(0.0);
    for (auto& meter : loudness)
        meter.reset();
    for (auto& gain : readoutPeakGains)
        gain.store(0.0f, std::memory_order_relaxed);
    peakGains.fill(0.0f);
    peakHoldGains.fill(0.0f);
    peakHoldSamplesRemaining.fill(0);
    rmsPowerWriteCount = 0;
    rmsWindowSamples = 1;
    loudnessPowerWriteCount = 0;
    loudnessRangeEnergies.fill(0.0);
    loudnessRangeCounts.fill(0);
    integratedFrameWriteCount = 0;
    pendingLoudnessFrameSamples = 0;
    resetEpoch.fetch_add(1, std::memory_order_release);
    revision.fetch_add(1, std::memory_order_release);
}

void LvlsProcessor::requestClear() noexcept
{
    clearRequested.store(true, std::memory_order_release);
    // Let open readout views clear their held numbers immediately, even if
    // the host is stopped and no audio callback follows yet.
    resetEpoch.fetch_add(1, std::memory_order_release);
    revision.fetch_add(1, std::memory_order_release);
}

void LvlsProcessor::setFrozen(const bool shouldFreeze) noexcept
{
    frozen.store(shouldFreeze, std::memory_order_release);
}

bool LvlsProcessor::isFrozen() const noexcept
{
    return frozen.load(std::memory_order_acquire);
}

void LvlsProcessor::processBlock(const juce::AudioBuffer<float>& buffer,
                                       const float rmsWindowMilliseconds,
                                       const float peakHoldMilliseconds,
                                       const bool holdOnTransportStop,
                                       const ProcessingOptions options) noexcept
{
    if (clearRequested.exchange(false, std::memory_order_acq_rel))
        reset();

    if (frozen.load(std::memory_order_acquire) || sampleRate <= 0.0
        || buffer.getNumSamples() <= 0 || buffer.getNumChannels() <= 0)
        return;

    const auto meters = std::span(loudness).first(options.metrics ? loudness.size() : displayChannelCount);
    const auto processLoudnessSignal = options.loudness || options.metrics;
    const auto processRmsSignal = options.peakRms || options.metrics || options.wholeDuration;
    if (! processRmsSignal && ! processLoudnessSignal)
        return;

    if (holdOnTransportStop)
    {
        auto hasSignal = false;
        for (int channel = 0; channel < std::min(2, buffer.getNumChannels()); ++channel)
            hasSignal = hasSignal || buffer.getMagnitude(channel, 0, buffer.getNumSamples()) > 1.0e-7f;
        if (! hasSignal)
            return;
    }

    const auto sampleCount = buffer.getNumSamples();
    const auto previousIntegratedFrameCount = integratedFrameWriteCount;
    bool loudnessRangeChanged = false;
    const auto channelCount = std::min(2, buffer.getNumChannels());
    std::array<float, 4> blockPeaks {};
    if (options.peakRms && truePeakOversampler != nullptr)
    {
        // JUCE Oversampling has a fixed prepared block capacity; chunk oversized callbacks.
        const juce::dsp::AudioBlock<const float> inputBlock(buffer);
        size_t inputOffset = 0;
        const auto maximumChunk = std::max<size_t>(1, truePeakMaximumInputBlockSamples);
        while (inputOffset < inputBlock.getNumSamples())
        {
            const auto chunkSamples = std::min(maximumChunk,
                                               inputBlock.getNumSamples() - inputOffset);
            const auto inputChunk = inputBlock.getSubBlock(inputOffset, chunkSamples);
            const auto oversampled = truePeakOversampler->processSamplesUp(inputChunk);
            for (int channel = 0; channel < channelCount; ++channel)
            {
                const auto range = juce::FloatVectorOperations::findMinAndMax(
                    oversampled.getChannelPointer(static_cast<size_t>(channel)),
                    static_cast<int>(oversampled.getNumSamples()));
                blockPeaks[static_cast<size_t>(channel)] = std::max(
                    blockPeaks[static_cast<size_t>(channel)],
                    std::max(std::abs(range.getStart()), std::abs(range.getEnd())));
            }

            const auto* left = oversampled.getChannelPointer(0);
            const auto* right = channelCount > 1 ? oversampled.getChannelPointer(1) : left;
            for (size_t sample = 0; sample < oversampled.getNumSamples(); ++sample)
            {
                blockPeaks[2] = std::max(blockPeaks[2],
                    std::abs(midSideCompensationGain * (left[sample] + right[sample])));
                blockPeaks[3] = std::max(blockPeaks[3],
                    std::abs(midSideCompensationGain * (left[sample] - right[sample])));
            }

            inputOffset += chunkSamples;
        }

        // The analyser exposes stereo L/R meters for mono input as well.
        // RMS already mirrors the mono channel; mirror its true peak too.
        if (channelCount == 1)
            blockPeaks[1] = blockPeaks[0];
    }
    const auto maximumRmsWindowSamples = rmsPowerHistory[0].size();
    const auto requestedRmsWindowSamples = static_cast<size_t>(juce::jlimit(
        1, static_cast<int>(maximumRmsWindowSamples),
        juce::roundToInt(sampleRate * juce::jlimit(minimumRmsWindowMilliseconds, maximumRmsWindowMilliseconds,
                                          rmsWindowMilliseconds) * 0.001f)));
    if (processRmsSignal && requestedRmsWindowSamples != rmsWindowSamples)
    {
        for (auto& history : rmsPowerHistory)
            std::fill(history.begin(), history.end(), 0.0f);
        rmsPowerSums.fill(0.0);
        rmsPowerWriteCount = 0;
        positiveHalfWavePowerSum = 0.0;
        negativeHalfWavePowerSum = 0.0;
        std::fill(negativeHalfWavePowerHistory.begin(), negativeHalfWavePowerHistory.end(), 0.0);
        std::fill(positiveHalfWavePowerHistory.begin(), positiveHalfWavePowerHistory.end(), 0.0);
        rmsWindowSamples = requestedRmsWindowSamples;
    }

    for (int sample = 0; sample < sampleCount; ++sample)
    {
        const auto left = buffer.getSample(0, sample);
        const auto right = channelCount > 1 ? buffer.getSample(1, sample) : left;
        const std::array<float, 4> lvlsSamples {
            left, right,
            midSideCompensationGain * (left + right),
            midSideCompensationGain * (left - right)
        };
        if (processRmsSignal)
        {
            const auto historyIndex = rmsPowerWriteCount % maximumRmsWindowSamples;
            const auto hasFullRmsWindow = rmsPowerWriteCount >= rmsWindowSamples;
            const auto expiredIndex = (rmsPowerWriteCount + maximumRmsWindowSamples - rmsWindowSamples)
                % maximumRmsWindowSamples;
            for (size_t index = 0; index < lvlsSamples.size(); ++index)
            {
                const auto power = lvlsSamples[index] * lvlsSamples[index];
                const auto expiredPower = hasFullRmsWindow ? rmsPowerHistory[index][expiredIndex] : 0.0f;
                rmsPowerHistory[index][historyIndex] = power;
                rmsPowerSums[index] += static_cast<double>(power) - static_cast<double>(expiredPower);
                if (options.wholeDuration)
                    wholeRmsPowerSums[index] += static_cast<double>(lvlsSamples[index]) * lvlsSamples[index];
            }
            if (options.wholeDuration)
                ++wholeRmsSampleCount;
            if (options.metrics)
            {
                const auto positivePower = (left > 0.0f ? static_cast<double>(left) * left : 0.0)
                    + (right > 0.0f ? static_cast<double>(right) * right : 0.0);
                const auto negativePower = (left < 0.0f ? static_cast<double>(left) * left : 0.0)
                    + (right < 0.0f ? static_cast<double>(right) * right : 0.0);
                if (options.wholeDuration)
                {
                    wholePositiveHalfWavePowerSum += positivePower;
                    wholeNegativeHalfWavePowerSum += negativePower;
                }
                else
                {
                    const auto expiredPositive = hasFullRmsWindow ? positiveHalfWavePowerHistory[expiredIndex] : 0.0;
                    const auto expiredNegative = hasFullRmsWindow ? negativeHalfWavePowerHistory[expiredIndex] : 0.0;
                    positiveHalfWavePowerHistory[historyIndex] = positivePower;
                    negativeHalfWavePowerHistory[historyIndex] = negativePower;
                    positiveHalfWavePowerSum += positivePower - expiredPositive;
                    negativeHalfWavePowerSum += negativePower - expiredNegative;
                }
            }
        }
        if (processLoudnessSignal)
        {
            const auto weight = [this](size_t index, float input)
            {
                return static_cast<double>(highPasses[index].process(highShelves[index].process(input)));
            };
            const auto weightedLeft = weight(0, left);
            const auto weightedRight = channelCount > 1 ? weight(1, right) : weightedLeft;
            const auto channelEnergy = [&](size_t index)
            {
                if (index == 0)
                    return weightedLeft * weightedLeft + (channelCount > 1 ? weightedRight * weightedRight : 0.0);
                if (index == 3) return weightedLeft * weightedLeft;
                if (index == 4) return weightedRight * weightedRight;
                if (index >= displayChannelCount)
                {
                    // Split before K-weighting. Each polarity has its own stereo filter state.
                    const bool positive = index == displayChannelCount;
                    const auto filterIndex = positive ? size_t{2} : size_t{4};
                    const auto hwLeft = weight(filterIndex, positive ? std::max(left, 0.0f) : std::min(left, 0.0f));
                    const auto hwRight = channelCount > 1
                        ? weight(filterIndex + 1, positive ? std::max(right, 0.0f) : std::min(right, 0.0f))
                        : 0.0;
                    return hwLeft * hwLeft + hwRight * hwRight;
                }
                const auto signal = midSideCompensationGain * (index == 1 ? weightedLeft + weightedRight
                                                                         : weightedLeft - weightedRight);
                return signal * signal;
            };
            const auto loudnessHistorySize = loudness.front().loudnessPowerHistory.size();
            const auto loudnessHistoryIndex = loudnessPowerWriteCount % loudnessHistorySize;
            const auto expiredMomentaryIndex = (loudnessPowerWriteCount + loudnessHistorySize
                - momentaryWindowSamples) % loudnessHistorySize;
            const auto expiredShortTermIndex = (loudnessPowerWriteCount + loudnessHistorySize
                - shortTermWindowSamples) % loudnessHistorySize;
            for (size_t index = 0; index < meters.size(); ++index)
            {
                auto& meter = meters[index];
                const auto energy = channelEnergy(index);
                auto& history = meter.loudnessPowerHistory;
                const auto expiredMomentary = loudnessPowerWriteCount >= momentaryWindowSamples
                    ? history[expiredMomentaryIndex] : 0.0f;
                const auto expiredShortTerm = loudnessPowerWriteCount >= shortTermWindowSamples
                    ? history[expiredShortTermIndex] : 0.0f;
                history[loudnessHistoryIndex] = static_cast<float>(energy);
                meter.momentaryPowerSum += energy - expiredMomentary;
                meter.shortTermPowerSum += energy - expiredShortTerm;
            }
            ++loudnessPowerWriteCount;

            ++pendingLoudnessFrameSamples;
            if (pendingLoudnessFrameSamples >= loudnessFrameSampleCount)
            {
                updateRollingLoudnessPowers(meters);
                loudnessRangeChanged |= publishLoudnessFrame(meters, options.metrics);
            }
        }
        if (processRmsSignal)
            ++rmsPowerWriteCount;
    }
    if (processLoudnessSignal)
        updateRollingLoudnessPowers(meters);

    if (options.peakRms)
    {
        const auto durationSeconds = static_cast<float>(sampleCount / sampleRate);
        const auto peakRelease = std::pow(10.0f, -durationSeconds);
        const auto peakHoldSamples = static_cast<uint64_t>(std::max(
            0.0, std::round(sampleRate * juce::jlimit(minimumPeakHoldMilliseconds, maximumPeakHoldMilliseconds,
                                           peakHoldMilliseconds) * 0.001)));
        for (size_t index = 0; index < blockPeaks.size(); ++index)
        {
            peakGains[index] = std::max(blockPeaks[index], peakGains[index] * peakRelease);
            if (blockPeaks[index] >= peakHoldGains[index])
            {
                peakHoldGains[index] = blockPeaks[index];
                peakHoldSamplesRemaining[index] = peakHoldSamples;
            }
            else if (peakHoldSamplesRemaining[index] > static_cast<uint64_t>(sampleCount))
            {
                peakHoldSamplesRemaining[index] -= static_cast<uint64_t>(sampleCount);
            }
            else
            {
                peakHoldSamplesRemaining[index] = 0;
                peakHoldGains[index] = peakGains[index];
            }
        }

        // Capture actual per-block oversampled peaks independently of meter
        // release/hold. A lock-free maximum/exchange lets the UI aggregate
        // every block, including peaks between two 30 Hz repaints.
        for (size_t channel = 0; channel < blockPeaks.size(); ++channel)
        {
            auto oldGain = readoutPeakGains[channel].load(std::memory_order_relaxed);
            while (blockPeaks[channel] > oldGain
                   && ! readoutPeakGains[channel].compare_exchange_weak(
                       oldGain, blockPeaks[channel], std::memory_order_acq_rel,
                       std::memory_order_relaxed)) {}
            const auto peakDecibels = decibels(peakGains[channel]);
            publishedPeakDecibels[channel].store(peakDecibels, std::memory_order_release);
            publishedPeakHoldDecibels[channel].store(decibels(peakHoldGains[channel]),
                                                      std::memory_order_release);
            publishedPeakMaximumDecibels[channel].store(std::max(
                peakDecibels, publishedPeakMaximumDecibels[channel].load(std::memory_order_relaxed)),
                std::memory_order_release);
            const auto rmsSampleCount = std::max<size_t>(1,
                std::min(rmsPowerWriteCount, rmsWindowSamples));
            // AES-17 RMS reference: a full-scale sine reads 0 dB.
            const auto rmsDecibels = juce::jmax(LvlsProcessor::minimumDecibels,
                powerDecibels(static_cast<float>(rmsPowerSums[channel]
                    / static_cast<double>(rmsSampleCount))) + aes17RmsReferenceOffset);
            publishedRmsDecibels[channel].store(rmsDecibels, std::memory_order_release);
            publishedRmsMaximumDecibels[channel].store(std::max(
                rmsDecibels, publishedRmsMaximumDecibels[channel].load(std::memory_order_relaxed)),
                std::memory_order_release);
        }
    }
    if (options.wholeDuration && wholeRmsSampleCount > 0)
        for (size_t channel = 0; channel < wholeRmsPowerSums.size(); ++channel)
        {
            const auto power = wholeRmsPowerSums[channel] / static_cast<double>(wholeRmsSampleCount);
            const auto level = power > 0.0
                ? static_cast<float>(10.0 * std::log10(power)) + aes17RmsReferenceOffset
                : minimumDecibels;
            publishedWholeRmsDecibels[channel].store(std::max(minimumDecibels, level), std::memory_order_release);
        }
    if (options.metrics)
    {
        const auto positive = std::max(0.0, options.wholeDuration
            ? wholePositiveHalfWavePowerSum : positiveHalfWavePowerSum);
        const auto negative = std::max(0.0, options.wholeDuration
            ? wholeNegativeHalfWavePowerSum : negativeHalfWavePowerSum);
        const auto total = positive + negative;
        // Signed difference in percentage points, HW+ minus HW-.
        const auto difference = total > 0.0
            ? static_cast<float>(100.0 * (positive - negative) / total) : 0.0f;
        publishedHalfWaveRmsDifference.store(difference, std::memory_order_release);
        publishedPositiveHalfWavePercent.store(total > 0.0
            ? static_cast<float>(std::clamp(100.0 * positive / total, 0.0, 100.0)) : -1.0f,
            std::memory_order_release);
    }
    if (processLoudnessSignal && integratedFrameWriteCount != previousIntegratedFrameCount
        && loudnessPowerWriteCount >= momentaryWindowSamples)
        updateIntegrated(static_cast<uint32_t>(meters.size()), sampleCount);
    if (options.loudness)
        for (auto& meter : meters)
            meter.publish(loudnessPowerWriteCount >= momentaryWindowSamples,
                          loudnessPowerWriteCount >= shortTermWindowSamples);
    if (loudnessRangeChanged)
        publishedLoudnessRange.store(getLoudnessRange(), std::memory_order_release);

    revision.fetch_add(1, std::memory_order_release);
}

void LvlsProcessor::setThreadPool(void* context, RequestTasks request) noexcept
{
    threadPoolContext = context;
    requestTasks = request;
}

void LvlsProcessor::updateIntegrated(uint32_t tasks, int samples) noexcept
{
    constexpr int minimumParallelBlockSamples = 1024;
    constexpr unsigned int calibrationBatches = 8;
    const auto eligible = samples >= minimumParallelBlockSamples && requestTasks != nullptr && useThreadPool;
    const auto measuring = eligible && measuredBatches < calibrationBatches;
    const auto tryParallel = eligible && (!measuring || measuredBatches % 2 != 0);
    const auto start = measuring ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    const auto executed = tryParallel && requestTasks(threadPoolContext, tasks);
    if (!executed)
        for (uint32_t task = 0; task < tasks; ++task)
            runIntegratedTask(task);

    if (tryParallel && !executed)
    {
        useThreadPool = false;
        return;
    }

    if (measuring)
    {
        const auto elapsed = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count();
        (executed ? parallelTaskMicroseconds : serialTaskMicroseconds) += elapsed;
        if (++measuredBatches == calibrationBatches)
            useThreadPool = parallelTaskMicroseconds < serialTaskMicroseconds * 0.9;
    }
}

void LvlsProcessor::runIntegratedTask(uint32_t task) noexcept
{
    if (task < loudness.size())
    {
        auto& meter = loudness[task];
        meter.publishedIntegratedLufs.store(meter.getIntegratedLufs(), std::memory_order_release);
    }
}

void LvlsProcessor::Loudness::publish(bool momentaryReady, bool shortTermReady) noexcept
{
    const auto momentaryLufs = lufsFromPower(momentaryLufsPower);
    const auto shortTermLufs = lufsFromPower(shortTermLufsPower);
    const auto integratedLufs = publishedIntegratedLufs.load(std::memory_order_relaxed);
    publishedMomentaryLufs.store(momentaryLufs, std::memory_order_release);
    publishedShortTermLufs.store(shortTermLufs, std::memory_order_release);
    if (momentaryReady)
        publishedMomentaryMaximumLufs.store(std::max(
            momentaryLufs, publishedMomentaryMaximumLufs.load(std::memory_order_relaxed)),
            std::memory_order_release);
    if (shortTermReady)
        publishedShortTermMaximumLufs.store(std::max(
            shortTermLufs, publishedShortTermMaximumLufs.load(std::memory_order_relaxed)),
            std::memory_order_release);
    if (integratedLufs > LvlsProcessor::minimumDecibels)
        publishedIntegratedMaximumLufs.store(std::max(
            integratedLufs, publishedIntegratedMaximumLufs.load(std::memory_order_relaxed)),
            std::memory_order_release);
}

LvlsProcessor::Values LvlsProcessor::getValues(size_t loudnessChannel) const noexcept
{
    Values values;
    if (clearRequested.load(std::memory_order_acquire))
        return values;
    for (size_t index = 0; index < values.peakDecibels.size(); ++index)
    {
        values.peakDecibels[index] = publishedPeakDecibels[index].load(std::memory_order_acquire);
        values.rmsDecibels[index] = publishedRmsDecibels[index].load(std::memory_order_acquire);
        values.peakMaximumDecibels[index] = publishedPeakMaximumDecibels[index].load(std::memory_order_acquire);
        values.peakHoldDecibels[index] = publishedPeakHoldDecibels[index].load(std::memory_order_acquire);
        values.rmsMaximumDecibels[index] = publishedRmsMaximumDecibels[index].load(std::memory_order_acquire);
        values.wholeRmsDecibels[index] = publishedWholeRmsDecibels[index].load(std::memory_order_acquire);
    }
    values.positiveHalfWavePercent = publishedPositiveHalfWavePercent.load(std::memory_order_acquire);
    values.halfWaveRmsDifference = publishedHalfWaveRmsDifference.load(std::memory_order_acquire);
    const auto& meter = loudness[loudnessChannel < loudness.size() ? loudnessChannel : 0];
    values.momentaryLufs = meter.publishedMomentaryLufs.load(std::memory_order_acquire);
    values.shortTermLufs = meter.publishedShortTermLufs.load(std::memory_order_acquire);
    values.integratedLufs = meter.publishedIntegratedLufs.load(std::memory_order_acquire);
    values.momentaryMaximumLufs = meter.publishedMomentaryMaximumLufs.load(std::memory_order_acquire);
    values.shortTermMaximumLufs = meter.publishedShortTermMaximumLufs.load(std::memory_order_acquire);
    values.integratedMaximumLufs = meter.publishedIntegratedMaximumLufs.load(std::memory_order_acquire);
    const auto integrated = [this](size_t index)
    {
        return loudness[index].publishedIntegratedLufs.load(std::memory_order_acquire);
    };
    values.integratedLR = { integrated(3), integrated(4) };
    values.integratedMS = { integrated(1), integrated(2) };
    values.integratedHW = { integrated(5), integrated(6) };
    values.loudnessRange = publishedLoudnessRange.load(std::memory_order_acquire);
    return values;
}

std::array<float, 4> LvlsProcessor::consumeReadoutPeakGains() noexcept
{
    std::array<float, 4> result {};
    for (size_t channel = 0; channel < result.size(); ++channel)
        result[channel] = readoutPeakGains[channel].exchange(0.0f, std::memory_order_acq_rel);
    return result;
}

uint64_t LvlsProcessor::getResetEpoch() const noexcept
{
    return resetEpoch.load(std::memory_order_acquire);
}

uint64_t LvlsProcessor::getRevision() const noexcept
{
    return revision.load(std::memory_order_acquire);
}

void LvlsProcessor::configureKWeighting() noexcept
{
    for (auto& filter : highShelves)
        configureHighShelf(filter, sampleRate, 1681.97445095553, 0.7071752369554196, 3.999843853973347);
    for (auto& filter : highPasses)
        configureHighPass(filter, sampleRate, 38.13547087602444, 0.5003270373238773);
}

void LvlsProcessor::updateRollingLoudnessPowers(std::span<Loudness> meters) noexcept
{
    for (auto& meter : meters)
    {
        meter.momentaryLufsPower = loudnessPowerWriteCount >= momentaryWindowSamples
            ? static_cast<float>(meter.momentaryPowerSum / static_cast<double>(momentaryWindowSamples))
            : 0.0f;
        meter.shortTermLufsPower = loudnessPowerWriteCount >= shortTermWindowSamples
            ? static_cast<float>(meter.shortTermPowerSum / static_cast<double>(shortTermWindowSamples))
            : 0.0f;
    }
}

bool LvlsProcessor::publishLoudnessFrame(std::span<Loudness> meters, bool includeMetrics) noexcept
{
    pendingLoudnessFrameSamples = 0;
    ++integratedFrameWriteCount;
    if (loudnessPowerWriteCount >= momentaryWindowSamples)
    {
        for (auto& meter : meters)
        {
            addLoudnessBlock(meter.momentaryLufsPower, meter.integratedLoudnessEnergies,
                             meter.integratedLoudnessCounts);
        }
    }

    return includeMetrics && loudnessPowerWriteCount >= shortTermWindowSamples
        && integratedFrameWriteCount % loudnessRangeFrameStride == 0
        && addLoudnessBlock(loudness.front().shortTermLufsPower,
                            loudnessRangeEnergies, loudnessRangeCounts);
}

bool LvlsProcessor::addLoudnessBlock(
    const float power,
    std::array<double, loudnessHistogramBinCount>& energies,
    std::array<uint64_t, loudnessHistogramBinCount>& counts) noexcept
{
    const auto blockLufs = lufsFromPower(power);
    if (blockLufs < absoluteLoudnessGate)
        return false;

    const auto index = juce::jlimit(0, static_cast<int>(loudnessHistogramBinCount) - 1,
        juce::roundToInt((blockLufs - loudnessHistogramLow) / loudnessHistogramStep));
    energies[static_cast<size_t>(index)] += power;
    ++counts[static_cast<size_t>(index)];
    return true;
}

float LvlsProcessor::Loudness::getIntegratedLufs() const noexcept
{
    auto energy = 0.0;
    uint64_t count = 0;
    for (size_t index = 0; index < loudnessHistogramBinCount; ++index)
    {
        energy += integratedLoudnessEnergies[index];
        count += integratedLoudnessCounts[index];
    }

    if (count == 0)
        return LvlsProcessor::minimumDecibels;

    const auto ungatedPower = static_cast<float>(energy / static_cast<double>(count));
    const auto relativeGate = std::max(absoluteLoudnessGate, lufsFromPower(ungatedPower) - 10.0f);
    const auto firstIndex = juce::jlimit(0, static_cast<int>(loudnessHistogramBinCount) - 1,
        static_cast<int>(std::ceil((relativeGate - loudnessHistogramLow) / loudnessHistogramStep)));
    energy = 0.0;
    count = 0;
    for (auto index = firstIndex; index < static_cast<int>(loudnessHistogramBinCount); ++index)
    {
        energy += integratedLoudnessEnergies[static_cast<size_t>(index)];
        count += integratedLoudnessCounts[static_cast<size_t>(index)];
    }

    return count > 0 ? lufsFromPower(static_cast<float>(energy / static_cast<double>(count)))
                     : LvlsProcessor::minimumDecibels;
}

float LvlsProcessor::getLoudnessRange() const noexcept
{
    auto energy = 0.0;
    uint64_t count = 0;
    for (size_t index = 0; index < loudnessHistogramBinCount; ++index)
    {
        energy += loudnessRangeEnergies[index];
        count += loudnessRangeCounts[index];
    }

    if (count == 0)
        return 0.0f;

    const auto relativeGate = std::max(absoluteLoudnessGate,
        lufsFromPower(static_cast<float>(energy / static_cast<double>(count))) - 20.0f);
    const auto firstIndex = juce::jlimit(0, static_cast<int>(loudnessHistogramBinCount) - 1,
        static_cast<int>(std::ceil((relativeGate - loudnessHistogramLow) / loudnessHistogramStep)));
    count = 0;
    for (auto index = firstIndex; index < static_cast<int>(loudnessHistogramBinCount); ++index)
        count += loudnessRangeCounts[static_cast<size_t>(index)];
    if (count == 0)
        return 0.0f;

    const auto percentileIndex = [&] (const double percentile)
    {
        const auto target = static_cast<uint64_t>(std::floor(
            percentile * static_cast<double>(count - 1) + 0.5));
        uint64_t cumulative = 0;
        for (auto index = firstIndex; index < static_cast<int>(loudnessHistogramBinCount); ++index)
        {
            cumulative += loudnessRangeCounts[static_cast<size_t>(index)];
            if (cumulative > target)
                return index;
        }
        return static_cast<int>(loudnessHistogramBinCount) - 1;
    };

    const auto lowIndex = percentileIndex(0.10);
    const auto highIndex = percentileIndex(0.95);
    return std::max(0.0f, static_cast<float>(highIndex - lowIndex) * loudnessHistogramStep);
}

}
