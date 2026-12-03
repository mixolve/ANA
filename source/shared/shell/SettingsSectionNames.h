#pragma once

#include <array>

namespace ana::settings_detail
{
inline constexpr std::array<const char*, 5> sectionKeys { "spec.freq", "spec.map", "corr", "lvls", "scop" };
inline constexpr std::array<const char*, 5> sectionTitles { "FREQ", "MAP", "CORR", "LVLS", "SCOP" };

}
