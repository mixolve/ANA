#include "DocumentController.h"


namespace ana::offline
{
namespace
{
constexpr int clipStateMagic = 0x414E4101;
constexpr int maxClipStateSize = 256 * 1024 * 1024;
constexpr int maxClipIdSize = 4096;
constexpr int maxClipStates = 65536;

class ClipReader final : public juce::ARAAudioSourceReader
{
public:
    explicit ClipReader(juce::ARAAudioSource& source) : juce::ARAAudioSourceReader(&source) {}

    bool readSamples(int* const* destination, int channels, int offset,
                     juce::int64 start, int count) override
    {
        const juce::ScopedLock guard(readLock);
        return juce::ARAAudioSourceReader::readSamples(destination, channels, offset, start, count);
    }

private:
    // The document installs a reader during the enable callback itself.
    void didEnableAudioSourceSamplesAccess(juce::ARAAudioSource*, bool) override {}

    juce::CriticalSection readLock;
};
}

void DocumentController::willBeginEditing(juce::ARADocument*)
{
    processingLock.enterWrite();
}

void DocumentController::didEndEditing(juce::ARADocument* document)
{
    for (auto* source : document->getAudioSources<juce::ARAAudioSource>())
        updateClipReader(*source);
    processingLock.exitWrite();
}

void DocumentController::didEnableAudioSourceSamplesAccess(juce::ARAAudioSource* source, bool enabled)
{
    if (enabled)
    {
        const juce::ScopedWriteLock guard(processingLock);
        updateClipReader(*source);
    }
}

void DocumentController::willEnableAudioSourceSamplesAccess(juce::ARAAudioSource* source, bool enabled)
{
    if (!enabled)
    {
        const juce::ScopedWriteLock guard(processingLock);
        clipReaders.erase(source);
    }
}

void DocumentController::willRemoveAudioSourceFromDocument(juce::ARADocument*, juce::ARAAudioSource* source)
{
    clipReaders.erase(source);
}

void DocumentController::willDestroyAudioModification(juce::ARAAudioModification* modification)
{
    const auto id = juce::String::fromUTF8(modification->getPersistentID().c_str());
    for (auto* view : getDocumentController()->getEditorViews<EditorView>())
        view->forgetClipState(id);
    clipStates.erase(id);
}

void DocumentController::doUpdateAudioSourceContent(juce::ARAAudioSource*, juce::ARAContentUpdateScopes scopes)
{
    if (scopes.affectSamples())
        ++clipSampleRevision;
}

void DocumentController::updateClipReader(juce::ARAAudioSource& source)
{
    if (!source.isSampleAccessEnabled())
        return;
    auto& reader = clipReaders[&source];
    if (reader == nullptr || !reader->isValid())
        reader = std::make_unique<ClipReader>(source);
}

juce::AudioFormatReader* DocumentController::getClipReader(juce::ARAAudioSource* source) const
{
    const auto it = clipReaders.find(source);
    return it != clipReaders.end() && it->second->isValid() && source->isSampleAccessEnabled()
        ? it->second.get() : nullptr;
}

juce::ARAPlaybackRenderer* DocumentController::doCreatePlaybackRenderer() noexcept
{
    return new PlaybackRenderer(getDocumentController(), *this);
}

juce::ARAEditorRenderer* DocumentController::doCreateEditorRenderer() noexcept
{
    return new EditorRenderer(getDocumentController(), *this);
}

juce::ARAEditorView* DocumentController::doCreateEditorView()
{
    return new EditorView(getDocumentController(), *this, *this);
}

juce::MemoryBlock DocumentController::getClipState(const juce::String& id) const
{
    const auto state = clipStates.find(id);
    return state != clipStates.end() ? state->second : juce::MemoryBlock {};
}

void DocumentController::setClipState(const juce::String& id, juce::MemoryBlock state, bool notifyHost)
{
    if (id.isEmpty() || state.isEmpty())
        return;
    const auto found = clipStates.find(id);
    if (found != clipStates.end() && found->second == state)
        return;
    clipStates.insert_or_assign(id, std::move(state));
    if (!notifyHost)
        return;

    const auto readLock = tryProcessingReadLock();
    if (!readLock.isLocked())
        return;
    for (auto* source : getDocumentController()->getDocument()->getAudioSources<juce::ARAAudioSource>())
        for (auto* modification : source->getAudioModifications<juce::ARAAudioModification>())
            if (id == juce::String::fromUTF8(modification->getPersistentID().c_str()))
            {
                getDocumentController()->notifyAudioModificationContentChanged(
                    modification, ARA::ContentUpdateScopes::nothingIsAffected());
                return;
            }
}

bool DocumentController::doRestoreObjectsFromStream(juce::ARAInputStream& input,
                                                     const juce::ARARestoreObjectsFilter* filter) noexcept
{
    if (input.getTotalLength() == 0)
        return true; // Projects saved before ANA wrote ARA state.
    if (input.getTotalLength() < 8 || input.readInt() != clipStateMagic || filter == nullptr)
        return false;
    const auto count = input.readInt();
    if (count < 0 || count > maxClipStates)
        return false;

    std::map<juce::String, juce::MemoryBlock> restored;
    for (int index = 0; index < count; ++index)
    {
        if (input.getTotalLength() - input.getPosition() < 8)
            return false;
        const auto idSize = input.readInt();
        const auto stateSize = input.readInt();
        if (idSize <= 0 || idSize > maxClipIdSize || stateSize <= 0 || stateSize > maxClipStateSize
            || input.getTotalLength() - input.getPosition() < int64_t(idSize) + stateSize)
            return false;
        juce::MemoryBlock idData(static_cast<size_t>(idSize));
        juce::MemoryBlock state(static_cast<size_t>(stateSize));
        if (input.read(idData.getData(), idSize) != idSize || input.read(state.getData(), stateSize) != stateSize)
            return false;
        const auto id = juce::String::fromUTF8(static_cast<const char*>(idData.getData()), idSize);
        if (const auto* modification = filter->getAudioModificationToRestoreStateWithID(id.toRawUTF8()))
            restored.insert_or_assign(juce::String::fromUTF8(modification->getPersistentID().c_str()), std::move(state));
    }
    if (input.failed())
        return false;
    for (auto& [id, state] : restored)
    {
        clipStates.insert_or_assign(id, std::move(state));
        for (auto* view : getDocumentController()->getEditorViews<EditorView>())
            view->invalidateClipState(id);
    }
    return true;
}

bool DocumentController::doStoreObjectsToStream(juce::ARAOutputStream& output,
                                                 const juce::ARAStoreObjectsFilter* filter) noexcept
{
    if (filter == nullptr)
        return false;
    for (auto* view : getDocumentController()->getEditorViews<EditorView>())
        view->flushClipState(false);

    std::vector<std::pair<juce::String, const juce::MemoryBlock*>> entries;
    for (const auto* modification : filter->getAudioModificationsToStore())
    {
        const auto id = juce::String::fromUTF8(modification->getPersistentID().c_str());
        if (const auto found = clipStates.find(id); found != clipStates.end())
            entries.emplace_back(id, &found->second);
    }
    if (entries.size() > maxClipStates
        || !output.writeInt(clipStateMagic) || !output.writeInt(static_cast<int>(entries.size())))
        return false;
    for (const auto& [id, state] : entries)
    {
        const auto idSize = id.getNumBytesAsUTF8();
        const auto stateSize = state->getSize();
        if (idSize > maxClipIdSize || stateSize > maxClipStateSize
            || !output.writeInt(static_cast<int>(idSize)) || !output.writeInt(static_cast<int>(stateSize))
            || !output.write(id.toRawUTF8(), idSize) || !output.write(state->getData(), stateSize))
            return false;
    }
    return true;
}

juce::ReadWriteLock& DocumentController::getProcessingReadWriteLock()
{
    return processingLock;
}
}

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory()
{
    return juce::ARADocumentControllerSpecialisation::createARAFactory<ana::offline::DocumentController>();
}
