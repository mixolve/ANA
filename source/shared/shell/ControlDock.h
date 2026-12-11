#pragma once
#include "SettingsPanel.h"
#include "ControlHelp.h"
#include "Processor.h"
#include <map>

class AnaDockToggle final : public juce::Button
{
public:
    explicit AnaDockToggle(const juce::String& name = "dock-toggle") : juce::Button(name)
    { setClickingTogglesState(true); setWantsKeyboardFocus(false); setMouseClickGrabsKeyboardFocus(false); }
    void paintButton(juce::Graphics& g,bool,bool held) override
    {
        const auto enabled = isEnabled();
        const auto inverted = hover.ready(enabled && !held);
        g.fillAll(!enabled ? ana::ui::square::disabled : inverted ? ana::ui::square::panelBackground
            : held || getToggleState() ? ana::ui::white : ana::ui::light);
        ana::ui::square::drawEmbeddedButtonText(g, getButtonText(), getLocalBounds(),
            !enabled ? ana::ui::light : inverted ? ana::ui::white : ana::ui::background, true);
    }
private:
    ana::ui::square::Hover hover { *this };
};
class ControlDock final : public juce::Component, private juce::Timer
{
public:
    ControlDock(PluginProcessor& p, SettingsPanel& s) : processor(p), settings(s)
    {
        getProperties().set("emptyEditorBackground",true);
        viewport.onViewChanged = [this] { syncScroll(); };
        addAndMakeVisible(viewport); viewport.setViewedComponent(&content,false);
        viewport.setScrollBarsShown(false,false); viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        viewport.setWantsKeyboardFocus(false);
        configureScrollTile(scrollSlider, scrollTile, "DOCK");
        configureScrollTile(settingsScrollSlider, settingsScrollTile, "VERTICAL\nSCROLL");
        settingsScrollSlider.onValueChange = [this]
        {
            settings.setScrollPosition(juce::roundToInt(settingsScrollSlider.getValue() * settings.getScrollMaximum()));
        };
        settings.onScrollChanged = [this] { syncSettingsScroll(); };
        scrollSlider.onValueChange = [this]
        {
            const auto position = juce::roundToInt(scrollSlider.getValue() * maxScroll());
            viewport.setViewPosition(vertical() ? 0 : position, vertical() ? position : 0);
        };
        scrollTile.setName("dock scroll");
        scrollTile.setSquareFooterVisible(true);
        settingsScrollTile.setName("vertical scroll");
        settingsScrollTile.setSquareFooterVisible(true);
        invertShow.setButtonText("IS");
        invertShow.onClick = [this]
        {
            setInvertShow(invertShow.getToggleState());
        };
        addChildComponent(invertShow);
        helpToggle.setButtonText("?");
        helpToggle.onClick = [this] { setControlHelpEnabled(helpToggle.getToggleState()); };
        addChildComponent(helpToggle);
        // AVA-style temporary CP/PST actions replace INVERT SHOW while
        // SEARCH's right-click clipboard menu is active.
        clipboardCopy.setButtonText("CP");
        clipboardPaste.setButtonText("PST");
        clipboardCopy.setClickingTogglesState(false);
        clipboardPaste.setClickingTogglesState(false);
        clipboardCopy.onClick = [this]
        {
            juce::MessageManager::callAsync([safe = juce::Component::SafePointer<SettingsPanel>(&settings)]
            { if (safe != nullptr) safe->performSearchClipboardAction(false); });
        };
        clipboardPaste.onClick = [this]
        {
            juce::MessageManager::callAsync([safe = juce::Component::SafePointer<SettingsPanel>(&settings)]
            { if (safe != nullptr) safe->performSearchClipboardAction(true); });
        };
        addChildComponent(clipboardCopy);
        addChildComponent(clipboardPaste);
        settings.setSearchClipboardActionTargets(&clipboardCopy, &clipboardPaste);
        settings.onSearchClipboardActionsChanged = [this](bool open, bool canCopy, bool canPaste)
        {
            clipboardActionsOpen = open;
            clipboardCopy.setEnabled(canCopy);
            clipboardPaste.setEnabled(canPaste);
            resized();
        };
        addAndMakeVisible(scrollTile);
        addChildComponent(settingsScrollTile);
        addAndMakeVisible(clip);
        sort.setButtonText("S");
        orientation.setButtonText("V");
        collapse.setButtonText("C");
        for(auto* b:{&sort,&collapse,&orientation}) addAndMakeVisible(*b);
        sort.onClick=[this]
        {
            finishSort();
            overlay.setVisible(sort.getToggleState());
            if (overlay.isVisible()) overlay.toFront(false);
        };
        collapse.onClick=[this] { state().setProperty("ana.dock.only",collapse.getToggleState(),nullptr); if(onModeChanged) onModeChanged(); };
        orientation.onClick=[this] { state().setProperty("ana.dock.vertical",orientation.getToggleState(),nullptr); if(onModeChanged) onModeChanged(); };
        addChildComponent(overlay); overlay.owner=this;
        startTimerHz(30); refresh();
    }
    ~ControlDock() override
    {
        stopTimer();
        settings.onScrollChanged = nullptr;
        settings.onSearchClipboardActionsChanged = nullptr;
        settings.setSearchClipboardActionTargets(nullptr, nullptr);
        viewport.onViewChanged = nullptr;
        viewport.setViewedComponent(nullptr,false);
    }
    void refreshPinnedControlVisuals()
    {
        // Refresh in place. Rebuilding dock items from a click inside AOF
        // could destroy the button while its mouseUp handler is still active.
        for (auto& item : items)
            if (auto* source = dynamic_cast<ParameterControl*>(item.source.getComponent()))
                if (auto* copy = dynamic_cast<ParameterControl*>(item.copy.get()))
                    source->syncDockCopy(*copy);
    }
    std::function<void()> onModeChanged;
    std::function<void(bool)> onInvertShowChanged;
    std::function<void(bool)> onControlHelpChanged;

    bool isControlHelpEnabled() const
    {
        return bool(processor.getParameters().state.getProperty(ana::ui::controlHelpEnabledProperty, false));
    }

    void setControlHelpEnabled(bool enabled)
    {
        state().setProperty(ana::ui::controlHelpEnabledProperty, enabled, nullptr);
        syncControlHelp();
        if (onControlHelpChanged) onControlHelpChanged(enabled);
    }

    void refreshControlHelp() { syncControlHelp(); }

    bool isInvertShowEnabled() const
    {
        return bool(processor.getParameters().state.getProperty(ana::ui::square::invertShowProperty, false));
    }

    void setInvertShow(bool enabled)
    {
        state().setProperty(ana::ui::square::invertShowProperty, enabled, nullptr);
        syncInvertShow();
    }

    void refreshInvertShow() { syncInvertShow(); }
    bool dockOnly() const { return bool(processor.getParameters().state.getProperty("ana.dock.only",false)); }
    bool vertical() const { return dockOnly() && bool(processor.getParameters().state.getProperty("ana.dock.vertical",false)); }
    static constexpr int expandedHeight = ana::ui::square::size + ana::ui::square::spacing;

    juce::Point<int> collapsedSize() const
    {
        const int length = gridLength(processor.getCollapsedDockCount() + 1) + 2 * gap;
        return vertical() ? juce::Point<int>(side + 2 * gap, length + gap)
                          : juce::Point<int>(length, side + 3 * gap);
    }
    void paint(juce::Graphics& g) override { g.fillAll(ana::ui::windowBackground); }
    void resized() override
    {
        const auto isVertical = vertical();
        const auto layoutHeight = isVertical ? side + 3 * gap : getHeight();
        const auto rotate = [isVertical, layoutHeight] (juce::Rectangle<int> r)
        {
            return isVertical ? juce::Rectangle<int>(layoutHeight - r.getBottom(),
                r.getX(), r.getHeight(), r.getWidth()) : r;
        };
        const auto configured = processor.getCollapsedDockCount();
        const auto tiles = dockOnly() ? configured + 1 : ana::ui::square::settingsColumns(state());
        const juce::Rectangle<int> inner(isVertical ? 2 * gap : gap, layoutHeight - side - gap,
                                         gridLength(tiles), side);
        const auto scrollBounds = rotate(inner.withWidth(side));
        const auto showSettingsScroll = !dockOnly();
        const auto pinnedBounds = inner.withTrimmedLeft(step);
        const auto viewBounds = rotate(showSettingsScroll ? pinnedBounds.withTrimmedRight(step) : pinnedBounds);
        settingsScrollTile.setVisible(showSettingsScroll);
        invertShow.setVisible(showSettingsScroll && !clipboardActionsOpen);
        helpToggle.setVisible(showSettingsScroll && !clipboardActionsOpen);
        clipboardCopy.setVisible(showSettingsScroll && clipboardActionsOpen);
        clipboardPaste.setVisible(showSettingsScroll && clipboardActionsOpen);
        if (showSettingsScroll)
        {
            const auto settingsScrollBounds = inner.withLeft(inner.getRight() - side);
            settingsScrollTile.setBounds(settingsScrollBounds);
            const auto actionFooter = ana::ui::square::footerBounds(settingsScrollBounds);
            const auto spacing = ana::ui::square::innerGap;
            const auto half = (actionFooter.getWidth() - spacing) / 2;
            invertShow.setBounds(actionFooter.withWidth(half));
            helpToggle.setBounds(actionFooter.withLeft(actionFooter.getX() + half + spacing));
            clipboardCopy.setBounds(actionFooter.withWidth(half));
            clipboardPaste.setBounds(actionFooter.withLeft(actionFooter.getX() + half + spacing));
            if (clipboardActionsOpen)
            {
                clipboardCopy.toFront(false);
                clipboardPaste.toFront(false);
            }
            else
            {
                invertShow.toFront(false);
                helpToggle.toFront(false);
            }
        }
        scrollTile.setBounds(scrollBounds);
        viewport.setBounds(viewBounds);
        overlay.setBounds(viewBounds);
        const auto collapsed = dockOnly();
        orientation.setEnabled(collapsed);
        if (collapsed && sort.getToggleState())
        {
            finishSort();
            overlay.cancelDrag();
            overlay.setVisible(false);
            sort.setToggleState(false, juce::dontSendNotification);
        }
        sort.setEnabled(!collapsed);
        auto footer = ana::ui::square::footerBounds(scrollBounds);
        constexpr int spacing = ana::ui::square::innerGap;
        const auto usableWidth = footer.getWidth() - 3 * spacing;
        int index = 0;
        for (auto* action : std::array<juce::Component*, 4>{ &clip, &sort, &orientation, &collapse })
        {
            const auto left = usableWidth * index / 4;
            const auto right = usableWidth * (index + 1) / 4;
            action->setBounds(footer.getX() + left + index * spacing, footer.getY(), right - left, footer.getHeight());
            ++index;
        }

        const auto visibleLength = isVertical ? viewBounds.getHeight() : viewBounds.getWidth();
        const auto fitting = (visibleLength + gap) / step;
        const auto occupied = static_cast<int>(items.size());
        const auto slots = std::max(occupied, fitting);
        content.layoutSlots(occupied, slots, isVertical);
        const auto length = juce::jmax(visibleLength, gridLength(slots));
        content.setSize(isVertical ? side : length, isVertical ? length : side);
        layoutItems();
        const auto position = isVertical ? viewport.getViewPositionY() : viewport.getViewPositionX();
        const auto clamped = juce::jlimit(0, maxScroll(), position);
        viewport.setViewPosition(isVertical ? 0 : clamped, isVertical ? clamped : 0);
        syncScroll();
        syncSettingsScroll();
    }
    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
    {
        const auto point = event.getEventRelativeTo(this).getPosition();
        const auto overSettingsScroll = settingsScrollTile.isVisible() && settingsScrollTile.getBounds().contains(point);
        auto& tile = overSettingsScroll ? settingsScrollTile : scrollTile;
        auto& slider = overSettingsScroll ? settingsScrollSlider : scrollSlider;
        if (!tile.getBounds().contains(point) || !tile.isInteractionEnabled()
            || !tile.isScrollOverflowAvailable() || tile.isBeingEdited())
            return;
        const auto delta = !overSettingsScroll && std::abs(wheel.deltaX) > std::abs(wheel.deltaY)
            ? wheel.deltaX : wheel.deltaY;
        const auto railTravel = ana::ui::square::rail(tile.getLocalBounds()).getWidth() - ana::ui::square::indicatorSize;
        const auto fine = event.mods.isShiftDown() ? 0.1 : 1.0;
        slider.setValue(slider.getValue() - delta * fine * side / (16.0 * railTravel), juce::sendNotificationSync);
    }
private:
    static constexpr int gap = ana::ui::square::spacing;
    static constexpr int side = ana::ui::square::size;
    static constexpr int step = side + gap;
    static int gridLength(int count) { return juce::jmax(0, count * step - gap); }
    static juce::Rectangle<int> slotBounds(int index, bool vertical)
    { return { vertical ? 0 : index * step, vertical ? index * step : 0, side, side }; }

    struct Item { juce::String key; juce::Component::SafePointer<juce::Component> source; std::unique_ptr<juce::Component> copy; };
    PluginProcessor& processor; SettingsPanel& settings;
    class DockViewport : public juce::Viewport
    {
    public:
        std::function<void()> onViewChanged;
        void visibleAreaChanged(const juce::Rectangle<int>&) override { if (onViewChanged) onViewChanged(); }
        void mouseWheelMove(const juce::MouseEvent&,const juce::MouseWheelDetails&) override {}
    };
    class DockSlots final : public juce::Component
    {
    public:
        void layoutSlots(int used, int total, bool vertical)
        {
            if (occupied == used && count == total && isVertical == vertical) return;
            occupied = used; count = total; isVertical = vertical;
            repaint();
        }
        void paint(juce::Graphics& g) override
        {
            g.setColour(ana::ui::light);
            for (int index = occupied; index < count; ++index)
                g.drawRect(slotBounds(index, isVertical), 1);
        }
    private:
        int occupied = 0, count = 0;
        bool isVertical = false;
    } content;
    DockViewport viewport;
    juce::Slider scrollSlider, settingsScrollSlider;
    NumericValueBox scrollTile { scrollSlider };
    NumericValueBox settingsScrollTile { settingsScrollSlider };
    class ClipIndicator final : public juce::Component
    {
    public:
        ClipIndicator() { setName("dock-clip"); setInterceptsMouseClicks(false, false); }
        void setActive(bool value) { if (active != value) { active = value; repaint(); } }
        void paint(juce::Graphics& g) override { g.fillAll(active ? ana::ui::white : ana::ui::light); }
    private:
        bool active = false;
    } clip;
    AnaDockToggle sort { "dock-sort" }, collapse { "dock-collapse" }, orientation { "dock-vertical" };
    AnaDockToggle invertShow { "vertical-scroll-invert-show" };
    AnaDockToggle helpToggle { "vertical-scroll-help-toggle" };
    AnaDockToggle clipboardCopy { "search-clipboard-CP" }, clipboardPaste { "search-clipboard-PST" };
    bool clipboardActionsOpen = false;
    std::vector<Item> items; juce::String signature; int dragging=-1;
    int lastCount=-1;
    struct Overlay : juce::Component
    {
        ControlDock* owner=nullptr;
        juce::String removalKey;
        void mouseDown(const juce::MouseEvent& e) override
        {
            if(e.mods.isCtrlDown() && !e.mods.isShiftDown() && !e.mods.isAltDown() && !e.mods.isCommandDown())
            { removalKey=owner->keyAt(e.position); return; }
            removalKey.clear();
            if(e.mods.isLeftButtonDown() && owner->keyAt(e.position).isNotEmpty())
            { owner->drag(e,0); beginDragAutoRepeat(40); }
        }
        void mouseDrag(const juce::MouseEvent& e) override
        {
            if(removalKey.isEmpty() && owner->dragging >= 0 && e.getDistanceFromDragStart()>=4)
            {
                setMouseCursor(juce::MouseCursor::DraggingHandCursor);
                owner->drag(e,1);
            }
        }
        void mouseUp(const juce::MouseEvent& e) override
        {
            beginDragAutoRepeat(0);
            setMouseCursor(juce::MouseCursor::NormalCursor);
            if(removalKey.isNotEmpty())
            {
                const auto key=std::exchange(removalKey,juce::String{});
                if(!e.mouseWasDraggedSinceMouseDown() && owner->keyAt(e.position)==key) owner->unpin(key);
                return;
            }
            owner->drag(e,2);
        }
        void cancelDrag()
        {
            beginDragAutoRepeat(0);
            removalKey.clear();
            setMouseCursor(juce::MouseCursor::NormalCursor);
        }
        ~Overlay() override { beginDragAutoRepeat(0); }
    } overlay;
    juce::ValueTree& state() { return processor.getParameters().state; }
    void unpin(const juce::String& key)
    {
        state().removeProperty(juce::Identifier(key),nullptr);
        auto order=juce::StringArray::fromTokens(state().getProperty("ana.dock.order").toString(),"|","");
        order.removeString(key);
        state().setProperty("ana.dock.order",order.joinIntoString("|"),nullptr);
        for(auto& item:items) if(item.key==key && item.source) item.source->repaint();
        // The timer rebuilds copies after mouseUp returns, not inside its callback.
    }
    juce::String keyAt(juce::Point<float> point) const
    {
        if(!overlay.getLocalBounds().toFloat().contains(point)) return {};
        const int axis=int(vertical()?point.y:point.x)
            +(vertical()?viewport.getViewPositionY():viewport.getViewPositionX());
        const auto index=static_cast<size_t>(axis/step);
        return axis>=0 && axis%step<side && index<items.size()?items[index].key:juce::String{};
    }
    int maxScroll() const
    {
        const auto viewportLength = vertical() ? viewport.getHeight() : viewport.getWidth();
        const auto contentLength = vertical() ? content.getHeight() : content.getWidth();
        return viewportLength > 0 ? juce::jmax(0, contentLength - viewportLength) : 0;
    }
    static void configureScrollTile(juce::Slider& slider, NumericValueBox& tile, const juce::String& label)
    {
        slider.setRange(0.0, 1.0);
        slider.textFromValueFunction = [](double value)
        { return juce::String(juce::roundToInt(value * 99.0)).paddedLeft('0', 2); };
        slider.valueFromTextFunction = [](const juce::String& value)
        { return juce::jlimit(0.0, 1.0, value.getDoubleValue() / 99.0); };
        tile.setSquareStyle([label] { return label; });
        tile.setScrollTilePresentation(!label.startsWithIgnoreCase("VERTICAL"));
        tile.setSlotIndicatorVisible(false);
        tile.setSquareDragScale(-0.5);
        tile.onResetRequested = [&slider] { slider.setValue(0.0, juce::sendNotificationSync); };
    }
    void syncSettingsScroll()
    {
        syncScrollTile(settingsScrollTile, settingsScrollSlider, settings.getScrollPosition(),
                       settingsScrollTile.isVisible() ? settings.getScrollMaximum() : 0);
    }
    void syncScroll()
    {
        const auto maximum = maxScroll();
        const auto offset = vertical() ? viewport.getViewPositionY() : viewport.getViewPositionX();
        syncScrollTile(scrollTile, scrollSlider, offset, maximum);
    }
    static void syncScrollTile(NumericValueBox& tile, juce::Slider& slider, int offset, int maximum)
    {
        const auto value = maximum > 0 ? juce::jlimit(0.0, 1.0, double(offset) / maximum) : 0.0;
        slider.setValue(value, juce::dontSendNotification);
        tile.setScrollOverflowAvailable(maximum > 0);
        // Horizontal DOCK keeps the caption active with no overflow; vertical
        // scrolls retain their previous fully disabled appearance.
        tile.setInteractionEnabled(tile.keepsScrollCaptionActive() || maximum > 0);
        tile.repaint();
    }
    void layoutItems()
    {
        for (size_t index = 0; index < items.size(); ++index)
            items[index].copy->setBounds(slotBounds(static_cast<int>(index), vertical()));
    }
    void finishSort()
    {
        if (dragging < 0) return;
        juce::StringArray order;
        for (auto& item : items)
        {
            order.add(item.key);
            item.copy->getProperties().remove("arrangementDragging");
            item.copy->repaint();
        }
        state().setProperty("ana.dock.order", order.joinIntoString("|"), nullptr);
        signature = order.joinIntoString("|");
        dragging = -1;
    }
    void drag(const juce::MouseEvent& e,int phase)
    {
        auto axis=vertical()?e.position.y:e.position.x;
        int position=vertical()?viewport.getViewPositionY():viewport.getViewPositionX();
        if(phase==0) dragging=items.empty()?-1:int(axis+float(position))/step;
        if(dragging<0) return;
        if(phase==1)
        {
            const auto extent=vertical()?overlay.getHeight():overlay.getWidth();
            if (axis < gap || axis >= static_cast<float>(extent - gap))
            {
                position = juce::jlimit(0, maxScroll(), position + (axis < gap ? -gap : gap));
                viewport.setViewPosition(vertical() ? 0 : position, vertical() ? position : 0);
            }
            const int index = juce::jlimit(0, int(items.size()) - 1, int(axis + float(position)) / step);
            if(index>dragging) std::rotate(items.begin()+dragging,items.begin()+dragging+1,items.begin()+index+1);
            else if(index<dragging) std::rotate(items.begin()+index,items.begin()+dragging,items.begin()+dragging+1);
            dragging=index;
            layoutItems();
        }
        if (phase == 2)
        {
            finishSort();
            return;
        }
        for (int index = 0; index < int(items.size()); ++index)
        {
            items[size_t(index)].copy->getProperties().set("arrangementDragging", index == dragging);
            items[size_t(index)].copy->repaint();
        }
    }
    void timerCallback() override
    {
        const auto now = juce::Time::getMillisecondCounter();
        const auto count = processor.getDockClipCount();
        if (count != lastClipCount)
        {
            lastClipCount = count;
            lastClipTime = now;
        }
        clip.setActive(lastClipTime != 0 && now - lastClipTime < 50);
        if (!isShowing() || dragging >= 0 || ana::ui::hiddenValueDrags > 0) return;
        refresh();
    }
    uint32_t lastClipCount = 0, lastClipTime = 0;
    void syncInvertShow()
    {
        const auto& key = ana::ui::square::invertShowProperty;
        const auto inverted = bool(state().getProperty(key, false));
        invertShow.setToggleState(inverted, juce::dontSendNotification);
        if (!getProperties().contains(key) || bool(getProperties()[key]) != inverted
            || !settings.getProperties().contains(key))
        {
            getProperties().set(key, inverted);
            settings.getProperties().set(key, inverted);
            const auto refreshCaptions = [](auto&& self, juce::Component& component) -> void
            {
                if (dynamic_cast<NumericValueBox*>(&component) != nullptr
                    || dynamic_cast<ControlButton*>(&component) != nullptr)
                    component.repaint();
                for (auto* child : component.getChildren())
                    if (child->isVisible()) self(self, *child);
            };
            refreshCaptions(refreshCaptions, settings);
            refreshCaptions(refreshCaptions, *this);
            if (onInvertShowChanged) onInvertShowChanged(inverted);
        }
    }
    void syncControlHelp()
    {
        helpToggle.setToggleState(isControlHelpEnabled(), juce::dontSendNotification);
    }
    void refresh()
    {
        syncInvertShow();
        syncControlHelp();
        const int count=processor.getCollapsedDockCount();
        if(count!=lastCount)
        {
            lastCount=count;
            if(dockOnly()) { if(onModeChanged) onModeChanged(); else resized(); }
        }
        std::map<juce::String,juce::Component*> selected;
        for(auto* c:settings.dockSources())
        {
            if (!bool(c->getProperties().getWithDefault(juce::Identifier("dockAllowed"), true)))
                continue;
            bool marked=false;
            if(auto* p=dynamic_cast<ParameterControl*>(c)) { for(auto* child:p->getChildren()) if(auto* n=dynamic_cast<NumericValueBox*>(child)) marked=n->isMarked && n->isMarked(); }
            else if(auto* b=dynamic_cast<ControlButton*>(c)) marked=b->isMarked && b->isMarked();
            else if(auto* n=dynamic_cast<NumericValueBox*>(c)) marked=n->isMarked && n->isMarked();
            const auto key=c->getProperties()["dockSelectionKey"].toString();
            if(marked && key.isNotEmpty()) selected[key]=c;
        }
        auto order=juce::StringArray::fromTokens(state().getProperty("ana.dock.order").toString(),"|","");
        for(auto& entry:selected) if(!order.contains(entry.first)) order.add(entry.first);
        for(int i=order.size();--i>=0;) if(selected.find(order[i])==selected.end()) order.remove(i);
        const auto next=order.joinIntoString("|");
        if(signature!=next)
        {
            items.clear(); signature=next; state().setProperty("ana.dock.order",next,nullptr);
            for(auto& key:order)
            {
                auto* source=selected[key]; std::unique_ptr<juce::Component> copy;
                if(auto* p=dynamic_cast<ParameterControl*>(source))
                {
                    auto c=p->createDockCopy();
                    c->setMarking({}, [this,key] { unpin(key); });
                    c->setSlotIndicatorVisible(false);
                    copy=std::move(c);
                }
                else if(auto* n=dynamic_cast<NumericValueBox*>(source))
                {
                    auto c=n->createDockCopy();
                    c->onMark=[this,key] { unpin(key); };
                    c->isMarked=nullptr;
                    c->setSlotIndicatorVisible(false);
                    copy=std::move(c);
                }
                else if(auto* b=dynamic_cast<ControlButton*>(source))
                {
                    auto c=std::make_unique<ControlButton>(b->getButtonText()); c->setSquareStyle(true); c->valueTextProvider=b->valueTextProvider; c->setSlotIndicatorVisible(false);
                    c->setSquareRailVisible(b->hasSquareRail());
                    c->onMark=[this,key] { unpin(key); };
                    if (b->onResetRequested)
                        c->onResetRequested = [safe = juce::Component::SafePointer<ControlButton>(b)]
                        { if (safe && safe->onResetRequested) safe->onResetRequested(); };
                    c->onClick=[safe=juce::Component::SafePointer<ControlButton>(b)] { if(safe && safe->isInteractionEnabled()) { if(safe->getClickingTogglesState()) safe->setToggleState(!safe->getToggleState(),juce::dontSendNotification); if(safe->onClick) safe->onClick(); } }; copy=std::move(c);
                }
                if(copy)
                {
                    content.addAndMakeVisible(*copy);
                    items.push_back({key,source,std::move(copy)});
                }
            }
            resized();
        }
        for(auto& item:items) if(item.source)
        {
            // Keep the copied control enabled; the SL area is not present in the dock.
            item.copy->setEnabled(true);
            const bool sourceEnabled = item.source->isEnabled();
            if(auto* b=dynamic_cast<ControlButton*>(item.copy.get())) if(auto* original=dynamic_cast<ControlButton*>(item.source.getComponent())) { b->setToggleState(original->getToggleState(),juce::dontSendNotification); b->setInteractionEnabled(sourceEnabled && original->isInteractionEnabled()); }
            if(auto* p=dynamic_cast<ParameterControl*>(item.source.getComponent())) if(auto* c=dynamic_cast<ParameterControl*>(item.copy.get())) { p->syncDockCopy(*c); if(!sourceEnabled) c->setInteractionEnabled(false, true); }
            if(auto* n=dynamic_cast<NumericValueBox*>(item.source.getComponent())) if(auto* c=dynamic_cast<NumericValueBox*>(item.copy.get())) c->setInteractionEnabled(sourceEnabled && n->isInteractionEnabled());
        }
        collapse.setToggleState(dockOnly(),juce::dontSendNotification); orientation.setToggleState(vertical(),juce::dontSendNotification);
    }
};
