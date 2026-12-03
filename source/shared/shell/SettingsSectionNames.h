#pragma once

#include <array>
#include <string_view>
#include <JuceHeader.h>

namespace ana::settings_detail
{
inline constexpr std::array<const char*, 5> sectionKeys { "spec.freq", "spec.map", "corr", "lvls", "scop" };
inline constexpr std::array<const char*, 5> sectionTitles { "FREQ", "MAP", "CORR", "LVLS", "SCOP" };

inline juce::Identifier moduleCollapseKey(const char* section)
{
    return juce::Identifier("ana.settings.module." + juce::String(section) + ".collapsed");
}

inline bool isModuleCollapsed(const juce::ValueTree& state, const char* section)
{
    const auto key = moduleCollapseKey(section);
    if (std::string_view(section) == "corr" && !state.hasProperty(key))
        return bool(state.getProperty(moduleCollapseKey("corr.phase"), true))
            && bool(state.getProperty(moduleCollapseKey("corr.freq"), true))
            && bool(state.getProperty(moduleCollapseKey("corr.signed"), true));

    return bool(state.getProperty(key, true));
}
}
