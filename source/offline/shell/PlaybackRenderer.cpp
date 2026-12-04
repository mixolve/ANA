#include "PlaybackRenderer.h"
#include "Analyzer.h"
#include "SourceCatalog.h"
#include "BandlimitedResampler.h"


#include <algorithm>
#include <cmath>
#include <utility>

namespace ana::offline
{
class PlaybackRenderer::SharedReaderThread final : public juce::TimeSliceThread
{
public:
    SharedReaderThread()
        : juce::TimeSliceThread("ANA Reader")
    {
        startThread(juce::Thread::Priority::high);
    }
};

class PlaybackRenderer::AudioSourceReader
{
public:
    AudioSourceReader(juce::ARAAudioSource* source,
                      const bool shouldBuffer,
                      juce::TimeSliceThread& readerThread,
                      const int readAheadSize,
                      const int realtimeReadTimeoutMs,
                      const juce::int64 firstSourceSample)
        : readTimeoutMs(realtimeReadTimeoutMs)
    {
        directReader = std::make_unique<juce::ARAAudioSourceReader>(source);

        if (shouldBuffer)
        {
            bufferedReader = std::make_unique<juce::BufferingAudioReader>(
                new juce::ARAAudioSourceReader(source), readerThread, readAheadSize);
            juce::AudioBuffer<float> scratch(1, 1);
            prime(scratch, firstSourceSample);
        }
    }

    void prime(juce::AudioBuffer<float>& scratch, const juce::int64 firstSourceSample)
    {
        if (bufferedReader == nullptr)
            return;

        // Move the read-ahead position without waiting for source I/O.
        bufferedReader->setReadTimeout(0);
        bufferedReader->read(&scratch, 0, 1, firstSourceSample, true, true);
        bufferedReader->setReadTimeout(readTimeoutMs);
    }

    bool read(juce::AudioBuffer<float>* const destination,
              const int destinationStartSample,
              const int numberOfSamples,
              const juce::int64 readerStartSample,
              const bool useLeftChannel,
              const bool useRightChannel,
              const bool realtime)
    {
        if (bufferedReader != nullptr)
        {
            if (bufferedReader->read(destination, destinationStartSample, numberOfSamples,
                                     readerStartSample, useLeftChannel, useRightChannel))
                return true;
            // The direct ARA reader may block on disk or on host locks. Never
            // invoke it from realtime playback following a read-ahead miss.
            // Report failure so the renderer can leave the host buffer intact.
            if (realtime)
                return false;
        }
        return directReader != nullptr
            && directReader->read(destination, destinationStartSample, numberOfSamples,
                                  readerStartSample, useLeftChannel, useRightChannel);
    }

private:
    std::unique_ptr<juce::AudioFormatReader> directReader;
    std::unique_ptr<juce::BufferingAudioReader> bufferedReader;
    const int readTimeoutMs;
};

PlaybackRenderer::PlaybackRenderer(ARA::PlugIn::DocumentController* documentController,
                                   ProcessingLock& processingLock)
    : juce::ARAPlaybackRenderer(documentController),
      lock(processingLock),
      offlineDocumentController(documentController),
      analysisWorker("ANA Offline Analysis",
                     [this] (const offline::AnalysisRequest& request,
                             const offline::Worker::ShouldCancel& shouldCancel,
                             const offline::Worker::ProgressCallback& onProgress)
                     {
                         return buildAnalysisResult(request, shouldCancel, onProgress);
                     })
{
}

juce::String PlaybackRenderer::getTrackName() const
{
    const auto readLock = lock.tryProcessingReadLock();
    if (readLock.isLocked())
        cachedTrackName = getUnambiguousTrackName(getPlaybackRegions());
    return cachedTrackName;
}

PlaybackRenderer::~PlaybackRenderer()
{
    analysisWorker.stop();
}

void PlaybackRenderer::prepareToPlay(const double sampleRate,
                                     const int maximumSamplesPerBlock,
                                     const int numChannels,
                                     juce::AudioProcessor::ProcessingPrecision,
                                     const AlwaysNonRealtime alwaysNonRt)
{
    BandlimitedResampler::prepare();
    preparedSampleRate = sampleRate;
    preparedBlockSize = maximumSamplesPerBlock;
    preparedChannelCount = numChannels;
    useBufferedReaders = alwaysNonRt == AlwaysNonRealtime::no;
    renderedBuffer = std::make_unique<juce::AudioBuffer<float>>(preparedChannelCount,
                                                                preparedBlockSize);
    mixBuffer = std::make_unique<juce::AudioBuffer<float>>(preparedChannelCount, preparedBlockSize);
    isPrepared = true;
    rebuildReaders();
    analysisWorker.rescheduleLatest(regionGeneration.load(std::memory_order_relaxed));
}

void PlaybackRenderer::rebuildReaders()
{
    readers.clear();
    sourceBufferSize = preparedBlockSize + BandlimitedResampler::kernelRadius * 2 + 4;

    const auto addReader = [this] (juce::ARAAudioSource* audioSource, const double sourceStartSeconds)
    {
        if (audioSource == nullptr || readers.find(audioSource) != readers.end())
            return;

        const auto readAheadSize = std::max(4 * preparedBlockSize,
                                            juce::roundToInt(2.0 * preparedSampleRate));
        const auto callbackMs = 1000.0 * static_cast<double>(preparedBlockSize)
            / std::max(1.0, preparedSampleRate);
        // At most one quarter of a block's deadline, never more than 3 ms.
        // Sub-millisecond callbacks must not be forced to wait even 1 ms.
        const auto realtimeReadTimeoutMs = std::clamp(
            static_cast<int>(std::floor(callbackMs * 0.25)), 0, 3);
        const auto firstSourceSample = std::max<juce::int64>(0, std::llround(
            sourceStartSeconds * audioSource->getSampleRate()) - BandlimitedResampler::kernelRadius);
        readers.emplace(audioSource,
                        std::make_unique<AudioSourceReader>(audioSource,
                                                           useBufferedReaders,
                                                           *sharedReaderThread,
                                                           readAheadSize,
                                                           realtimeReadTimeoutMs,
                                                           firstSourceSample));
    };

    for (auto* playbackRegion : getPlaybackRegions())
    {
        if (playbackRegion == nullptr)
            continue;

        auto* modification = playbackRegion->getAudioModification();
        auto* audioSource = modification != nullptr ? modification->getAudioSource() : nullptr;
        if (audioSource == nullptr)
            continue;

        addReader(audioSource, playbackRegion->getStartInAudioModificationTime());

        const auto playbackDuration = playbackRegion->getDurationInPlaybackTime();
        const auto modificationDuration = playbackRegion->getDurationInAudioModificationTime();

        if (playbackDuration > 0.0 && preparedSampleRate > 0.0)
        {
            const auto sourceIncrement = audioSource->getSampleRate() / preparedSampleRate
                * modificationDuration / playbackDuration;
            sourceBufferSize = std::max(sourceBufferSize,
                juce::roundToInt(std::ceil(static_cast<double>(preparedBlockSize)
                                           * std::max(1.0, sourceIncrement)))
                    + BandlimitedResampler::kernelRadius * 2 + 4);
        }
    }

    if (offlineDocumentController != nullptr)
        if (auto* document = offlineDocumentController->getDocument())
            for (auto* audioSource : document->getAudioSources<juce::ARAAudioSource>())
                addReader(audioSource, 0.0);

    sourceBuffer = std::make_unique<juce::AudioBuffer<float>>(preparedChannelCount, sourceBufferSize);
}

bool PlaybackRenderer::setHostSourceChoices(const std::vector<offline::SourceChoice>& choices)
{
    auto activeTakes = std::make_shared<std::vector<RtTake>>();
    activeTakes->reserve(choices.size());
    size_t activeChoiceCount = 0;
    for (const auto& choice : choices)
    {
        if (! choice.activeTake || choice.audioSourcePersistentId.isEmpty()
            || choice.playbackDurationSeconds <= 0.0 || choice.playRate <= 0.0)
            continue;

        ++activeChoiceCount;
        auto* audioSource = findHostTakeAudioSource(offlineDocumentController, choice);
        if (audioSource == nullptr)
            continue;

        activeTakes->push_back({ audioSource,
                                choice.playbackStartSeconds,
                                choice.playbackDurationSeconds,
                                choice.sourceStartSeconds,
                                choice.playRate,
                                choice.gain });
    }
    const auto resolved = activeTakes->size() == activeChoiceCount;
    if (! resolved)
        activeTakes->clear();

    std::shared_ptr<const std::vector<RtTake>> publishedTakes = std::move(activeTakes);
    std::atomic_store_explicit(&rtTakes, std::move(publishedTakes), std::memory_order_release);
    return resolved;
}

void PlaybackRenderer::releaseResources()
{
    isPrepared = false;
    readers.clear();
    renderedBuffer.reset();
    mixBuffer.reset();
    sourceBuffer.reset();
}

bool PlaybackRenderer::processBlock(juce::AudioBuffer<float>& buffer,
                                    const juce::AudioProcessor::Realtime realtime,
                                    const juce::AudioPlayHead::PositionInfo& positionInfo) noexcept
{
    const auto processingLock = lock.tryProcessingReadLock();

    if (! processingLock.isLocked())
        return false;

    const auto numSamples = buffer.getNumSamples();
    auto success = true;

    jassert(numSamples <= preparedBlockSize);
    jassert(buffer.getNumChannels() == preparedChannelCount);

    if (numSamples > preparedBlockSize
        || buffer.getNumChannels() != preparedChannelCount
        || renderedBuffer == nullptr
        || mixBuffer == nullptr
        || sourceBuffer == nullptr)
        return false;

    renderedBuffer->clear();

    const auto playing = positionInfo.getIsPlaying();
    auto timeInSamples = positionInfo.getTimeInSamples();
    if (!timeInSamples.hasValue())
    {
        const auto timeInSeconds = positionInfo.getTimeInSeconds();
        if (timeInSeconds.hasValue() && std::isfinite(*timeInSeconds))
            timeInSamples = std::llround(*timeInSeconds * preparedSampleRate);
    }
    if (playing && !timeInSamples.hasValue())
        return false;

    if (timeInSamples.hasValue() && numSamples > 0)
    {
        // Parked transport callbacks tell us where the next read should begin.
        const auto blockRange = juce::Range<juce::int64>::withStartAndLength(
            *timeInSamples, playing ? numSamples : 1);
        const auto renderSource = [&] (juce::ARAAudioSource* audioSource,
                                       const juce::Range<juce::int64> renderRange,
                                       const double sourceStart,
                                       const double sourceIncrement,
                                       const float gain)
        {
            const auto reader = readers.find(audioSource);
            if (reader == readers.end())
                return false;

            if (!playing)
            {
                reader->second->prime(*mixBuffer, std::max<juce::int64>(0,
                    static_cast<juce::int64>(std::floor(sourceStart)) - BandlimitedResampler::kernelRadius));
                return true;
            }

            const auto samplesToRead = static_cast<int>(renderRange.getLength());
            const auto startInBuffer = static_cast<int>(renderRange.getStart() - blockRange.getStart());
            mixBuffer->clear();

            if (std::abs(sourceIncrement - 1.0) < 1.0e-9
                && std::abs(sourceStart - std::round(sourceStart)) < 1.0e-6)
            {
                if (! reader->second->read(mixBuffer.get(),
                                           startInBuffer,
                                           samplesToRead,
                                           static_cast<juce::int64>(std::llround(sourceStart)),
                                           true,
                                           true,
                                           realtime == juce::AudioProcessor::Realtime::yes))
                    return false;
            }
            else
            {
                const auto firstSourceSample = static_cast<juce::int64>(std::floor(sourceStart))
                    - BandlimitedResampler::kernelRadius + 1;
                const auto lastSourcePosition = sourceStart
                    + static_cast<double>(std::max(0, samplesToRead - 1)) * sourceIncrement;
                const auto sourceReadEnd = static_cast<juce::int64>(std::floor(lastSourcePosition))
                    + BandlimitedResampler::kernelRadius + 1;
                const auto sourceReadCount = static_cast<int>(sourceReadEnd - firstSourceSample);

                if (sourceReadCount <= 0 || sourceReadCount > sourceBufferSize)
                    return false;

                sourceBuffer->clear();
                const auto readableStart = std::max<juce::int64>(0, firstSourceSample);
                const auto readableEnd = std::min<juce::int64>(audioSource->getSampleCount(),
                                                                sourceReadEnd);
                const auto destinationOffset = static_cast<int>(readableStart - firstSourceSample);
                const auto readableCount = static_cast<int>(std::max<juce::int64>(
                    0, readableEnd - readableStart));
                if (readableCount > 0
                    && ! reader->second->read(sourceBuffer.get(),
                                              destinationOffset,
                                              readableCount,
                                              readableStart,
                                              true,
                                              true,
                                              realtime == juce::AudioProcessor::Realtime::yes))
                    return false;

                for (int sampleIndex = 0; sampleIndex < samplesToRead; ++sampleIndex)
                {
                    const auto sourcePosition = sourceStart
                        - static_cast<double>(firstSourceSample)
                        + static_cast<double>(sampleIndex) * sourceIncrement;

                    for (int channel = 0; channel < preparedChannelCount; ++channel)
                        mixBuffer->setSample(channel,
                                             startInBuffer + sampleIndex,
                                             BandlimitedResampler::interpolate(
                                                 sourceBuffer->getReadPointer(channel),
                                                 sourceReadCount,
                                                 sourcePosition,
                                                 sourceIncrement));
                }
            }

            for (int channel = 0; channel < preparedChannelCount; ++channel)
                renderedBuffer->addFrom(channel,
                                        startInBuffer,
                                        *mixBuffer,
                                        channel,
                                        startInBuffer,
                                        samplesToRead,
                                        gain);
            return true;
        };

        const auto activeTakes = std::atomic_load_explicit(&rtTakes, std::memory_order_acquire);
        if (activeTakes != nullptr && !activeTakes->empty())
        {
            for (const auto& take : *activeTakes)
            {
                const auto playbackStart = static_cast<juce::int64>(std::llround(
                    take.playbackStartSeconds * preparedSampleRate));
                const auto playbackLength = static_cast<juce::int64>(std::llround(
                    take.playbackDurationSeconds * preparedSampleRate));
                const auto renderRange = blockRange.getIntersectionWith(
                    juce::Range<juce::int64>::withStartAndLength(playbackStart, playbackLength));
                if (renderRange.isEmpty())
                    continue;

                if (readers.find(take.audioSource) == readers.end())
                {
                    success = false;
                    continue;
                }

                auto* audioSource = take.audioSource;
                const auto sourceRate = audioSource->getSampleRate();
                const auto renderStartTime = static_cast<double>(renderRange.getStart()) / preparedSampleRate;
                const auto sourceStart = (take.sourceStartSeconds
                    + (renderStartTime - take.playbackStartSeconds) * take.playRate) * sourceRate;
                const auto sourceIncrement = sourceRate / preparedSampleRate * take.playRate;
                if (! renderSource(audioSource, renderRange, sourceStart, sourceIncrement,
                                   static_cast<float>(take.gain)))
                    success = false;
            }
        }

        else
        {
            for (auto* playbackRegion : getPlaybackRegions())
            {
                if (playbackRegion == nullptr)
                {
                    success = false;
                    continue;
                }

                const auto playbackRange = playbackRegion->getSampleRange(
                    preparedSampleRate, juce::ARAPlaybackRegion::IncludeHeadAndTail::no);
                const auto renderRange = blockRange.getIntersectionWith(playbackRange);
                if (renderRange.isEmpty())
                    continue;

                auto* modification = playbackRegion->getAudioModification();
                auto* audioSource = modification != nullptr ? modification->getAudioSource() : nullptr;
                const auto playbackDuration = playbackRegion->getDurationInPlaybackTime();
                if (audioSource == nullptr || playbackDuration <= 0.0)
                {
                    success = false;
                    continue;
                }

                const auto modificationDuration = playbackRegion->getDurationInAudioModificationTime();
                const auto sourceRate = audioSource->getSampleRate();
                const auto sourceIncrement = sourceRate / preparedSampleRate
                    * modificationDuration / playbackDuration;
                const auto renderStartTime = static_cast<double>(renderRange.getStart()) / preparedSampleRate;
                const auto sourceStart = (playbackRegion->getStartInAudioModificationTime()
                    + (renderStartTime - playbackRegion->getStartInPlaybackTime())
                        * modificationDuration / playbackDuration) * sourceRate;
                if (! renderSource(audioSource, renderRange, sourceStart, sourceIncrement, 1.0f))
                    success = false;
            }
        }
    }

    if (success || !playing)
        for (int channel = 0; channel < preparedChannelCount; ++channel)
            buffer.copyFrom(channel, 0, *renderedBuffer, channel, 0, numSamples);

    return success;
}

void PlaybackRenderer::didAddPlaybackRegion(ARA::PlugIn::PlaybackRegion*) noexcept
{
    playbackRegionsChanged();
}

void PlaybackRenderer::didRemovePlaybackRegion(ARA::PlugIn::PlaybackRegion*) noexcept
{
    playbackRegionsChanged();
}

void PlaybackRenderer::playbackRegionsChanged() noexcept
{
    regionGeneration.fetch_add(1, std::memory_order_relaxed);

    if (isPrepared)
    {
        try
        {
            rebuildReaders();
        }
        catch (...)
        {
            readers.clear();
        }
    }

    analysisWorker.rescheduleLatest(regionGeneration.load(std::memory_order_relaxed));
}

std::vector<juce::ARAPlaybackRegion*> PlaybackRenderer::collectPlaybackRegions() const
{
    std::vector<juce::ARAPlaybackRegion*> rendererRegions;
    rendererRegions.reserve(getPlaybackRegions().size());
    for (auto* playbackRegion : getPlaybackRegions())
        if (playbackRegion != nullptr)
            rendererRegions.push_back(playbackRegion);

    return collectAnalysisRegions(offlineDocumentController, rendererRegions);
}

void PlaybackRenderer::requestOfflineAnalysis(offline::AnalysisRequest request,
                                              const bool forceRefresh)
{
    request.regionGeneration = regionGeneration.load(std::memory_order_relaxed);
    analysisWorker.request(std::move(request), forceRefresh);
}

std::shared_ptr<const offline::AnalysisResult> PlaybackRenderer::getAnalysisResult() const
{
    return analysisWorker.getAnalysisResult();
}

std::vector<offline::SourceChoice> PlaybackRenderer::getSourceChoices() const
{
    return sourceChoiceCache.get(lock, [this]
    {
        return makeSourceChoices(collectPlaybackRegions());
    });
}

std::shared_ptr<offline::AnalysisResult> PlaybackRenderer::buildAnalysisResult(
    const offline::AnalysisRequest& request,
    const offline::Worker::ShouldCancel& shouldCancel,
    const offline::Worker::ProgressCallback& onProgress)
{
    return lock.withProcessingReadLock(shouldCancel, [&]
    {
        return analysePlaybackRegions(
            offlineDocumentController, collectPlaybackRegions(), request, request.revision,
            shouldCancel, onProgress);
    });
}
}
