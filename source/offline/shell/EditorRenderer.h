#pragma once

#include "AnalysisWorker.h"
#include "SourceChoiceCache.h"
#include "ProcessingLock.h"
#include "offline/shell/AnalysisRequest.h"
#include "offline/shell/AnalysisResult.h"
#include "offline/shell/SourceChoice.h"


#include <cstdint>
#include <atomic>
#include <memory>
#include <set>
#include <vector>

class PluginProcessor;

namespace ana::offline
{
class DocumentController;

class EditorView final : public juce::ARAEditorView
{
public:
    EditorView(ARA::PlugIn::DocumentController*, DocumentController&, ProcessingLock&);
    ~EditorView() override;

    void requestOfflineAnalysis(AnalysisRequest request, bool forceRefresh);
    void cancelAnalysis() { worker.cancel(); }
    auto getAnalysisResult() const { return worker.getAnalysisResult(); }
    int getAnalysisProgress() const noexcept { return worker.getProgress(); }
    std::vector<SourceChoice> getSourceChoices() const;
    juce::String getTrackName() const;
    void attachStateProcessor(PluginProcessor&);
    void detachStateProcessor();
    void synchroniseClipState();
    void flushClipState(bool notifyHost);
    void invalidateClipState(const juce::String& id);
    void forgetClipState(const juce::String& id);

private:
    struct ClipRange
    {
        const juce::ARAAudioSource* source;
        juce::int64 startSample, endSample;
        double playbackStart, playbackDuration, sampleRate;
        bool operator==(const ClipRange& other) const noexcept
        {
            return source == other.source && startSample == other.startSample && endSample == other.endSample
                && juce::exactlyEqual(playbackStart, other.playbackStart)
                && juce::exactlyEqual(playbackDuration, other.playbackDuration)
                && juce::exactlyEqual(sampleRate, other.sampleRate);
        }
    };

    void doNotifySelection(const ARA::PlugIn::ViewSelection*) noexcept override;
    std::vector<juce::ARAPlaybackRegion*> collectReadableRegions() const;

    ProcessingLock& lock;
    DocumentController& documentController;
    mutable juce::CriticalSection selectionLock;
    std::vector<juce::ARAPlaybackRegion*> selectedRegions;
    mutable SourceChoiceCache sourceChoiceCache;
    mutable juce::String cachedTrackName;
    std::vector<ClipRange> lastClipRanges;
    uint64_t lastSampleRevision = 0;
    uint64_t regionGeneration = 0;
    bool pendingForceRefresh = false;
    Worker worker;
    PluginProcessor* stateProcessor = nullptr;
    juce::String stateClipId;
    juce::MemoryBlock initialClipState;
    uint64_t savedStateRevision = 0;
    bool clipStateNeedsRestore = false;
};

class EditorRenderer final : public juce::ARAEditorRenderer,
                             private juce::ARARegionSequence::Listener
{
public:
    EditorRenderer(ARA::PlugIn::DocumentController* documentController,
                   ProcessingLock& processingLock);
    ~EditorRenderer() override;

    void requestOfflineAnalysis(offline::AnalysisRequest request, bool forceRefresh = false);
    void cancelAnalysis() { analysisWorker.cancel(); }
    std::shared_ptr<const offline::AnalysisResult> getAnalysisResult() const;
    std::vector<offline::SourceChoice> getSourceChoices() const;
    juce::String getTrackName() const;
    int getAnalysisProgress() const noexcept { return analysisWorker.getProgress(); }

protected:
    void didAddPlaybackRegion(ARA::PlugIn::PlaybackRegion* playbackRegion) noexcept override;
    void didRemovePlaybackRegion(ARA::PlugIn::PlaybackRegion* playbackRegion) noexcept override;
    void didAddRegionSequence(ARA::PlugIn::RegionSequence* regionSequence) noexcept override;
    void willRemoveRegionSequence(ARA::PlugIn::RegionSequence* regionSequence) noexcept override;

private:
    void didAddPlaybackRegionToRegionSequence(juce::ARARegionSequence* regionSequence,
                                               juce::ARAPlaybackRegion* playbackRegion) override;
    void willRemovePlaybackRegionFromRegionSequence(juce::ARARegionSequence* regionSequence,
                                                     juce::ARAPlaybackRegion* playbackRegion) override;
    void regionsChanged();
    std::vector<juce::ARAPlaybackRegion*> collectPlaybackRegions() const;
    std::shared_ptr<offline::AnalysisResult> buildAnalysisResult(
        const offline::AnalysisRequest& request,
        const offline::Worker::ShouldCancel& shouldCancel,
        const offline::Worker::ProgressCallback& onProgress);

    ProcessingLock& lock;
    ARA::PlugIn::DocumentController* offlineDocumentController = nullptr;
    std::set<juce::ARARegionSequence*> listenedRegionSequences;
    mutable SourceChoiceCache sourceChoiceCache;
    mutable juce::String cachedTrackName;
    std::atomic<uint64_t> regionGeneration { 0 };
    offline::Worker analysisWorker;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(EditorRenderer)
};
}
