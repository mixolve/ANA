#pragma once

#include "Controls.h"
#include "Theme.h"
#include "ValueRange.h"
#include "PointerInput.h"
#include "SquareControl.h"
#include "InlineClipboardControls.h"
#include <utility>

class ValueEditor final : public CopyPasteTextEditor, private juce::Slider::Listener
{
public:
    ValueEditor()
    {
        addChildComponent(inlineClipboard);
        onInlineClipboardRequested = [this] { return showInlineClipboardControls(); };
        juce::Desktop::getInstance().addGlobalMouseListener(&external);
    }
    ~ValueEditor() override
    {
        juce::Desktop::getInstance().removeGlobalMouseListener(&external);
        if (target != nullptr) target->removeListener(this);
    }

    void setNumericControl(juce::Slider* control,
                           std::function<juce::String()> formatter = {})
    {
        if (target != nullptr) target->removeListener(this);
        target = control;
        if (target != nullptr) target->addListener(this);
        formatText = std::move(formatter);
    }

    void setSquareControl(bool enabled) { squareControl=enabled; }
    void setInlineClipboardBounds(juce::Rectangle<int> bounds)
    {
        inlineClipboardBounds = bounds;
        if (bounds.isEmpty()) inlineClipboard.close();
        else inlineClipboard.setBounds(bounds);
    }
    void setIndicatorAnchor(juce::Component* anchor) { indicatorAnchor=anchor; }
    bool beginIndicatorDrag(const juce::MouseEvent& event)
    {
        const auto bounds=indicatorAnchor!=nullptr
            ? getLocalArea(indicatorAnchor,indicatorAnchor->getLocalBounds()) : getLocalBounds();
        if(target==nullptr) return false;
        if(squareControl)
        {
            if(!event.mods.isLeftButtonDown()
                || !ana::ui::square::marker(bounds,ValueRange::rangePosition(*target)).contains(event.getPosition())) return false;
            squareIndicator.begin(*target,0);
        }
        else if(!indicator.begin(event,bounds,*target)) return false;
        dragTarget=event.originalComponent;
        return true;
    }
    bool isIndicatorDragging() const { return indicator.isActive() || squareIndicator.active(); }

    std::function<void()> onBackgroundClick;
    std::function<void()> onResetRequested;
    // Enabled only for editable readouts hosted by the main analyzer window.
    bool closeOnOutsideClick = false;
    std::function<bool(const juce::Component*)> onAllowReadoutClipboardMouse;

    void paintOverChildren(juce::Graphics& graphics) override
    {
        CopyPasteTextEditor::paintOverChildren(graphics);
        if (canResetUsingHandle())
        {
            const auto handle = getResetHandleBounds();
            const auto pointerOnReset = ana::ui::isMouseHovering(*this, handle);
            const auto mouseButtonDown = juce::ModifierKeys::getCurrentModifiersRealtime()
                .isAnyMouseButtonDown();
            const auto pressed = pointerOnReset && resetHandlePressed && mouseButtonDown;
            const auto hovered = pointerOnReset && (!mouseButtonDown || resetHandlePressed);
            ana::ui::square::paintResetHandle(graphics, handle, hovered, pressed);
        }
    }
    void mouseEnter(const juce::MouseEvent& event) override
    {
        CopyPasteTextEditor::mouseEnter(event);
        if (canResetUsingHandle()) repaint(getResetHandleBounds());
    }
    void mouseMove(const juce::MouseEvent& event) override
    {
        CopyPasteTextEditor::mouseMove(event);
        if (canResetUsingHandle()) repaint(getResetHandleBounds());
    }
    void mouseExit(const juce::MouseEvent& event) override
    {
        CopyPasteTextEditor::mouseExit(event);
        if (canResetUsingHandle()) repaint(getResetHandleBounds());
    }
    bool canModalEventBeSentToComponent(const juce::Component* component) override
    {
        if (onAllowReadoutClipboardMouse && onAllowReadoutClipboardMouse(component)) return true;
        if (component == &inlineClipboard || inlineClipboard.isParentOf(component)) return true;
        if (ana::ui::isEmptyEditorBackground(component)) return true;
        if (isIndicatorDragging() && component==dragTarget.getComponent()) return true;
        if (target==nullptr || squareControl) return false;
        const auto bounds=indicatorAnchor!=nullptr
            ? getLocalArea(indicatorAnchor,indicatorAnchor->getLocalBounds()) : getLocalBounds();
        return ValueRange::markerBounds(bounds,*target).contains(
            getLocalPoint(nullptr,juce::Desktop::getMousePosition()));
    }
    void inputAttemptWhenModal() override
    {
        auto* clicked = ana::ui::componentAtPointer(*this);
        if (onAllowReadoutClipboardMouse && onAllowReadoutClipboardMouse(clicked)) return;
        if ((closeOnOutsideClick || ana::ui::isEmptyEditorBackground(clicked)) && onBackgroundClick)
        {
            onBackgroundClick();
            return;
        }
        grabKeyboardFocus();
    }
    void mouseDown(const juce::MouseEvent& event) override
    {
        railPressed = resetHandlePressed = false;
        const bool outside = event.originalComponent != this && !isParentOf(event.originalComponent);
        if (inlineClipboard.isVisible() && (!event.mods.isPopupMenu() || outside))
            inlineClipboard.close();
        // AVA treats the top rail as non-draggable even while a text editor is
        // open. A right click there is inert too (not a CP/PST popup gesture).
        if (squareControl && !outside && getSquareRailBounds().contains(event.getPosition()))
        {
            railPressed = true;
            resetHandlePressed = canResetUsingHandle() && event.mods.isLeftButtonDown()
                && !event.mods.isPopupMenu() && !event.mods.isAnyModifierKeyDown()
                && getResetHandleBounds().contains(event.getPosition());
            if (resetHandlePressed) repaint(getResetHandleBounds());
            return;
        }
        // A popup gesture on another control must not open this one's menu.
        // Popup gestures on this editor must not start value drags or resets.
        if (event.mods.isPopupMenu())
        {
            if (!outside) CopyPasteTextEditor::mouseDown(event);
            return;
        }
        if (!squareControl && beginIndicatorDrag(event)) return;
        if (event.originalComponent != this && !isParentOf(event.originalComponent))
        {
            const auto* clicked = event.originalComponent;
            if (onAllowReadoutClipboardMouse && onAllowReadoutClipboardMouse(clicked)) return;
            if (event.mods.isLeftButtonDown() && onBackgroundClick
                && (closeOnOutsideClick || ana::ui::isEmptyEditorBackground(clicked)))
                onBackgroundClick();
            return;
        }
        CopyPasteTextEditor::mouseDown(event);
    }
    bool keyPressed(const juce::KeyPress& key) override
    {
        if (inlineClipboard.isVisible() && key.isKeyCode(juce::KeyPress::escapeKey))
        {
            inlineClipboard.close();
            grabKeyboardFocus();
            return true;
        }
        return CopyPasteTextEditor::keyPressed(key);
    }
    void mouseDrag(const juce::MouseEvent& event) override
    {
        if (railPressed)
        {
            if (event.getDistanceFromDragStart() >= 4 || event.mouseWasDraggedSinceMouseDown())
            {
                if (std::exchange(resetHandlePressed, false)) repaint(getResetHandleBounds());
            }
            return;
        }
        if (!isIndicatorDragging()) { CopyPasteTextEditor::mouseDrag(event); return; }
        juce::Component::SafePointer<ValueEditor> safeThis(this);
        if(squareIndicator.active())
        {
            const auto bounds=indicatorAnchor!=nullptr
                ? getLocalArea(indicatorAnchor,indicatorAnchor->getLocalBounds()) : getLocalBounds();
            const auto rail=ana::ui::square::rail(bounds);
            squareIndicator.drag(event,rail.getWidth()-rail.getHeight());
        }
        else indicator.drag(event);
        if (safeThis != nullptr && event.mouseWasDraggedSinceMouseDown())
        {
            setText(formatText ? formatText() : target->getTextFromValue(target->getValue()), false);
            selectAll();
        }
    }
    void mouseUp(const juce::MouseEvent& event) override
    {
        if (std::exchange(railPressed, false))
        {
            const auto doReset = std::exchange(resetHandlePressed, false)
                && canResetUsingHandle() && getResetHandleBounds().contains(event.getPosition())
                && !event.mouseWasDraggedSinceMouseDown() && !event.mods.isPopupMenu()
                && !event.mods.isAnyModifierKeyDown();
            repaint();
            if (doReset)
            {
                const auto reset = onResetRequested;
                juce::Component::SafePointer<ValueEditor> safe(this);
                reset();
                if (safe != nullptr) refreshNumericTextPreservingSelection();
            }
            return;
        }
        if (isIndicatorDragging()) { squareIndicator.end(true); indicator.end(); dragTarget=nullptr; return; }
        CopyPasteTextEditor::mouseUp(event);
    }

    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
    {
        // Editing text never turns a wheel event into a parameter gesture.
        if(target==nullptr) CopyPasteTextEditor::mouseWheelMove(event,wheel);
    }

private:
    juce::Rectangle<int> getSquareRailBounds() const
    {
        const auto bounds = indicatorAnchor != nullptr
            ? getLocalArea(indicatorAnchor, indicatorAnchor->getLocalBounds()) : getLocalBounds();
        return ana::ui::square::rail(bounds);
    }
    bool canResetUsingHandle() const
    {
        return squareControl && target != nullptr && onResetRequested != nullptr
            && isEnabled() && isShowing()
            && ana::ui::square::supportsHandleReset(*target, 0);
    }
    juce::Rectangle<int> getResetHandleBounds() const
    {
        const auto bounds = indicatorAnchor != nullptr
            ? getLocalArea(indicatorAnchor, indicatorAnchor->getLocalBounds()) : getLocalBounds();
        return canResetUsingHandle()
            ? ana::ui::square::marker(bounds, ValueRange::rangePosition(*target))
            : juce::Rectangle<int>();
    }
    void refreshNumericTextPreservingSelection()
    {
        if (target == nullptr) return;
        const auto text = formatText ? formatText() : target->getTextFromValue(target->getValue());
        if (text == getText()) return;
        const auto selected = getHighlightedRegion();
        const auto caret = getCaretPosition();
        setText(text, false);
        const auto length = text.length();
        const auto start = juce::jmin(length, selected.getStart());
        const auto end = juce::jmin(length, selected.getEnd());
        setCaretPosition(selected.isEmpty() ? juce::jmin(length, caret)
            : caret == selected.getStart() ? end : start);
        if (!selected.isEmpty()) setHighlightedRegion({start, end});
    }

    bool showInlineClipboardControls()
    {
        if (inlineClipboardBounds.isEmpty() || !squareControl) return false;
        if (inlineClipboard.isVisible())
        {
            inlineClipboard.close();
            grabKeyboardFocus();
            return true;
        }
        const auto selection = getHighlightedRegion();
        inlineClipboard.open(!selection.isEmpty(), !isReadOnly(),
            [safe = juce::Component::SafePointer<ValueEditor>(this), selection](bool paste)
            {
                if (safe == nullptr) return;
                safe->inlineClipboard.close();
                // The mouse can move focus to CP/PST. Preserve the selection
                // made when the context menu was originally opened.
                safe->setHighlightedRegion(selection);
                safe->performPopupMenuAction(paste ? juce::StandardApplicationCommandIDs::paste
                                                   : juce::StandardApplicationCommandIDs::copy);
                if (safe->isShowing()) safe->grabKeyboardFocus();
            });
        inlineClipboard.toFront(false);
        return true;
    }

    AnaInlineClipboardControls inlineClipboard;
    juce::Rectangle<int> inlineClipboardBounds;
    class ExternalListener final : public juce::MouseListener
    {
    public:
        explicit ExternalListener(ValueEditor& editor) : owner(editor) {}
        bool accepts(const juce::MouseEvent& e) const
        {
            return owner.isShowing() && e.originalComponent != nullptr && e.originalComponent != &owner
                && !owner.isParentOf(e.originalComponent)
                && e.originalComponent->getTopLevelComponent() == owner.getTopLevelComponent();
        }
        void mouseDown(const juce::MouseEvent& e) override
        { if (accepts(e)) owner.mouseDown(e.getEventRelativeTo(&owner)); }
        void mouseDrag(const juce::MouseEvent& e) override
        { if (accepts(e) && owner.isIndicatorDragging()) owner.mouseDrag(e.getEventRelativeTo(&owner)); }
        void mouseUp(const juce::MouseEvent& e) override
        { if (accepts(e) && owner.isIndicatorDragging()) owner.mouseUp(e.getEventRelativeTo(&owner)); }
    private:
        ValueEditor& owner;
    } external { *this };
    void sliderValueChanged(juce::Slider*) override
    {
        if (auto* parent = getParentComponent()) parent->repaint(getBounds().expanded(0, 4));
        else repaint();
    }

    juce::Component::SafePointer<juce::Slider> target;
    std::function<juce::String()> formatText;
    juce::Component::SafePointer<juce::Component> indicatorAnchor;
    juce::Component::SafePointer<juce::Component> dragTarget;
    ValueRange indicator;
    ana::ui::square::Drag squareIndicator;
    bool squareControl=false, railPressed=false, resetHandlePressed=false;
};
