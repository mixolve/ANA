#pragma once

#include "NumericValueBox.h"
#include "ParameterControl.h"

namespace ana::ui
{
inline const juce::Identifier controlHelpEnabledProperty { "ana.control.help.enabled" };

class ControlHelp
{
public:
    static juce::Rectangle<int> boundsFor(juce::Rectangle<int> bounds)
    {
        return bounds.reduced(gap.pixels(), 0).withTrimmedTop(2 * gap.pixels()).withHeight(controlHeight);
    }

    void update(juce::Component& owner, bool enabled = true)
    {
        const auto bounds = boundsFor(owner.getLocalBounds());
        if (!enabled || !owner.isShowing())
        {
            show(owner, bounds, {});
            return;
        }
        if (juce::ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown()
            || hiddenValueDrags > 0) return;

        const auto screen = juce::Desktop::getMousePosition();
        juce::Component* target = nullptr;
       #if JUCE_MAC
        const auto& topProperties = owner.getTopLevelComponent()->getProperties();
        if (topProperties.contains(auxiliaryPointerInside))
        {
            if (bool(topProperties[auxiliaryPointerInside]))
                target = owner.getComponentAt(owner.getLocalPoint(nullptr, screen));
        }
        else
       #endif
            target = juce::Desktop::getInstance().findComponentAt(screen);

        if (target != nullptr && owner.isParentOf(target))
            for (; target != nullptr && target != &owner; target = target->getParentComponent())
                if (auto hint = describe(*target); hint.isNotEmpty())
                {
                    show(owner, bounds, uppercaseText(hint));
                    return;
                }
        show(owner, bounds, {});
    }

    void paint(juce::Graphics& graphics, juce::Component& owner)
    {
        if (text.isEmpty()) return;
        const auto bounds = boundsFor(owner.getLocalBounds());
        const juce::Graphics::ScopedSaveState state(graphics);
        if (!graphics.reduceClipRegion(bounds)) return;
        graphics.setColour(background);
        graphics.fillRect(bounds);
        graphics.setColour(white);
        const auto font = makeFont();
        graphics.setFont(font);
        const auto elapsed = juce::jmax(0.0, juce::Time::getMillisecondCounterHiRes() - startedAt - 800.0);
        if (drawLoopingText(graphics, text, bounds.reduced(gap.pixels(), 0), font,
                            juce::Justification::centredLeft, elapsed * 0.002))
            scheduleMarqueeRepaint(owner, marqueePending);
    }

private:
    struct Hint { const char* key; const char* description; };

    template <size_t count>
    static juce::String lookup(const juce::String& key, const Hint (&hints)[count])
    {
        for (const auto& hint : hints)
            if (key == hint.key) return hint.description;
        return {};
    }

    static juce::String caption(juce::String title)
    {
        return uppercaseText(title.replaceCharacters("\n\r-", "   ").trim());
    }

    static juce::String describe(juce::Component& component)
    {
        const auto& properties = component.getProperties();
        if (auto hint = properties["controlHelp"].toString(); hint.isNotEmpty()) return hint;

        static constexpr Hint identities[] {
            { "unit.main.track-info", "TRACK. Shows the current track name and its number when the host provides one." },
            { "dock-scroll", "DOCK. Drag or use the wheel here to scroll the pinned controls." },
            { "dock-sort", "S. Enables drag sorting for the pinned controls in the expanded dock." },
            { "dock-vertical", "V. Changes the orientation of the collapsed dock." },
            { "dock-collapse", "C. Collapses or expands the settings dock." },
            { "vertical-scroll-invert-show", "IS (INVERT SHOW). Shows parameter values at rest and their names on hover." },
            { "vertical-scroll-help-toggle", "?. Enables or disables control explanations on hover." },
            { "osc-status", "OSC STATUS. Shows whether the input port is available." },
        };
        if (auto hint = lookup(component.getName(), identities); hint.isNotEmpty()) return hint;
        if (auto hint = lookup(component.getComponentID(), identities); hint.isNotEmpty()) return hint;
        if (dynamic_cast<SlotIndicator*>(&component) != nullptr)
            return "SL. Assigns or removes this parameter from the host automation and OSC slots.";
        if (component.getName().startsWith("host-slot-"))
            return "SLOT. Drag to move the assignment. Ctrl-click copies its OSC address. Ctrl+Shift-click clears it.";
        if (dynamic_cast<RangeSlider*>(&component) != nullptr)
            return "ZOOM. Drag an end to change the visible range or drag between the ends to pan.";

        static constexpr Hint labels[] {
            { "MODE", "Switches analysis between realtime input and offline audio when the host supports it." },
            { "DISPLAY", "Selects the analyzer shown in the main window." },
            { "FREEZE", "Pauses the live display on the current analysis frame." },
            { "COMPEN SATION", "Offsets the signal level used by the realtime analyzer in dB. The audio output is unchanged." },
            { "SCREEN SAVER", "Enables the animation overlay." },
            { "DOCK SIZE", "Sets the number of pinned controls visible in the collapsed dock." },
            { "WINDOW WIDTH", "Sets the width of the settings window in control columns." },
            { "ALWAYS ON TOP", "Keeps the settings window above other windows." },
            { "SLOTS", "Opens the host automation and OSC assignment list." },
            { "SNAP SHOTS", "Opens the spectrum snapshot editor." },
            { "MONITOR", "In offline mode, follows the track selected in REAPER." },
            { "KEEP SECOND", "Keeps the second take when updating the monitored track." },
            { "REFRESH", "Forces a fresh offline analysis, including when MONITOR is active." },
            { "BACK", "Returns to the settings controls." },
            { "ABOUT", "Opens information about ANA. Use BACK to return." },
            { "OSC", "Enables Open Sound Control input and feedback." },
            { "IN PORT", "Sets the UDP port where ANA receives OSC messages." },
            { "OUT PORT", "Sets the UDP port where ANA sends OSC feedback." },
            { "HOST", "Sets the destination address for OSC feedback." },
            { "ADD", "Adds a snapshot slot." },
            { "IMPORT ALL", "Imports multiple snapshot files." },
            { "MAKE SNAP", "Captures the current spectrum into the selected snapshot." },
            { "VISI BILITY", "Toggles the selected snapshot's visibility." },
            { "COLOUR", "Changes the colour of the selected snapshot." },
            { "EXPORT ONE", "Exports the selected snapshot to a file." },
            { "EXPORT ALL", "Exports all captured snapshots as separate files in the selected folder." },
            { "IMPORT ONE", "Imports a snapshot into the selected slot." },
            { "RENAME", "Edits the selected snapshot's name." },
            { "DELETE", "Removes the selected snapshot." },
            { "PLAY ON PAUSE", "Starts the animation when playback stops." },
            { "FFT SIZE", "Sets FFT frame length. A longer frame improves frequency resolution." },
            { "FFT OVERLAP", "Sets the overlap between adjacent FFT frames." },
            { "AVG TIME", "Sets the averaging time of the spectral measurement." },
            { "SMOO THING", "Sets the amount of smoothing across frequencies." },
            { "FREQ SCALE", "Selects how frequencies are distributed across the horizontal axis." },
            { "TIME BASE", "Switches the time window between milliseconds and musical notes." },
            { "OVERALL FULL", "Switches the offline scope to the entire source." },
            { "CLEAR", "Clears the scope history." },
            { "XOVERS", "Sets the number of crossover splits in the scope." },
            { "VERTICAL SCROLL", "Scrolls the current page up or down. Drag or use the wheel over this tile." },
            { "DOCK", "Scrolls the pinned controls. Drag or use the wheel over this tile." },
        };
        juce::String title;
        const auto* numeric = dynamic_cast<NumericValueBox*>(&component);
        const auto* parameter = component.findParentComponentOfClass<ParameterControl>();
        if (numeric != nullptr)
            title = caption(numeric->getSquareCaption());
        else if (auto* button = dynamic_cast<juce::Button*>(&component))
            title = caption(button->getButtonText());

        if (title == "MODE" && parameter != nullptr && parameter->getParameterId() == "corr/mode")
            return "MODE. Selects phase, frequency-domain or signed correlation.";
        if (title == "GAIN" && numeric != nullptr && parameter == nullptr)
            return "GAIN. Adjusts the selected snapshot's display level.";
        if (auto hint = lookup(title, labels); hint.isNotEmpty()) return title + ". " + hint;
        if (numeric != nullptr && numeric->isScrollTile())
            return title + ". Drag or use the wheel here to scroll this row horizontally.";
        if (title.startsWith("CURSOR "))
            return title + ". Controls this part of the graph cursor and its readout.";
        if (title.startsWith("ZOOM "))
            return title + ". Shows or hides this axis's zoom control.";
        if (auto* tooltip = dynamic_cast<juce::TooltipClient*>(&component))
            if (auto hint = tooltip->getTooltip(); hint.isNotEmpty()) return hint;
        if (title.isEmpty()) return {};
        if (numeric != nullptr)
            return title + ". Adjusts the setting. Where available, click R on the indicator to reset.";
        return title + ". Click to activate this control.";
    }

    void show(juce::Component& owner, juce::Rectangle<int> bounds, juce::String hint)
    {
        if (text == hint) return;
        text = std::move(hint);
        startedAt = juce::Time::getMillisecondCounterHiRes();
        owner.repaint(bounds);
    }

    juce::String text;
    double startedAt = 0.0;
    bool marqueePending = false;
};
}
