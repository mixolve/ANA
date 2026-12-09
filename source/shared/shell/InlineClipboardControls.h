#pragma once

#include "SquareControl.h"

#include <functional>
#include <utility>

// AVA's inline clipboard menu adapted to ANA's square footer. It temporarily
// paints over the ordinary SL/other embedded controls without changing their
// bindings, callbacks or state.
class AnaInlineClipboardControls final : public juce::Component
{
public:
    AnaInlineClipboardControls()
    {
        setComponentID("value-editor-inline-clipboard");
        setOpaque(true);
        setWantsKeyboardFocus(false);
        setMouseClickGrabsKeyboardFocus(false);
        setVisible(false);
    }

    void open(bool copyAllowed, bool pasteAllowed, std::function<void(bool)> action)
    {
        canCopy = copyAllowed;
        canPaste = pasteAllowed;
        onSelect = std::move(action);
        pressed = hovered = -1;
        setVisible(true);
        repaint();
    }

    void close()
    {
        setVisible(false);
        pressed = hovered = -1;
        onSelect = {};
    }

    void paint(juce::Graphics& g) override
    {
        // Erase all of the original footer, not just the two button cells.
        g.fillAll(ana::ui::dark);
        for (int index = 0; index < 2; ++index)
        {
            const auto bounds = cell(index);
            const auto enabled = index == 0 ? canCopy : canPaste;
            const auto highlighted = enabled && (hovered == index || pressed == index);
            g.setColour(!enabled ? ana::ui::square::disabled
                        : highlighted ? ana::ui::white : ana::ui::light);
            g.fillRect(bounds);
            ana::ui::square::drawEmbeddedButtonText(g, index == 0 ? "CP" : "PST",
                bounds, ana::ui::background, true);
        }
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        pressed = event.mods.isLeftButtonDown() && !event.mods.isPopupMenu()
            ? enabledIndexAt(event.getPosition()) : -1;
        repaint();
    }

    void mouseDrag(const juce::MouseEvent& event) override
    {
        hovered = enabledIndexAt(event.getPosition());
        repaint();
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        const auto index = std::exchange(pressed, -1);
        repaint();
        if (index < 0 || index != enabledIndexAt(event.getPosition())
            || event.mouseWasDraggedSinceMouseDown()) return;
        const auto action = onSelect;
        if (action != nullptr) action(index == 1);
    }

    void mouseMove(const juce::MouseEvent& event) override
    {
        const auto index = enabledIndexAt(event.getPosition());
        if (index != hovered) { hovered = index; repaint(); }
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        hovered = -1;
        repaint();
    }

private:
    juce::Rectangle<int> cell(int index) const
    {
        const auto bounds = getLocalBounds();
        const auto gap = ana::ui::square::innerGap;
        const auto half = (bounds.getWidth() - gap) / 2;
        return index == 0 ? bounds.withWidth(half)
            : bounds.withLeft(bounds.getX() + half + gap);
    }

    int enabledIndexAt(juce::Point<int> point) const
    {
        if (canCopy && cell(0).contains(point)) return 0;
        if (canPaste && cell(1).contains(point)) return 1;
        return -1;
    }

    std::function<void(bool)> onSelect;
    bool canCopy = false, canPaste = false;
    int pressed = -1, hovered = -1;
};
