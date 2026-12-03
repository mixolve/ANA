#pragma once

#include "PointerInput.h"
#include <optional>

namespace ana::ui
{
#if JUCE_MAC
namespace value_drag_cursor
{
void hideNativeCursor();
void showNativeCursor();
}
#endif

class ValueDragCursor final : private juce::Timer
{
public:
    ~ValueDragCursor() override
    {
        end();
        reveal();
    }

    void hold(const juce::MouseEvent& event)
    {
        if (revealPending) reveal();
        if (source.has_value()) return;

        source = event.source;
        ++hiddenValueDrags;
        returnPosition = event.getMouseDownScreenPosition().toFloat();
        component = event.eventComponent;

       #if JUCE_MAC
        if (source->isMouse()) value_drag_cursor::hideNativeCursor();
       #endif

        unbounded = source->canDoUnboundedMovement() && !source->isUnboundedMouseMovementEnabled();
        if (unbounded) source->enableUnboundedMouseMovement(true);
        if (component != nullptr)
        {
            original = component->getMouseCursor();
            component->setMouseCursor(juce::MouseCursor::NoCursor);
        }
        source->hideCursor();
        startTimer(50);
    }

    void end()
    {
        if (!source.has_value() || revealPending) return;
        if (unbounded) source->enableUnboundedMouseMovement(false);
        unbounded = false;
        source->setScreenPosition(returnPosition);
        // Keep NoCursor through mouseUp and the synthetic move after the warp,
        // as the host and JUCE may both refresh the cursor during that time.
        source->hideCursor();
        revealPending = true;
        revealDeadline = juce::Time::getMillisecondCounterHiRes() + 40.0;
        startTimer(10);
    }

private:
    void reveal()
    {
        stopTimer();
        if (!source.has_value()) return;
        revealPending = false;
        if (component != nullptr) component->setMouseCursor(original);
        component = nullptr;
        source->revealCursor();
        source->forceMouseCursorUpdate();
       #if JUCE_MAC
        if (source->isMouse()) value_drag_cursor::showNativeCursor();
       #endif
        --hiddenValueDrags;
        source->triggerFakeMove();
        source.reset();
    }

    void timerCallback() override
    {
        const auto pressed = source->getCurrentModifiers().isAnyMouseButtonDown();
        if (!revealPending)
        {
            if (!pressed) end();
            return;
        }
        if (!pressed && source->getScreenPosition().getDistanceFrom(returnPosition) > 1.5f
            && juce::Time::getMillisecondCounterHiRes() < revealDeadline)
        {
            source->setScreenPosition(returnPosition);
            return;
        }
        reveal();
    }

    std::optional<juce::MouseInputSource> source;
    juce::Component::SafePointer<juce::Component> component;
    juce::MouseCursor original;
    juce::Point<float> returnPosition;
    double revealDeadline = 0.0;
    bool unbounded = false;
    bool revealPending = false;
};
}
