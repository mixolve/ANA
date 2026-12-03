#pragma once
#include "HostSlots.h"
#include "Theme.h"
#include "SquareControl.h"
class SlotIndicator final : public juce::Component, private juce::Timer
{
public:
    SlotIndicator() { setName("SL"); setWantsKeyboardFocus(false); }
    void bind(HostSlots* slotsIn,std::function<juce::String()> targetIn)
    {
        slots=slotsIn; target=std::move(targetIn);
        lastTarget.clear(); lastAssigned=false;
        repaint();
        if (isShowing()) startTimerHz(10);
    }
    bool hasTarget() const { return slots && target && target().isNotEmpty(); }
    std::function<void()> onMark;
    void copyBindingFrom(const SlotIndicator& other) { bind(other.slots,other.target); }
    void layout(juce::Rectangle<int> bounds,bool show)
    {
        setBounds(ana::ui::square::footerBounds(bounds));
        setVisible(show);
        toFront(false);
    }
    void visibilityChanged() override
    {
        if (isShowing()) startTimerHz(10);
        else { stopTimer(); pressed=marking=false; }
    }
    void mouseDown(const juce::MouseEvent& e) override
    {
        marking=e.mods.isCtrlDown() && !e.mods.isShiftDown() && !e.mods.isAltDown() && !e.mods.isCommandDown() && onMark!=nullptr;
        pressed=!marking && e.mods.isLeftButtonDown() && hasTarget(); repaint();
    }
    void mouseUp(const juce::MouseEvent& e) override
    {
        const bool clicked=getLocalBounds().contains(e.getPosition()) && !e.mouseWasDraggedSinceMouseDown();
        if(std::exchange(marking,false)) { if(clicked && onMark) onMark(); }
        else if(std::exchange(pressed,false) && clicked && hasTarget()) slots->toggle(target());
        repaint();
    }
    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        // A child SL must not trap Settings/Dock wheel scrolling.
        if (auto* viewport = findParentComponentOfClass<juce::Viewport>())
            viewport->mouseWheelMove(e.getEventRelativeTo(viewport), wheel);
        else
            juce::Component::mouseWheelMove(e, wheel);
    }
    void paint(juce::Graphics& g) override
    {
        const auto id=target?target():juce::String(); const bool available=slots && id.isNotEmpty();
        const bool assigned=available && slots->assigned(id);
        const bool hovering = hover.ready(available);
        g.fillAll(!available?juce::Colour(0xff888888):pressed?ana::ui::white:hovering?juce::Colour(0xff666666):assigned?ana::ui::white:ana::ui::light);
        ana::ui::square::drawEmbeddedButtonText(g,"SL",getLocalBounds(),hovering && !pressed?ana::ui::white:ana::ui::background);
    }
private:
    HostSlots* slots=nullptr;
    std::function<juce::String()> target;
    bool pressed=false,marking=false;
    ana::ui::square::Hover hover { *this };
    juce::String lastTarget;
    bool lastAssigned = false;
    void timerCallback() override
    {
        if (!isShowing()) { stopTimer(); return; }
        const auto id=target?target():juce::String();
        const bool assigned=slots && id.isNotEmpty() && slots->assigned(id);
        if (id != lastTarget || assigned != lastAssigned)
        {
            lastTarget = id;
            lastAssigned = assigned;
            repaint();
        }
    }
};
