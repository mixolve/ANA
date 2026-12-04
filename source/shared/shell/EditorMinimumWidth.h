#pragma once

#include "Theme.h"
#include "shared/lvls/View.h"

namespace ana::ui
{
inline constexpr int minimumTrackNameWidth = 40;

inline int minimumMainEditorWidth() noexcept
{
    constexpr int navWidth = 0;
    // Measure actual control widths to match the editor; TAKE and KST share a slot.
    const auto offlineActionsWidth = textControlWidth("inf")
        + textControlWidth("osc") + textControlWidth("sett")
        + textControlWidth("snapsh") + textControlWidth(2)
        + textControlWidth("refr")
        + juce::jmax(textControlWidth("TAKE"), textControlWidth("KST"))
        + 7 * gap.pixels();
    const auto locationWidth = juce::jmax(textControlWidth("TRACK"), textControlWidth("MONITOR"))
        + gap.pixels();
    const auto offlineHeaderWidth = 2 * gap.pixels() + navWidth
        + gap.pixels() + textControlWidth(3)
        + gap.pixels() + minimumTrackNameWidth
        + gap.pixels() + offlineActionsWidth
        + textControlWidth("OF") + gap.pixels()
        + locationWidth + 1; // keep track name visible without a threshold match

    const auto realtimeActionsWidth = textControlWidth("inf")
        + textControlWidth("sett") + textControlWidth("snapsh")
        + textControlWidth("osc") + textControlWidth("FRZ")
        + textControlWidth("clear") + textControlWidth("OF")
        + 7 * gap.pixels();
    const auto realtimeHeaderWidth = 2 * gap.pixels() + navWidth
        + dragHandleSlotWidth + gap.pixels() + realtimeActionsWidth;

    const auto lvlsWidth = 2 * gap.pixels()
        + LvlsView::minimumWidth(controlHeight + gap.pixels());

    return juce::jmax(juce::jmax(offlineHeaderWidth, realtimeHeaderWidth), lvlsWidth);
}
}
