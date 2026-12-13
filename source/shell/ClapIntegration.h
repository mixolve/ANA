#pragma once

#include <ARA_API/ARACLAP.h>

namespace juce { class AudioProcessor; }

namespace ana::clap
{
void connectReaper(juce::AudioProcessor& processor, const clap_host* host);
using RequestTasks = bool (*)(void*, uint32_t) noexcept;
void connectThreadPool(juce::AudioProcessor& processor, void* context, RequestTasks request) noexcept;
void runThreadPoolTask(juce::AudioProcessor& processor, uint32_t task) noexcept;
bool canSleep(juce::AudioProcessor& processor, const clap_process& process) noexcept;
const ARA::ARAFactory* araFactory() noexcept;
const void* getAraFactory(const char* id, const char* pluginId) noexcept;
}
