#include "SourceCatalog.h"
#include "AudioFingerprint.h"


#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <string>

namespace ana::offline
{
namespace
{
inline std::unique_ptr<juce::AudioFormatReader> createSourceFileReader(const juce::String& path)
{
    if (! juce::File::isAbsolutePath(path))
        return {};
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    return std::unique_ptr<juce::AudioFormatReader>(formats.createReaderFor(juce::File(path)));
}

juce::String normalizePersistentId(const juce::String& value)
{
    juce::String normalized;
    for (const auto character : value)
        if (juce::CharacterFunctions::getHexDigitValue(character) >= 0)
            normalized += juce::CharacterFunctions::toLowerCase(character);
    return normalized;
}

std::optional<uint64_t> getAudioContentFingerprint(juce::ARAAudioSource& source)
{
    const auto sampleRate = source.getSampleRate();
    const auto sourceSampleCount = source.getSampleCount();
    const auto channelCount = std::clamp(source.getChannelCount(), 1, 2);
    if (sampleRate <= 0.0 || sourceSampleCount <= 0)
        return {};

    auto hash = audio_fingerprint::addChannelCount(audio_fingerprint::initialHash, channelCount);

    juce::ARAAudioSourceReader reader(&source);
    juce::AudioBuffer<float> buffer(channelCount, audio_fingerprint::samplesPerSegment);
    for (const auto position : audio_fingerprint::positions)
    {
        const auto start = std::clamp<juce::int64>(
            static_cast<juce::int64>(std::llround(position * static_cast<double>(sourceSampleCount))),
            0,
            std::max<juce::int64>(0, sourceSampleCount - audio_fingerprint::samplesPerSegment));
        // Short ARA sources cannot satisfy a full fingerprint segment. Keep
        // the zero padding, but never ask the host reader to read past EOF.
        const auto readableSamples = static_cast<int>(std::min<juce::int64>(
            audio_fingerprint::samplesPerSegment, sourceSampleCount - start));
        buffer.clear();
        if (readableSamples <= 0
            || ! reader.read(&buffer, 0, readableSamples, start, true, true))
            return {};

        hash = audio_fingerprint::addSegment(
            hash, channelCount, [&buffer] (const int sample, const int channel)
            {
                return buffer.getSample(channel, sample);
            });
    }

    return hash;
}

template <typename Object>
juce::String getPersistentOrRuntimeId(const Object* object, const void* fallback,
                                      const char* persistentPrefix,
                                      const char* runtimePrefix)
{
    if (object != nullptr && ! object->getPersistentID().empty())
        return juce::String(persistentPrefix)
            + juce::String::fromUTF8(object->getPersistentID().c_str());

    return juce::String(runtimePrefix) + juce::String::toHexString(
        static_cast<juce::int64>(reinterpret_cast<intptr_t>(object != nullptr
            ? static_cast<const void*>(object) : fallback)));
}

juce::String getSourceId(const juce::ARAAudioSource* source, const void* fallback)
{
    return getPersistentOrRuntimeId(source, fallback, "SRC:", "SRC-RUNTIME:");
}

juce::String getTakeId(const juce::ARAAudioModification* modification, const void* fallback)
{
    return getPersistentOrRuntimeId(modification, fallback, "MOD:", "MOD-RUNTIME:");
}

juce::String getLogicalSourceId(const juce::ARAPlaybackRegion& playbackRegion)
{
    const auto startMicroseconds = static_cast<juce::int64>(std::llround(
        playbackRegion.getStartInPlaybackTime() * 1000000.0));
    return "ITEM:" + juce::String(startMicroseconds);
}

juce::String getLogicalTakeId(const juce::ARAPlaybackRegion& playbackRegion)
{
    const auto* modification = playbackRegion.getAudioModification();
    return getTakeId(modification, &playbackRegion);
}

int getTakeNumber(const juce::ARAPlaybackRegion& playbackRegion,
                         const std::vector<offline::SourceChoice>& choices)
{
    const auto sourceId = getLogicalSourceId(playbackRegion);
    const auto takeId = getLogicalTakeId(playbackRegion);

    const auto choice = std::find_if(choices.begin(), choices.end(),
        [&] (const auto& candidate)
        {
            return candidate.sourceId == sourceId && candidate.takeId == takeId;
        });

    return choice != choices.end() ? choice->takeNumber : 0;
}
}

std::vector<juce::ARAPlaybackRegion*> collectAnalysisRegions(
    ARA::PlugIn::DocumentController* documentController,
    const std::vector<juce::ARAPlaybackRegion*>& rendererRegions)
{
    std::vector<juce::ARAPlaybackRegion*> regions;
    std::set<juce::ARAPlaybackRegion*> seen;
    const auto append = [&regions, &seen] (juce::ARAPlaybackRegion* region)
    {
        if (region != nullptr && seen.insert(region).second)
            regions.push_back(region);
    };

    for (auto* region : rendererRegions)
        append(region);

    auto* document = documentController != nullptr ? documentController->getDocument() : nullptr;
    if (document != nullptr)
        for (auto* source : document->getAudioSources<juce::ARAAudioSource>())
            for (auto* modification : source->getAudioModifications<juce::ARAAudioModification>())
                for (auto* region : modification->getPlaybackRegions<juce::ARAPlaybackRegion>())
                    append(region);

    return regions;
}

juce::String getUnambiguousTrackName(const std::vector<juce::ARAPlaybackRegion*>& regions,
                                     const std::vector<juce::ARARegionSequence*>& sequences)
{
    const juce::ARARegionSequence* track = nullptr;
    const auto accept = [&track](const juce::ARARegionSequence* sequence)
    {
        if (sequence == nullptr) return true;
        if (track != nullptr && track != sequence) return false;
        track = sequence;
        return true;
    };

    for (const auto* sequence : sequences)
        if (!accept(sequence)) return {};
    for (const auto* region : regions)
        if (region != nullptr && !accept(region->getRegionSequence())) return {};

    const char* name = track != nullptr ? static_cast<const char*>(track->getName()) : nullptr;
    return name != nullptr ? juce::String::fromUTF8(name).trim() : juce::String();
}

std::vector<offline::SourceChoice> makeSourceChoices(
    const std::vector<juce::ARAPlaybackRegion*>& playbackRegions)
{
    std::vector<offline::SourceChoice> choices;
    std::set<std::string> seenChoices;
    std::map<juce::String, int> sourceLabelCounts;
    std::map<juce::String, juce::String> sourceLabels;
    std::map<juce::String, int> takeCountsBySource;

    const auto append = [&] (juce::ARAAudioSource* source,
                             juce::ARAAudioModification* modification,
                             juce::ARAPlaybackRegion* playbackRegion,
                             const juce::String& logicalSourceId)
    {
        if (source == nullptr || modification == nullptr)
            return;

        const auto sourceId = logicalSourceId.isNotEmpty()
            ? logicalSourceId
            : getSourceId(source, playbackRegion);
        const auto takeId = getTakeId(modification, playbackRegion);
        if (! seenChoices.insert((sourceId + "\n" + takeId).toStdString()).second)
            return;

        const char* utf8SourceName = source->getName();
        const char* utf8TakeName = modification->getEffectiveName();

        if (utf8TakeName == nullptr || *utf8TakeName == '\0')
            utf8TakeName = playbackRegion != nullptr ? playbackRegion->getEffectiveName() : nullptr;

        auto sourceName = juce::String();
        if (const auto existingLabel = sourceLabels.find(sourceId);
            existingLabel != sourceLabels.end())
            sourceName = existingLabel->second;
        auto takeName = utf8TakeName != nullptr
            ? juce::String::fromUTF8(utf8TakeName)
            : juce::String();

        if (sourceName.isEmpty())
        {
            const char* utf8RegionName = playbackRegion != nullptr
                ? playbackRegion->getEffectiveName()
                : nullptr;
            sourceName = utf8RegionName != nullptr
                ? juce::String::fromUTF8(utf8RegionName)
                : utf8SourceName != nullptr ? juce::String::fromUTF8(utf8SourceName)
                                            : juce::String();
            if (sourceName.isEmpty())
                sourceName = "SOURCE " + juce::String(static_cast<int>(sourceLabels.size() + 1));

            auto& sourceOccurrence = sourceLabelCounts[sourceName];
            ++sourceOccurrence;
            if (sourceOccurrence > 1)
                sourceName += " " + juce::String(sourceOccurrence);
            sourceLabels[sourceId] = sourceName;
        }

        if (takeName.isEmpty())
            takeName = "TAKE " + juce::String(static_cast<int>(choices.size() + 1));

        const auto takeNumber = ++takeCountsBySource[sourceId];
        choices.push_back({ sourceId, sourceName, takeId, takeName, takeNumber,
                            utf8SourceName != nullptr
                                ? juce::File(juce::String::fromUTF8(utf8SourceName)).getFileName()
                                : juce::String(),
                            juce::String::fromUTF8(source->getPersistentID().c_str()),
                            0.0, 0.0, 0.0, 1.0, 1.0, false, playbackRegion != nullptr,
                            0, false, {} });
    };

    auto sortedRegions = playbackRegions;
    std::stable_sort(sortedRegions.begin(), sortedRegions.end(),
        [] (const auto* left, const auto* right)
        {
            if (left == nullptr || right == nullptr)
                return left != nullptr && right == nullptr;
            const auto leftStart = left->getStartInPlaybackTime();
            const auto rightStart = right->getStartInPlaybackTime();
            if (leftStart < rightStart)
                return true;
            if (rightStart < leftStart)
                return false;
            const auto* leftSequence = left->getRegionSequence();
            const auto* rightSequence = right->getRegionSequence();
            const auto leftOrder = leftSequence != nullptr ? leftSequence->getOrderIndex() : 0;
            const auto rightOrder = rightSequence != nullptr ? rightSequence->getOrderIndex() : 0;
            if (leftOrder != rightOrder)
                return leftOrder < rightOrder;
            return getLogicalTakeId(*left).compare(getLogicalTakeId(*right)) < 0;
        });

    for (auto* playbackRegion : sortedRegions)
    {
        if (playbackRegion == nullptr)
            continue;

        auto* modification = playbackRegion->getAudioModification();
        append(modification != nullptr ? modification->getAudioSource() : nullptr,
               modification, playbackRegion, getLogicalSourceId(*playbackRegion));
    }

    return choices;
}

bool matchesSelection(const juce::ARAPlaybackRegion& playbackRegion,
                             const std::vector<offline::SourceChoice>& choices,
                             const juce::String& sourceId,
                             const int takeNumber)
{
    if (sourceId.isNotEmpty() && getLogicalSourceId(playbackRegion) != sourceId)
        return false;

    if (takeNumber <= 0)
        return getTakeNumber(playbackRegion, choices) == 1;
    const auto logicalSourceId = getLogicalSourceId(playbackRegion);
    const auto hasSecond = takeNumber == 2 && std::any_of(choices.begin(), choices.end(),
        [&logicalSourceId] (const auto& choice)
        {
            return choice.sourceId == logicalSourceId && choice.takeNumber == 2;
        });
    return getTakeNumber(playbackRegion, choices) == (hasSecond ? 2 : 1);
}

juce::ARAAudioModification* findTakeModification(
    ARA::PlugIn::DocumentController* documentController,
    const std::vector<offline::SourceChoice>& choices,
    const juce::String& sourceId,
    const int takeNumber)
{
    auto* document = documentController != nullptr ? documentController->getDocument() : nullptr;
    if (document == nullptr || takeNumber <= 0)
        return nullptr;

    const auto selectedChoice = std::find_if(choices.begin(), choices.end(),
        [&] (const auto& choice)
        {
            if (sourceId.isNotEmpty() && choice.sourceId != sourceId)
                return false;
            const auto hasSecond = takeNumber == 2 && std::any_of(choices.begin(), choices.end(),
                [&choice] (const auto& candidate)
                {
                    return candidate.sourceId == choice.sourceId && candidate.takeNumber == 2;
                });
            return choice.takeNumber == (hasSecond ? 2 : 1);
        });
    if (selectedChoice == choices.end())
        return nullptr;

    for (auto* source : document->getAudioSources<juce::ARAAudioSource>())
        for (auto* modification : source->getAudioModifications<juce::ARAAudioModification>())
            if (getTakeId(modification, modification) == selectedChoice->takeId)
                return modification;

    return nullptr;
}

juce::ARAAudioSource* findHostTakeAudioSource(
    ARA::PlugIn::DocumentController* documentController,
    const offline::SourceChoice& choice)
{
    auto* document = documentController != nullptr ? documentController->getDocument() : nullptr;
    if (document == nullptr)
        return nullptr;

    const auto normalizedChoiceId = normalizePersistentId(choice.audioSourcePersistentId);
    if (normalizedChoiceId.isNotEmpty())
    {
        for (auto* source : document->getAudioSources<juce::ARAAudioSource>())
        {
            if (source != nullptr
                && normalizePersistentId(
                       juce::String::fromUTF8(source->getPersistentID().c_str()))
                    == normalizedChoiceId)
                return source;
        }
    }

    if (choice.hasAudioContentFingerprint)
    {
        for (auto* source : document->getAudioSources<juce::ARAAudioSource>())
            if (source != nullptr)
                if (const auto fingerprint = getAudioContentFingerprint(*source);
                    fingerprint.has_value() && *fingerprint == choice.audioContentFingerprint)
                    return source;
    }

    return nullptr;
}

std::unique_ptr<juce::AudioFormatReader> createHostTakeReader(
    ARA::PlugIn::DocumentController* documentController,
    const offline::SourceChoice& choice)
{
    if (auto* source = findHostTakeAudioSource(documentController, choice))
        return std::make_unique<juce::ARAAudioSourceReader>(source);

    // REAPER can enumerate an item before exposing its source to this ARA
    // instance. Read that exact source file instead of silently omitting it.
    return createSourceFileReader(choice.audioSourcePath);
}
}
