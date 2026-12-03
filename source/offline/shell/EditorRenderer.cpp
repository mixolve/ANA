#include "EditorRenderer.h"
#include "Analyzer.h"
#include "DocumentController.h"
#include "SourceCatalog.h"
#include "shell/Processor.h"

#include <algorithm>

#include <unordered_set>

#include <utility>

namespace ana::offline
{
EditorView::EditorView(ARA::PlugIn::DocumentController* document, DocumentController& controller,
                       ProcessingLock& processingLock)
    : juce::ARAEditorView(document), lock(processingLock), documentController(controller),
      worker("ANA Clip Offline Analysis",
        [this] (const AnalysisRequest& request, const Worker::ShouldCancel& shouldCancel,
                const Worker::ProgressCallback& onProgress)
        {
            return lock.withProcessingReadLock(shouldCancel, [&]
            {
                auto regions = collectReadableRegions();
                auto clipRequest = request;
                clipRequest.sourceChoices = makeSourceChoices(regions);
                return analysePlaybackRegions(nullptr, regions, clipRequest,
                    request.revision | (uint64_t { 1 } << 63), shouldCancel, onProgress,
                    [this] (juce::ARAAudioSource* source) { return documentController.getClipReader(source); });
            });
        })
{
}

EditorView::~EditorView()
{
    worker.stop();
}

void EditorView::attachStateProcessor(PluginProcessor& processor)
{
    // REAPER keeps the FX state on the track or take that owns the instance.
    // Its ARA selection must not restore a different clip's editor state.
    if (juce::PluginHostType().isReaper())
        return;

    stateProcessor = &processor;
    if (initialClipState.isEmpty())
        processor.getStateInformation(initialClipState);
    synchroniseClipState();
}

void EditorView::detachStateProcessor()
{
    flushClipState(true);
    stateProcessor = nullptr;
}

void EditorView::synchroniseClipState()
{
    if (stateProcessor == nullptr)
        return;

    juce::String clipId;
    {
        const auto readLock = lock.tryProcessingReadLock();
        if (!readLock.isLocked())
            return;
        const juce::ScopedLock guard(selectionLock);
        const auto regions = collectAnalysisRegions(getDocumentController(), {});
        for (auto* region : regions)
        {
            if (!selectedRegions.empty()
                && std::find(selectedRegions.begin(), selectedRegions.end(), region) == selectedRegions.end())
                continue;
            const auto* modification = region->getAudioModification();
            if (modification == nullptr)
                continue;
            const auto id = juce::String::fromUTF8(modification->getPersistentID().c_str());
            if (id.isEmpty())
                continue;
            if (clipId.isNotEmpty() && clipId != id)
                return; // A shared editor must not assign one state to several clips.
            clipId = id;
        }
    }
    if (clipId.isEmpty())
        return;

    if (clipId != stateClipId || clipStateNeedsRestore)
    {
        const auto wasBound = stateClipId.isNotEmpty();
        if (clipId != stateClipId)
            flushClipState(true);
        stateClipId = clipId;
        auto saved = documentController.getClipState(clipId);
        if (saved.isEmpty() && wasBound)
            saved = initialClipState;
        if (saved.getSize() > 0)
            stateProcessor->setStateInformation(saved.getData(), static_cast<int>(saved.getSize()));
        clipStateNeedsRestore = false;
        savedStateRevision = stateProcessor->getPersistentStateRevision();
    }
    else if (savedStateRevision != stateProcessor->getPersistentStateRevision())
        flushClipState(true);
}

void EditorView::flushClipState(bool notifyHost)
{
    if (stateProcessor == nullptr || stateClipId.isEmpty() || clipStateNeedsRestore)
        return;
    juce::MemoryBlock state;
    const auto revision = stateProcessor->getPersistentStateRevision();
    stateProcessor->getStateInformation(state);
    savedStateRevision = revision;
    documentController.setClipState(stateClipId, std::move(state), notifyHost);
}

void EditorView::invalidateClipState(const juce::String& id)
{
    if (stateClipId == id)
        clipStateNeedsRestore = true;
}

void EditorView::forgetClipState(const juce::String& id)
{
    if (stateClipId == id)
    {
        stateClipId.clear();
        clipStateNeedsRestore = false;
    }
}

void EditorView::doNotifySelection(const ARA::PlugIn::ViewSelection* selection) noexcept
{
    juce::ARAEditorView::doNotifySelection(selection);
    const juce::ScopedLock guard(selectionLock);
    selectedRegions = selection->getEffectivePlaybackRegions<juce::ARAPlaybackRegion>();
}

void EditorView::requestOfflineAnalysis(AnalysisRequest request, bool forceRefresh)
{
    pendingForceRefresh |= forceRefresh;
    const auto readLock = lock.tryProcessingReadLock();
    if (!readLock.isLocked())
        return;

    // Live can repeat selection and edit notifications without changing audio.
    // Deduplicate by the actual ranges and only invalidate on changed samples.
    const auto regions = collectReadableRegions();
    std::vector<ClipRange> ranges;
    ranges.reserve(regions.size());
    for (const auto* region : regions)
    {
        const auto* source = region->getAudioModification()->getAudioSource();
        ranges.push_back({ source, region->getStartInAudioModificationSamples(),
            region->getEndInAudioModificationSamples(), region->getStartInPlaybackTime(),
            region->getDurationInPlaybackTime(), source->getSampleRate() });
    }
    const auto sampleRevision = documentController.getClipSampleRevision();
    if (ranges != lastClipRanges || sampleRevision != lastSampleRevision)
    {
        lastClipRanges = std::move(ranges);
        lastSampleRevision = sampleRevision;
        ++regionGeneration;
    }
    request.regionGeneration = regionGeneration;
    request.sourceChoices.clear(); // Rebuilt from the audio ranges on the worker.
    worker.request(std::move(request), std::exchange(pendingForceRefresh, false));
}

std::vector<SourceChoice> EditorView::getSourceChoices() const
{
    return sourceChoiceCache.get(lock, [this] { return makeSourceChoices(collectReadableRegions()); });
}

juce::String EditorView::getTrackName() const
{
    const auto readLock = lock.tryProcessingReadLock();
    if (!readLock.isLocked()) return cachedTrackName;

    const juce::ScopedLock guard(selectionLock);
    if (!selectedRegions.empty())
    {
        // Only dereference selections that still belong to the current document.
        auto regions = collectAnalysisRegions(getDocumentController(), {});
        std::erase_if(regions, [this](const auto* region)
        { return std::find(selectedRegions.begin(), selectedRegions.end(), region) == selectedRegions.end(); });
        cachedTrackName = getUnambiguousTrackName(regions);
    }
    else if (auto* document = getDocumentController()->getDocument())
        cachedTrackName = getUnambiguousTrackName({}, document->getRegionSequences<juce::ARARegionSequence>());
    else
        cachedTrackName.clear();
    return cachedTrackName;
}

std::vector<juce::ARAPlaybackRegion*> EditorView::collectReadableRegions() const
{
    auto regions = collectAnalysisRegions(getDocumentController(), {});
    const juce::ScopedLock guard(selectionLock);
    std::erase_if(regions, [this] (auto* region)
    {
        const auto* modification = region->getAudioModification();
        auto* source = modification != nullptr ? modification->getAudioSource() : nullptr;
        return documentController.getClipReader(source) == nullptr
            || (!selectedRegions.empty()
                && std::find(selectedRegions.begin(), selectedRegions.end(), region) == selectedRegions.end());
    });
    return regions;
}

EditorRenderer::EditorRenderer(ARA::PlugIn::DocumentController* documentController,
                               ProcessingLock& processingLock)
    : juce::ARAEditorRenderer(documentController),
      lock(processingLock),
      offlineDocumentController(documentController),
      analysisWorker("ANA Track Offline Analysis",
                     [this] (const offline::AnalysisRequest& request,
                             const offline::Worker::ShouldCancel& shouldCancel,
                             const offline::Worker::ProgressCallback& onProgress)
                     {
                         return buildAnalysisResult(request, shouldCancel, onProgress);
                     })
{
}

EditorRenderer::~EditorRenderer()
{
    analysisWorker.stop();

    for (auto* regionSequence : listenedRegionSequences)
        regionSequence->removeListener(this);
}

void EditorRenderer::didAddPlaybackRegion(ARA::PlugIn::PlaybackRegion*) noexcept
{
    regionsChanged();
}

void EditorRenderer::didRemovePlaybackRegion(ARA::PlugIn::PlaybackRegion*) noexcept
{
    regionsChanged();
}

void EditorRenderer::didAddRegionSequence(ARA::PlugIn::RegionSequence* regionSequence) noexcept
{
    auto* sequence = static_cast<juce::ARARegionSequence*>(regionSequence);
    sequence->addListener(this);
    listenedRegionSequences.insert(sequence);
    regionsChanged();
}

void EditorRenderer::willRemoveRegionSequence(ARA::PlugIn::RegionSequence* regionSequence) noexcept
{
    auto* sequence = static_cast<juce::ARARegionSequence*>(regionSequence);
    sequence->removeListener(this);
    listenedRegionSequences.erase(sequence);
    regionsChanged();
}

void EditorRenderer::didAddPlaybackRegionToRegionSequence(juce::ARARegionSequence*,
                                                           juce::ARAPlaybackRegion*)
{
    regionsChanged();
}

void EditorRenderer::willRemovePlaybackRegionFromRegionSequence(juce::ARARegionSequence*,
                                                                 juce::ARAPlaybackRegion*)
{
    regionsChanged();
}

void EditorRenderer::regionsChanged()
{
    regionGeneration.fetch_add(1, std::memory_order_relaxed);
    analysisWorker.rescheduleLatest(regionGeneration.load(std::memory_order_relaxed));
}

void EditorRenderer::requestOfflineAnalysis(offline::AnalysisRequest request,
                                            const bool forceRefresh)
{
    request.regionGeneration = regionGeneration.load(std::memory_order_relaxed);
    analysisWorker.request(std::move(request), forceRefresh);
}

std::shared_ptr<const offline::AnalysisResult> EditorRenderer::getAnalysisResult() const
{
    return analysisWorker.getAnalysisResult();
}

std::vector<offline::SourceChoice> EditorRenderer::getSourceChoices() const
{
    return sourceChoiceCache.get(lock, [this]
    {
        return makeSourceChoices(collectPlaybackRegions());
    });
}

juce::String EditorRenderer::getTrackName() const
{
    const auto readLock = lock.tryProcessingReadLock();
    if (readLock.isLocked())
        cachedTrackName = getUnambiguousTrackName(getPlaybackRegions(), getRegionSequences());
    return cachedTrackName;
}

std::vector<juce::ARAPlaybackRegion*> EditorRenderer::collectPlaybackRegions() const
{
    std::vector<juce::ARAPlaybackRegion*> regions;
    std::unordered_set<juce::ARAPlaybackRegion*> seen;

    const auto append = [&regions, &seen] (juce::ARAPlaybackRegion* playbackRegion)
    {
        if (playbackRegion != nullptr && seen.insert(playbackRegion).second)
            regions.push_back(playbackRegion);
    };

    for (auto* playbackRegion : getPlaybackRegions())
        append(playbackRegion);

    for (auto* regionSequence : getRegionSequences())
        for (auto* playbackRegion : regionSequence->getPlaybackRegions())
            append(playbackRegion);

    return collectAnalysisRegions(offlineDocumentController, regions);
}

std::shared_ptr<offline::AnalysisResult> EditorRenderer::buildAnalysisResult(
    const offline::AnalysisRequest& request,
    const offline::Worker::ShouldCancel& shouldCancel,
    const offline::Worker::ProgressCallback& onProgress)
{
    return lock.withProcessingReadLock(shouldCancel, [&]
    {
        return analysePlaybackRegions(
            offlineDocumentController, collectPlaybackRegions(), request, request.revision | (uint64_t { 1 } << 63),
            shouldCancel, onProgress);
    });
}
}
