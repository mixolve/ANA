#include "ClapIntegration.h"
#include "Processor.h"
#include <algorithm>
#include <cstring>

const ARA::ARAFactory* JUCE_CALLTYPE createARAFactory();

namespace ana::clap
{
void connectReaper(juce::AudioProcessor& processor, const clap_host* host)
{
    auto* ana = dynamic_cast<PluginProcessor*>(&processor);
    if (ana == nullptr || host == nullptr || host->get_extension == nullptr)
        return;

    // Layout of reaper_plugin_info_t from the REAPER extension SDK.
    struct ReaperPluginInfo
    {
        int callerVersion;
        void* mainWindow;
        int (*registerApi)(const char*, void*);
        void* (*getFunc)(const char*);
    };

    const auto* extension = host->get_extension(host, "cockos.reaper_extension");
    if (extension == nullptr)
        return;

    ReaperPluginInfo info {};
    std::memcpy(&info, extension, sizeof(info));
    if (info.getFunc == nullptr)
        return;

    using GetContext = void* (*)(const clap_host*, int);
    if (const auto getContext = reinterpret_cast<GetContext>(info.getFunc("clap_get_reaper_context")))
        ana->setReaperHostContext(info.getFunc, [host, getContext](int which) { return getContext(host, which); });
}

void connectThreadPool(juce::AudioProcessor& processor, void* context, RequestTasks request) noexcept
{
    if (auto* ana = dynamic_cast<PluginProcessor*>(&processor))
        ana->getLvlsProcessor().setThreadPool(context, request);
}

void runThreadPoolTask(juce::AudioProcessor& processor, uint32_t task) noexcept
{
    if (auto* ana = dynamic_cast<PluginProcessor*>(&processor))
        ana->getLvlsProcessor().runIntegratedTask(task);
}

bool canSleep(juce::AudioProcessor& processor, const clap_process& process) noexcept
{
    auto* ana = dynamic_cast<PluginProcessor*>(&processor);
    // Offline file analysis runs independently. Hosts with transport snapshots
    // still need audio callbacks to keep ANA's tempo and play state current.
    if (ana == nullptr || ana->isNonRealtime() || ana->isBoundToARA()
        || !ana->isOfflineMode() || process.transport != nullptr
        || process.frames_count == 0 || process.audio_outputs_count != 1)
        return false;

    const auto& output = process.audio_outputs[0];
    for (uint32_t index = 0; index < output.channel_count; ++index)
    {
        if (output.data32 != nullptr)
        {
            const auto* samples = output.data32[index];
            if (samples == nullptr || std::any_of(samples, samples + process.frames_count, [](float v) { return v != 0.0f; }))
                return false;
        }
        else if (output.data64 != nullptr)
        {
            const auto* samples = output.data64[index];
            if (samples == nullptr || std::any_of(samples, samples + process.frames_count, [](double v) { return v != 0.0; }))
                return false;
        }
        else
            return false;
    }
    return output.channel_count > 0;
}

const ARA::ARAFactory* araFactory() noexcept
{
    return createARAFactory();
}

const void* getAraFactory(const char* id, const char* pluginId) noexcept
{
    if (std::strcmp(id, CLAP_EXT_ARA_FACTORY) != 0 && std::strcmp(id, CLAP_EXT_ARA_FACTORY_COMPAT) != 0)
        return nullptr;

    struct Factory
    {
        clap_ara_factory_t api;
        const char* pluginId;
    };
    static const Factory factory {
        { [](const clap_ara_factory_t*) -> uint32_t { return 1; },
          [](const clap_ara_factory_t*, uint32_t index) { return index == 0 ? createARAFactory() : nullptr; },
          [](const clap_ara_factory_t* api, uint32_t index) {
              return index == 0 ? reinterpret_cast<const Factory*>(api)->pluginId : nullptr;
          } },
        pluginId
    };
    return &factory.api;
}
}
