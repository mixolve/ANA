#pragma once
#include "ValueEditor.h"
#include "NumericTextRaster.h"
#include "SquareControl.h"
#include "SlotIndicator.h"
#include <optional>

class NumericValueBox final : public juce::Component, private juce::Slider::Listener, private juce::Timer
{
public:
    explicit NumericValueBox(juce::Slider& slider) : target(slider)
    {
        addChildComponent(slotIndicator);
        slotIndicator.onMark=[this] { if(onMark) onMark(); };
        setWantsKeyboardFocus(false);
        setMouseClickGrabsKeyboardFocus(false);
        target.addListener(this);
        juce::Desktop::getInstance().addGlobalMouseListener(&external);
    }
    ~NumericValueBox() override
    {
        resetWheelChoiceGesture();
        if (!isSquare()) juce::Desktop::getInstance().removeGlobalMouseListener(&external);
        target.removeListener(this);
        hideEditor(true);
    }
    void setSquareStyle(std::function<juce::String()> title)
    {
        const auto wasSquare = isSquare();
        idleText = std::move(title);
        if (isSquare() != wasSquare)
        {
            auto& desktop = juce::Desktop::getInstance();
            if (isSquare()) desktop.removeGlobalMouseListener(&external);
            else desktop.addGlobalMouseListener(&external);
        }
        if (isSquare() && !squareHover.has_value()) squareHover.emplace(*this, true);
        if (!isSquare()) squareHover.reset();
        resized();
        repaint();
    }
    void bindHostSlots(HostSlots* slots,std::function<juce::String()> targetId) { slotIndicator.bind(slots,std::move(targetId)); }
    std::unique_ptr<NumericValueBox> createDockCopy()
    {
        auto copy=std::make_unique<NumericValueBox>(target);
        copy->bottomSlotVisible=bottomSlotVisible;
        copy->slotIndicator.copyBindingFrom(slotIndicator);
        copy->setSquareStyle(idleText); copy->setDiscreteChoiceCount(choiceCount);
        if (scrollTilePresentation)
        {
            copy->setScrollTilePresentation(keepScrollCaptionActive);
            copy->setScrollOverflowAvailable(scrollOverflowAvailable);
        }
        copy->setDragUnitStep(dragUnitStep);
        copy->setBinaryToggle(binaryToggle);
        copy->setCommitDiscreteOnRelease(commitDiscreteOnRelease);
        copy->setNumericControlEnabled(numeric); copy->displayTextProvider=displayTextProvider;
        copy->onClick=onClick; copy->onChoiceClicked=onChoiceClicked;
        copy->onDiscreteEdited=onDiscreteEdited; copy->onResetRequested=onResetRequested;
        return copy;
    }
    void setSlotIndicatorVisible(bool visible) { bottomSlotVisible=visible; resized(); repaint(); }
    void setSquareFooterVisible(bool visible) { squareFooterVisible = visible; resized(); repaint(); }
    // AVA-style viewport control: always show its caption instead of the 00-99
    // scroll position, even on hover or with INVERT SHOW enabled. No text editor.
    void setScrollTilePresentation(bool keepCaptionWhenInactive = true)
    {
        scrollTilePresentation = true;
        keepScrollCaptionActive = keepCaptionWhenInactive;
        hideEditor(true);
        repaint();
    }
    bool isScrollTile() const noexcept { return scrollTilePresentation; }
    // Like AVA, a horizontal scroll tile keeps its readable caption when the
    // viewport fits. Hover, gestures and the moving marker remain inactive.
    void setScrollOverflowAvailable(bool available)
    {
        if (scrollOverflowAvailable == available) return;
        scrollOverflowAvailable = available;
        if (!available) cancelGesture();
        repaint();
    }
    bool isScrollOverflowAvailable() const noexcept { return scrollOverflowAvailable; }
    bool keepsScrollCaptionActive() const noexcept { return scrollTilePresentation && keepScrollCaptionActive; }
    void setSquareDragScale(double scale) { squareDragScale = scale; }
    void setDiscreteChoiceCount(int count)
    {
        if (choiceCount != count) resetWheelChoiceGesture();
        choiceCount=count;
        resized(); repaint();
    }
    void setDiscreteAction(const juce::String& title, std::function<void()> action)
    {
        target.setRange(0.0, 1.0, 1.0);
        target.setValue(0.0, juce::dontSendNotification);
        setSquareStyle([title] { return title; });
        setNumericControlEnabled(false);
        setDiscreteChoiceCount(2);
        setBinaryToggle(true); // Action controls retain press feedback; choice lists do not.
        setSlotIndicatorVisible(false);
        displayTextProvider = [] { return juce::String("OFF"); };
        auto* slider = &target;
        onChoiceClicked = [slider, action](int)
        {
            slider->setValue(0.0, juce::dontSendNotification);
            if (action) action();
        };
        onDiscreteEdited = [slider, action]
        {
            const auto triggered = slider->getValue() >= 0.5;
            slider->setValue(0.0, juce::dontSendNotification);
            if (triggered && action) action();
        };
    }
    void setDragUnitStep(double step) { dragUnitStep = step; }
    // Only actual boolean toggles preview their next position while held.
    // Two-item choice lists commit on mouse-up without a toggle preview.
    void setBinaryToggle(bool enabled) { binaryToggle = enabled; repaint(); }
    // Opt in to AVA-style discrete choices: preview during dragging and
    // apply the new value only when the mouse button is released.
    void setCommitDiscreteOnRelease(bool enabled) { commitDiscreteOnRelease = enabled; }
    std::function<void()> onInteractionBegin;
    std::function<void(int)> onChoiceClicked;
    std::function<void()> onResetRequested;
    std::function<bool()> isMarked;
    std::function<void()> onMark;
    bool isSquare() const { return idleText != nullptr; }
    juce::String getSquareCaption() const { return idleText ? idleText() : juce::String(); }
    bool isDiscreteGestureActive() const noexcept { return squareDrag.active() || wheelChoiceActive || pressed; }
    void cancelGesture() { squareDrag.end(false); direct.end(); pressed=false;
        marking=false; railPressed=false; resetHandlePressed=false; resetWheelChoiceGesture(); }
    void setNumericControlEnabled(bool enabled) { numeric=enabled; resized(); repaint(); }
    // Disabling the parameter must not disable its independent SL assignment button.
    void setInteractionEnabled(bool enabled)
    {
        // Dock copies are synchronized frequently; a no-op update must not
        // repaint or restart editing/hover state on every timer tick.
        if (interactive == enabled) return;
        if (!enabled) { cancelGesture(); hideEditor(true); }
        interactive=enabled;
        repaint();
    }
    bool isInteractionEnabled() const noexcept { return interactive; }
    void paint(juce::Graphics& g) override
    {
        if (isSquare()) { ana::ui::square::paintBody(g,getLocalBounds()); paintSquare(g);
            if(isMarked && isMarked()) { g.setColour(ana::ui::white); g.drawRect(getLocalBounds(),1); } return; }
        const auto editing = editor != nullptr;
        const auto hoverAmount = editing ? 0.0f : hover.amount(interactive && ana::ui::isMouseHovering(*this));
        ControlAppearance(false, hoverAmount, editing).paintBackground(g, getLocalBounds());
    }
    void paintOverChildren(juce::Graphics& g) override
    {
        if (isSquare()) return;
        const auto editing=editor!=nullptr;
        ControlAppearance style(false,editing?0.0f:hover.amount(interactive && ana::ui::isMouseHovering(*this)),editing);
        style.paintFrame(g,getLocalBounds());
        if(editor) return;
        const auto text=uppercaseText(displayTextProvider?displayTextProvider():target.getTextFromValue(target.getValue()));
        const auto textBounds=getLocalBounds().reduced(ana::ui::gap.pixels(),0);
        const auto elapsed=juce::Time::getMillisecondCounterHiRes()*0.001;
        const auto scrolling=textRaster.prepare(text,getLocalBounds(),textBounds,
            g.getInternalContext().getPhysicalPixelScaleFactor(),elapsed);
        g.setFont(ana::ui::makeFont()); g.setColour(interactive?style.contentColour():ana::ui::light);
        textRaster.draw(g);
        if(scrolling) ana::ui::scheduleMarqueeRepaint(*this,marqueePending);
    }
    void resized() override
    {
        slotIndicator.layout(getLocalBounds(),isSquare() && bottomSlotVisible);
        if(editor)
        {
            // SlotIndicator::layout raises SL on every resize. The modal text
            // editor (and its temporary CP/PST footer) must remain above it.
            editor->toFront(false);
            if(isSquare())
            {
                // Use the exact same caption rectangle as paintSquare(). The
                // bottom slot occupies 14 px, and centring the editor in that
                // area otherwise moves the text, selection and caret down.
                const auto text=squareCaptionBounds();
                editor->setBorder(juce::BorderSize<int>(text.getY(),text.getX(),
                    getHeight()-text.getBottom(),getWidth()-text.getRight()));
                editor->setBounds(getLocalBounds());
                editor->setInlineClipboardBounds(bottomSlotVisible || squareFooterVisible
                    ? ana::ui::square::footerBounds(getLocalBounds()) : juce::Rectangle<int>());
            }
            else ana::ui::alignInlineEditorText(*editor,getLocalBounds(),
                getLocalBounds().getCentreY()+ana::ui::readoutVerticalOffset());
        }
    }
    void visibilityChanged() override
    { if(!isShowing()) { cancelGesture(); hideEditor(true); } }
    void enablementChanged() override { setInteractionEnabled(isEnabled()); }
    void mouseExit(const juce::MouseEvent&) override
    {
        // A wheel/trackpad gesture may finish after the cursor has left the tile.
        // Its marker must still snap to the nearest choice when input stops.
        if (!isSquare()) { pressed=false; repaint(); }
    }
    void mouseDown(const juce::MouseEvent& event) override
    {
        if (isSquare() && event.originalComponent != this) return;
        finishWheelChoiceGesture(true);
        railPressed = resetHandlePressed = false;
        if (scrollTilePresentation && !scrollOverflowAvailable) return;
        // Match AVA: the entire top potentiometer rail is inert for dragging.
        // Only a plain left click on the moving marker may request a reset.
        if (isSquare() && (numeric || choiceCount > 1)
            && ana::ui::square::rail(getLocalBounds()).contains(event.getPosition()))
        {
            // Do not start a parameter gesture from a passive handle.
            if (canResetUsingHandle() && onInteractionBegin) onInteractionBegin();
            railPressed = true;
            resetHandlePressed = canResetUsingHandle() && event.mods.isLeftButtonDown()
                && !event.mods.isPopupMenu() && !event.mods.isAnyModifierKeyDown()
                && getResetHandleBounds().contains(event.getPosition());
            // Transition hover -> pressed immediately on mouse-down.
            if (resetHandlePressed) repaint(getResetHandleBounds());
            return;
        }
        if(isSquare() && onMark && event.mods.isCtrlDown()
            && !event.mods.isShiftDown() && !event.mods.isAltDown() && !event.mods.isCommandDown()
            && (event.mods.isLeftButtonDown() || event.mods.isRightButtonDown()))
        { marking=true; return; }
        if(onInteractionBegin) onInteractionBegin();
        if(isSquare())
        {
            if(!interactive || !isEnabled() || editor || event.originalComponent!=this || !event.mods.isLeftButtonDown()) return;
            if (event.mods.isPopupMenu()) return;
            pressed=true;
            // AVA-style two-position choices (including discrete lists
            // backed by a two-step slider) are click-only: no value drag.
            if (!isTwoPositionDiscrete() && (numeric || choiceCount > 1))
                squareDrag.begin(target,choiceCount,dragUnitStep,squareDragScale,commitDiscreteOnRelease);
            repaint(); return;
        }
        if(canAdjust() && event.mods.isCtrlDown()
            && direct.begin(event.getEventRelativeTo(this),getLocalBounds(),target)) return;
        if(event.originalComponent != this || event.mods.isCtrlDown()) return;
        pressed=interactive && event.mods.isLeftButtonDown();
    }
    void mouseDrag(const juce::MouseEvent& event) override
    {
        if(isSquare())
        {
            if (railPressed)
            {
                if (event.getDistanceFromDragStart() >= 4 || event.mouseWasDraggedSinceMouseDown())
                {
                    if (std::exchange(resetHandlePressed, false)) repaint(getResetHandleBounds());
                }
                return;
            }
            if (!squareDrag.active()) return;
            squareDrag.drag(event,ana::ui::square::rail(getLocalBounds()).getWidth()-ana::ui::square::indicatorSize);
            repaint(); return;
        }
        if(!direct.isActive()) return;
        if(event.mods.isCtrlDown()) direct.drag(event); else direct.end();
    }
    void mouseUp(const juce::MouseEvent& event) override
    {
        if(isSquare())
        {
            if (std::exchange(railPressed, false))
            {
                const auto doReset = std::exchange(resetHandlePressed, false)
                    && canResetUsingHandle() && getResetHandleBounds().contains(event.getPosition())
                    && !event.mouseWasDraggedSinceMouseDown() && !event.mods.isPopupMenu()
                    && !event.mods.isAnyModifierKeyDown();
                // Release pressed -> hover before invoking a reset callback.
                repaint();
                if (doReset)
                {
                    const auto reset = onResetRequested;
                    reset();
                }
                return;
            }
            if(std::exchange(marking,false))
            { if(!event.mouseWasDraggedSinceMouseDown() && getLocalBounds().contains(event.getPosition()) && onMark) onMark(); repaint(); return; }
            const auto dragged=squareDrag.active() && squareDrag.wasDragged();
            squareDrag.end(true);
            // A two-position *choice list* commits its original press on
            // mouse-up even when the pointer was dragged outside the tile.
            // Bool toggles and momentary push actions still cancel on exit.
            const auto twoChoiceList = isTwoPositionDiscrete() && !binaryToggle;
            const auto releasedInActionArea = isTwoPositionDiscrete()
                ? squareCaptionBounds().contains(event.getPosition())
                : getLocalBounds().contains(event.getPosition());
            const auto clicked = pressed && interactive && isEnabled() && !dragged
                && !event.mods.isPopupMenu()
                && (twoChoiceList || (releasedInActionArea && !event.mouseWasDraggedSinceMouseDown()));
            pressed=false; repaint();
            if(clicked)
            {
                if(choiceCount>1 && onChoiceClicked) onChoiceClicked(event.mods.isShiftDown() ? -1 : 1);
                else if(onClick) onClick();
                else showEditor();
            }
            else if(dragged && choiceCount>1 && onDiscreteEdited)
                onDiscreteEdited();
            return;
        }
        if(direct.isActive()) { direct.end(); return; }
        if(event.originalComponent != this) return;
        const auto clicked=pressed && contains(event.getPosition()) && !event.mouseWasDraggedSinceMouseDown();
        pressed=false;
        if(clicked) { if(onClick) onClick(); else showEditor(); }
    }
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
    {
        // Viewport tiles retain their own (opposite-direction) scrolling.
        // For other adjustable values, use the wheel/trackpad gesture:
        // ordinary wheels use Y, and trackpads use the dominant X/Y axis.
        const auto local = event.getEventRelativeTo(this);
        const bool inside = getLocalBounds().contains(local.getPosition());
        const bool canWheelAdjust = !scrollTilePresentation && interactive && isEnabled() && isShowing()
            && !isCurrentlyBlockedByAnotherModalComponent() && editor == nullptr
            && !squareDrag.active() && !direct.isActive() && !pressed && !railPressed && !marking
            && !resetHandlePressed
            // Two-item choice lists, toggles and binary stepped parameters
            // must not react to wheel or smooth trackpad gestures.
            && !isTwoPositionDiscrete() && (numeric || choiceCount > 2)
            && target.getMaximum() > target.getMinimum()
            && !event.mods.isCtrlDown() && !event.mods.isAltDown() && !event.mods.isCommandDown()
            && inside;
        if (!canWheelAdjust)
        {
            // Do not turn a wheel over another control into a parameter edit.
            // A SCROLL tile must still delegate to its containing viewport.
            if (event.originalComponent == this)
                juce::Component::mouseWheelMove(event, wheel);
            return;
        }

        const auto delta = std::abs(wheel.deltaX) > std::abs(wheel.deltaY)
            ? wheel.deltaX : wheel.deltaY;
        if (delta == 0.0f) return;

        if (onInteractionBegin) onInteractionBegin(); // Refresh dynamic parameter bindings.

        const auto railTravel = isSquare()
            ? ana::ui::square::rail(getLocalBounds()).getWidth() - ana::ui::square::indicatorSize
            : getWidth() - 4;
        // One wheel delta equals 1/4 of an 80px
        // control's drag, with exactly the same Shift fine-adjustment factor.
        const auto increment = double(delta) * (double(ana::ui::square::size) / 4.0)
            * (event.mods.isShiftDown() ? 0.1 : 1.0)
            / (4.0 * juce::jmax(1, railTravel));
        if (increment == 0.0) return;

        if (choiceCount > 2)
        {
            // The indicator follows fractional wheel/trackpad movement exactly
            // as it follows a pointer drag. The selected value is quantised;
            // only the indicator is allowed to occupy intermediate positions.
            // Stop detection ends the gesture and snaps it to the nearest step.
            if (wheelChoiceActive
                && !juce::approximatelyEqual(wheelChoiceLastValue, target.getValue()))
                resetWheelChoiceGesture(); // The host or another control changed the value.
            if (!wheelChoiceActive)
            {
                wheelChoiceActive = true;
                wheelChoicePosition = ValueRange::rangePosition(target);
                wheelChoiceLastValue = target.getValue();
                wheelChoiceGesture = std::make_unique<juce::Slider::ScopedDragNotification>(target);
            }

            // Match the pointer drag's wrap-around range for multi-choice lists.
            const auto period = double(choiceCount) / double(choiceCount - 1);
            wheelChoicePosition = std::fmod(wheelChoicePosition + increment, period);
            if (wheelChoicePosition < 0.0) wheelChoicePosition += period;
            const auto selected = juce::roundToInt(
                juce::jlimit(0.0, 1.0, wheelChoicePosition) * double(choiceCount - 1));
            if (!commitDiscreteOnRelease)
            {
                // Ordinary multi-position lists apply the nearest choice during
                // motion, but the marker itself stays at the free wheel position.
                const auto nextValue = target.proportionOfLengthToValue(double(selected) / double(choiceCount - 1));
                if (!juce::approximatelyEqual(nextValue, target.getValue()))
                {
                    target.setValue(nextValue, juce::sendNotificationSync);
                    wheelChoiceLastValue = target.getValue();
                    if (onDiscreteEdited) onDiscreteEdited();
                }
            }
            // WINDOW WIDTH and other release-only controls do not apply their
            // value until the wheel/trackpad has been idle for this interval.
            startTimer(170);
            repaint();
            return;
        }

        const auto position = juce::jlimit(0.0, 1.0,
            ValueRange::rangePosition(target) + increment);
        const auto value = ValueRange::valueAt(target, position);
        if (juce::approximatelyEqual(value, target.getValue())) return;
        juce::Slider::ScopedDragNotification gesture(target);
        target.setValue(value, juce::sendNotificationSync);
    }
    bool isBeingEdited() const { return editor!=nullptr; }
    void showEditor()
    {
        if(!interactive || !isEnabled() || editor || choiceCount>0 || scrollTilePresentation) return;
        if (auto* text = dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()))
            if (getTopLevelComponent()->isParentOf(text) && text->getComponentID() != "settings-search-input")
            {
                text->grabKeyboardFocus();
                return;
            }
        hover.inherit(false);
        editor=std::make_unique<ValueEditor>();
        if (onReadoutClipboardRequested)
        {
            juce::Component::SafePointer<NumericValueBox> safeBox(this);
            juce::Component::SafePointer<ValueEditor> safeEditor(editor.get());
            editor->onInlineClipboardRequested = [safeBox, safeEditor]
            {
                return safeBox != nullptr && safeEditor != nullptr
                    && safeBox->onReadoutClipboardRequested
                    && safeBox->onReadoutClipboardRequested(*safeEditor);
            };
            editor->closeOnOutsideClick = closeOnOutsideClick;
            editor->onAllowReadoutClipboardMouse = [safeBox](const juce::Component* clickedComponent)
            {
                return safeBox != nullptr && safeBox->onAllowReadoutClipboardMouse
                    && safeBox->onAllowReadoutClipboardMouse(clickedComponent);
            };
        }
        editor->setIndicatorAnchor(this);
        editor->setSquareControl(isSquare());
        if (isSquare()) editor->onResetRequested = onResetRequested;
        if(numeric) editor->setNumericControl(&target);
        // Keep the live editor and its caret in the same coordinates as hit testing.
        if(isSquare())
        {
            editor->getProperties().set("squareValueEditor",true);
            editor->setIndents(0,0);
            editor->setReturnKeyStartsNewLine(false);
        }
        editor->setFont(ana::ui::makeFont());
        editor->setJustification(juce::Justification::centred);
        editor->setColour(juce::TextEditor::textColourId,isSquare()?ana::ui::background:ana::ui::white);
        if(isSquare())
        {
            editor->setColour(juce::TextEditor::highlightedTextColourId,ana::ui::white);
            editor->setColour(juce::CaretComponent::caretColourId,ana::ui::background);
        }
        editor->setColour(juce::TextEditor::backgroundColourId,juce::Colours::transparentBlack);
        editor->setColour(juce::TextEditor::outlineColourId,juce::Colours::transparentBlack);
        editor->setColour(juce::TextEditor::focusedOutlineColourId,juce::Colours::transparentBlack);
        editor->setText(target.getTextFromValue(target.getValue()),false);
        editor->onReturnKey=[this] { hideEditor(false); };
        editor->onEscapeKey=[this] { hideEditor(true); };
        editor->onBackgroundClick=[this] { hideEditor(editor->getText().trim().isEmpty()); };
        addAndMakeVisible(*editor); resized();
        if(onEditorVisibilityChanged) onEditorVisibilityChanged(true);
        editor->enterModalState(true,nullptr,false); editor->selectAll();
        sliderValueChanged(&target);
    }
    void hideEditor(bool discard)
    {
        if(!editor) return;
        if (onReadoutEditorClosed) onReadoutEditorClosed();
        auto closing=std::move(editor);
        const auto text=closing->getText();
        closing->exitModalState(0); closing->setVisible(false);
        hover.inherit(interactive && ana::ui::isMouseHovering(*this));
        if(!discard && text != target.getTextFromValue(target.getValue()))
        {
            juce::Slider::ScopedDragNotification gesture(target);
            target.setValue(juce::jlimit(target.getMinimum(),target.getMaximum(),target.getValueFromText(text)),
                            juce::sendNotificationSync);
        }
        if(onEditorVisibilityChanged) onEditorVisibilityChanged(false);
        sliderValueChanged(&target);
    }
    static void paintRangeIndicators(juce::Graphics& g,juce::Component& root)
    {
        const juce::Graphics::ScopedSaveState saved(g);
        const auto exclude=[&](const auto& self,juce::Component& c)->void
        {
            if(bool(c.getProperties()["rangeIndicatorOccluder"]))
            {
                auto bounds=root.getLocalArea(&c,c.getLocalBounds());
                for(auto* parent=c.getParentComponent();parent && parent!=&root;parent=parent->getParentComponent())
                    bounds=bounds.getIntersection(root.getLocalArea(parent,parent->getLocalBounds()));
                g.excludeClipRegion(bounds); return;
            }
            for(auto* child:c.getChildren()) if(child->isVisible()) self(self,*child);
        };
        exclude(exclude,root);
        const auto visit=[&](const auto& self,juce::Component& c)->void
        {
            const juce::Graphics::ScopedSaveState clip(g);
            if(dynamic_cast<juce::Viewport*>(&c))
            {
                const auto bounds=root.getLocalArea(&c,c.getLocalBounds());
                g.reduceClipRegion(bounds.withTop(bounds.getY()-4));
            }
            if(auto* field=dynamic_cast<NumericValueBox*>(&c))
            {
                if(!field->isSquare() && field->numeric && field->markerVisible())
                    ValueRange::paint(g,root.getLocalArea(field,field->getLocalBounds()),field->target,
                        field->interactive?ana::ui::white:ana::ui::light);
                return;
            }
            for(auto* child:c.getChildren()) if(child->isVisible()) self(self,*child);
        };
        visit(visit,root);
    }
    std::function<juce::String()> displayTextProvider;
    std::function<void()> onClick;
    std::function<void()> onDiscreteEdited;
    std::function<void(bool)> onEditorVisibilityChanged;
    bool closeOnOutsideClick = false;
    std::function<bool(CopyPasteTextEditor&)> onReadoutClipboardRequested;
    std::function<bool(const juce::Component*)> onAllowReadoutClipboardMouse;
    std::function<void()> onReadoutEditorClosed;
private:
    bool isTwoPositionDiscrete() const
    {
        if (choiceCount == 2) return true;
        // A slider can represent exactly two discrete choices even when no
        // explicit choice count was supplied (e.g. a stepped 0/1 parameter).
        if (choiceCount > 0) return false;
        const auto range = target.getNormalisableRange();
        return range.interval > 0.0 && range.end > range.start
            && range.end - range.start <= range.interval * (1.0 + 1.0e-6);
    }
    void timerCallback() override
    {
        finishWheelChoiceGesture(true);
    }
    void finishWheelChoiceGesture(bool commit)
    {
        stopTimer();
        if (!wheelChoiceActive) return;
        const auto position = wheelChoicePosition;
        wheelChoiceActive = false;
        // Preserve the drag gesture around the final host value notification.
        // A cancelled gesture (binding change, hide, disabled control) is never
        // allowed to commit a pending wheel preview.
        if (commit && choiceCount > 2 && interactive && isEnabled()
            && juce::approximatelyEqual(wheelChoiceLastValue, target.getValue()))
        {
            const auto selected = juce::roundToInt(
                juce::jlimit(0.0, 1.0, position) * double(choiceCount - 1));
            const auto nextValue = target.proportionOfLengthToValue(double(selected) / double(choiceCount - 1));
            if (!juce::approximatelyEqual(nextValue, target.getValue()))
            {
                target.setValue(nextValue, juce::sendNotificationSync);
                if (onDiscreteEdited) onDiscreteEdited();
            }
        }
        wheelChoiceGesture.reset();
        wheelChoiceLastValue = target.getValue();
        repaint(); // The free indicator snaps to the committed discrete position.
    }
    void resetWheelChoiceGesture()
    {
        finishWheelChoiceGesture(false);
    }
    SlotIndicator slotIndicator;
    bool bottomSlotVisible=true;
    bool squareFooterVisible=false;
    double squareDragScale=1.0;
    juce::Rectangle<int> squareCaptionBounds() const
    {
        return ana::ui::square::textBounds(getLocalBounds(), numeric || choiceCount > 1,
                                            bottomSlotVisible || squareFooterVisible);
    }
    bool canResetUsingHandle() const
    {
        return isSquare() && (numeric || choiceCount > 1) && interactive && isEnabled()
            && (!scrollTilePresentation || scrollOverflowAvailable)
            && isShowing() && onResetRequested != nullptr
            && ana::ui::square::supportsHandleReset(target, choiceCount);
    }
    juce::Rectangle<int> getResetHandleBounds() const
    {
        return canResetUsingHandle()
            ? ana::ui::square::marker(getLocalBounds(),
                wheelChoiceActive ? juce::jlimit(0.0, 1.0, wheelChoicePosition)
                                  : ValueRange::rangePosition(target))
            : juce::Rectangle<int>();
    }
    void paintSquare(juce::Graphics& g)
    {
        const auto enabled=interactive && isEnabled();
        auto position=squareDrag.active() && squareDrag.wasDragged()
            ? juce::jmin(1.0,squareDrag.visualPosition())
            : wheelChoiceActive ? juce::jlimit(0.0, 1.0, wheelChoicePosition)
                                : ValueRange::rangePosition(target);
        if (pressed && binaryToggle && choiceCount == 2 && !squareDrag.wasDragged())
            position = position < 0.5 ? 1.0 : 0.0;
        // A two-item choice is committed on mouse-up, unlike a boolean toggle:
        // neither the marker position nor its active colour previews a new value.
        const auto interacting=(pressed && (!isTwoPositionDiscrete() || binaryToggle))
            || (squareDrag.active() && squareDrag.wasDragged())
            || wheelChoiceActive
            || (editor!=nullptr && editor->isIndicatorDragging());
        if (numeric || choiceCount > 1)
        {
            // No horizontal overflow: caption stays active, but the handle
            // retains AVA's disabled colour rather than appearing interactive.
            const auto markerEnabled = enabled && (!scrollTilePresentation || scrollOverflowAvailable);
            // Only a live R reset handle receives hover feedback. The rest
            // of the top rail remains passive, including binary controls.
            const auto resetAvailable = markerEnabled && canResetUsingHandle();
            const auto pointerOnReset = resetAvailable
                && ana::ui::isMouseHovering(*this, getResetHandleBounds());
            const auto mouseButtonDown = juce::ModifierKeys::getCurrentModifiersRealtime()
                .isAnyMouseButtonDown();
            const auto resetPressed = pointerOnReset && resetHandlePressed && mouseButtonDown;
            const auto resetHovered = pointerOnReset && (!mouseButtonDown || resetHandlePressed);
            ana::ui::square::paintRail(g, getLocalBounds(), position, markerEnabled,
                                       interacting, isMarked && isMarked());
            // The R button belongs to the moving marker, not to the caption.
            // While editing, ValueEditor paints the same glyph above its overlay.
            if (editor == nullptr && resetAvailable)
                ana::ui::square::paintResetHandle(g,
                    ana::ui::square::marker(getLocalBounds(), position),
                    resetHovered, resetPressed);
        }
        const auto textArea = squareCaptionBounds();
        const auto hovered = squareHover->ready(textArea,
            enabled && (!scrollTilePresentation || scrollOverflowAvailable));
        const auto valueVisible = hovered || interacting;
        const bool arranging = bool(getProperties()["arrangementDragging"])
            || (getParentComponent() != nullptr && bool(getParentComponent()->getProperties()["arrangementDragging"]));
        // Keep non-vertical viewport captions readable even without overflow,
        // but do not allow hover feedback on a disabled scroll tile.
        const auto captionEnabled = enabled || (scrollTilePresentation && keepScrollCaptionActive && isEnabled());
        ana::ui::square::paintTextButton(g, textArea, hovered,
            arranging || (enabled && (pressed || editor != nullptr)), captionEnabled);
        if (editor) return;
        juce::String text;
        if (scrollTilePresentation)
            text = idleText();
        else
        {
            const auto previewing = commitDiscreteOnRelease && choiceCount > 1
                && ((squareDrag.active() && squareDrag.wasDragged()) || wheelChoiceActive);
            const auto previewPosition = wheelChoiceActive ? wheelChoicePosition : squareDrag.visualPosition();
            const auto previewChoice = choiceCount > 1
                ? juce::roundToInt(juce::jlimit(0.0, 1.0, previewPosition) * double(choiceCount - 1)) : 0;
            const auto value = previewing
                ? target.getTextFromValue(target.proportionOfLengthToValue(double(previewChoice) / double(choiceCount - 1)))
                : displayTextProvider ? displayTextProvider() : target.getTextFromValue(target.getValue());
            const auto binary = choiceCount == 2 && (value.equalsIgnoreCase("ON") || value.equalsIgnoreCase("OFF"));
            const auto invertShow = choiceCount != 2 && (numeric || choiceCount > 2)
                && ana::ui::square::isShowInverted(*this);
            text = !binary && (valueVisible != invertShow) ? value : idleText();
        }
        if(ana::ui::square::drawCaption(g,text,textArea,captionClock.elapsed(text))) ana::ui::scheduleMarqueeRepaint(*this,marqueePending);
    }
    bool markerVisible() const
    {
        if(!isShowing()) return false;
        for(auto* parent=getParentComponent();parent;parent=parent->getParentComponent())
            if(auto* viewport=dynamic_cast<juce::Viewport*>(parent))
            {
                const auto y=viewport->getLocalArea(this,getLocalBounds()).getY();
                if(y<0 || y>=viewport->getHeight()) return false;
            }
        return true;
    }
    bool canAdjust() const
    {
        return interactive && numeric && !editor && markerVisible()
            && juce::Component::getCurrentlyModalComponent()==nullptr;
    }
    void sliderValueChanged(juce::Slider*) override
    {
        if (isSquare())
        {
            repaint();
            return;
        }
        auto* root=getTopLevelComponent();
        root->repaint(root->getLocalArea(this,getLocalBounds().expanded(0,4)));
    }
    class ExternalListener final : public juce::MouseListener
    {
    public:
        explicit ExternalListener(NumericValueBox& field):owner(field) {}
        bool accepts(const juce::MouseEvent& e) const
        { return !owner.isSquare() && owner.isShowing() && e.originalComponent && e.originalComponent!=&owner && !owner.isParentOf(e.originalComponent)
            && e.originalComponent->getTopLevelComponent()==owner.getTopLevelComponent(); }
        void mouseDown(const juce::MouseEvent& e) override { if(e.mods.isCtrlDown() && accepts(e)) owner.mouseDown(e); }
        void mouseDrag(const juce::MouseEvent& e) override { if(owner.direct.isActive() && accepts(e)) owner.mouseDrag(e); }
        void mouseUp(const juce::MouseEvent& e) override { if(owner.direct.isActive() && accepts(e)) owner.mouseUp(e); }
        void mouseWheelMove(const juce::MouseEvent& e,const juce::MouseWheelDetails& w) override
        { if(accepts(e)) owner.mouseWheelMove(e,w); }
    private: NumericValueBox& owner;
    } external { *this };
    std::function<juce::String()> idleText;
    ana::ui::square::Drag squareDrag;
    int choiceCount=0;
    double dragUnitStep=0.0;
    bool marking=false, railPressed=false, resetHandlePressed=false;
    std::optional<ana::ui::square::Hover> squareHover;
    ana::ui::square::CaptionClock captionClock;
    NumericTextRaster textRaster;
    juce::Slider& target;
    ValueRange direct;
    std::unique_ptr<ValueEditor> editor;
    HoverAnimation hover { *this };
    std::unique_ptr<juce::Slider::ScopedDragNotification> wheelChoiceGesture;
    double wheelChoicePosition = 0.0, wheelChoiceLastValue = 0.0;
    bool wheelChoiceActive = false;
    bool numeric=true,interactive=true,pressed=false,marqueePending=false;
    bool scrollTilePresentation=false,keepScrollCaptionActive=false,scrollOverflowAvailable=true;
    bool commitDiscreteOnRelease=false;
    bool binaryToggle=false;
};
