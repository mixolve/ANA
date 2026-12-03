#pragma once

#include "EditorRenderer.h"
#include "PlaybackRenderer.h"
#include "ProcessingLock.h"

#include <map>

namespace ana::offline
{
class DocumentController final : public juce::ARADocumentControllerSpecialisation,
                                 private ProcessingLock
{
public:
    using juce::ARADocumentControllerSpecialisation::ARADocumentControllerSpecialisation;
    // Called while holding the document processing read lock.
    juce::AudioFormatReader* getClipReader(juce::ARAAudioSource*) const;
    uint64_t getClipSampleRevision() const noexcept { return clipSampleRevision; }
    juce::MemoryBlock getClipState(const juce::String& id) const;
    void setClipState(const juce::String& id, juce::MemoryBlock state, bool notifyHost);

protected:
    void willBeginEditing(juce::ARADocument* document) override;
    void didEndEditing(juce::ARADocument* document) override;
    void willEnableAudioSourceSamplesAccess(juce::ARAAudioSource*, bool) override;
    void didEnableAudioSourceSamplesAccess(juce::ARAAudioSource*, bool) override;
    void willRemoveAudioSourceFromDocument(juce::ARADocument*, juce::ARAAudioSource*) override;
    void willDestroyAudioModification(juce::ARAAudioModification*) override;
    void doUpdateAudioSourceContent(juce::ARAAudioSource*, juce::ARAContentUpdateScopes) override;
    juce::ARAPlaybackRenderer* doCreatePlaybackRenderer() noexcept override;
    juce::ARAEditorRenderer* doCreateEditorRenderer() noexcept override;
    juce::ARAEditorView* doCreateEditorView() override;
    bool doRestoreObjectsFromStream(juce::ARAInputStream& input,
                                    const juce::ARARestoreObjectsFilter* filter) noexcept override;
    bool doStoreObjectsToStream(juce::ARAOutputStream& output,
                                const juce::ARAStoreObjectsFilter* filter) noexcept override;

private:
    juce::ReadWriteLock& getProcessingReadWriteLock() override;
    void updateClipReader(juce::ARAAudioSource&);

    juce::ReadWriteLock processingLock;
    std::map<juce::ARAAudioSource*, std::unique_ptr<juce::ARAAudioSourceReader>> clipReaders;
    uint64_t clipSampleRevision = 0;
    std::map<juce::String, juce::MemoryBlock> clipStates;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(DocumentController)
};
}
