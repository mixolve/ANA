#include "SettingsPanel.h"
#include "shared/animation/View.h"
#include "shell/Processor.h"

namespace
{
using namespace ana::ui::square;
constexpr int step = size + spacing;
}

SettingsPanel::SettingsRow::SettingsRow(const juce::String& name)
{
    setName(name);
    controls.getProperties().set("emptyEditorBackground", true);
    addAndMakeVisible(viewport);
    viewport.setViewedComponent(&controls, false);
    viewport.setScrollBarsShown(false, false, false, false);
    viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
    viewport.setWantsKeyboardFocus(false);
    viewport.onViewChanged = [this] { syncPosition(); };

    scrollSlider.setRange(0.0, 1.0);
    scrollSlider.textFromValueFunction = [](double value)
    { return juce::String(juce::roundToInt(value * 99.0)).paddedLeft('0', 2); };
    scrollSlider.valueFromTextFunction = [](const juce::String& value)
    { return juce::jlimit(0.0, 1.0, value.getDoubleValue() / 99.0); };
    scrollSlider.onValueChange = [this]
    { viewport.setViewPosition(juce::roundToInt(scrollSlider.getValue() * maxScroll()), 0); };
    scrollControl.setName(name + " scroll");
    scrollControl.setSquareStyle([name] { return name; });
    scrollControl.setScrollTilePresentation();
    scrollControl.setSlotIndicatorVisible(false);
    scrollControl.setSquareDragScale(-0.5);
    scrollControl.onResetRequested = [this] { scrollSlider.setValue(0.0, juce::sendNotificationSync); };
    addAndMakeVisible(scrollControl);
}

SettingsPanel::SettingsRow::~SettingsRow()
{
    viewport.onViewChanged = nullptr;
    viewport.setViewedComponent(nullptr, false);
}

void SettingsPanel::SettingsRow::put(juce::Component& control, juce::Rectangle<int> bounds)
{
    if (control.getParentComponent() != &controls)
        controls.addChildComponent(control);
    control.setBounds(bounds);
}

void SettingsPanel::SettingsRow::layoutRow(juce::Rectangle<int> bounds, int usedWidth)
{
    const auto previous = viewport.getViewPositionX();
    setBounds(bounds);
    scrollControl.setBounds(0, 0, size, size);
    viewport.setBounds(getLocalBounds().withTrimmedLeft(step));
    controls.usedWidth = usedWidth;
    controls.setSize(juce::jmax(usedWidth, viewport.getWidth()), size);
    viewport.setViewPosition(juce::jlimit(0, maxScroll(), previous), 0);
    controls.repaint();
    syncPosition();
}

int SettingsPanel::SettingsRow::maxScroll() const
{
    return juce::jmax(0, controls.getWidth() - viewport.getWidth());
}

void SettingsPanel::SettingsRow::syncPosition()
{
    const auto maximum = maxScroll();
    const auto value = maximum > 0 ? juce::jlimit(0.0, 1.0, double(viewport.getViewPositionX()) / maximum) : 0.0;
    scrollSlider.setValue(value, juce::dontSendNotification);
    // Keep the caption active; disable hover and gestures without overflow.
    // The potentiometer handle itself remains in its inactive colour.
    scrollControl.setScrollOverflowAvailable(maximum > 0);
    scrollControl.repaint();
}

void SettingsPanel::SettingsRow::mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel)
{
    if (!scrollControl.isInteractionEnabled() || !scrollControl.isScrollOverflowAvailable()
        || scrollControl.isBeingEdited()
        || !scrollControl.getBounds().contains(event.getEventRelativeTo(this).getPosition()))
        return;
    const auto delta = std::abs(wheel.deltaX) > std::abs(wheel.deltaY) ? wheel.deltaX : wheel.deltaY;
    const auto travel = rail(scrollControl.getLocalBounds()).getWidth() - indicatorSize;
    const auto fine = event.mods.isShiftDown() ? 0.1 : 1.0;
    scrollSlider.setValue(scrollSlider.getValue() - delta * fine * size / (16.0 * travel), juce::sendNotificationSync);
}

void SettingsPanel::SettingsRow::Content::paint(juce::Graphics& graphics)
{
    graphics.setColour(ana::ui::light);
    const auto firstEmpty = ((usedWidth + spacing) / step) * step;
    for (int x = firstEmpty; x + size <= getWidth(); x += step)
        graphics.drawRect(x, 0, size, size, 1);
    graphics.setColour(ana::ui::white);
    graphics.fillRect(groupSeparator);
}

void SettingsPanel::SettingsRow::Content::mouseDown(const juce::MouseEvent& event)
{
    disabledMarkTarget = nullptr;
    if (event.mods.isCtrlDown() && !event.mods.isShiftDown() && !event.mods.isAltDown() && !event.mods.isCommandDown()
        && (event.mods.isLeftButtonDown() || event.mods.isRightButtonDown()))
        for (auto* child : getChildren())
            if (auto* button = dynamic_cast<ControlButton*>(child); button != nullptr && button->isVisible()
                && !button->isEnabled() && button->getBounds().contains(event.getPosition()) && button->onMark)
            {
                disabledMarkTarget = button;
                break;
            }
}

void SettingsPanel::SettingsRow::Content::mouseUp(const juce::MouseEvent& event)
{
    if (disabledMarkTarget != nullptr && !event.mouseWasDraggedSinceMouseDown()
        && disabledMarkTarget->getBounds().contains(event.getPosition()) && disabledMarkTarget->onMark)
        disabledMarkTarget->onMark();
    disabledMarkTarget = nullptr;
}

int SettingsPanel::getCorrSettingsMode() const noexcept
{
    const auto* mode = processor.getRawParameterValue(PluginProcessor::corrModeParameterId);
    return mode != nullptr ? juce::roundToInt(mode->load(std::memory_order_relaxed)) : 0;
}

void SettingsPanel::resized()
{
    if (getWidth() <= 0 || getHeight() <= 0 || settingsRows.back() == nullptr)
        return;

    auto area = getLocalBounds().reduced(spacing);
    area.removeFromTop(spacing);
    search.setBounds(area.removeFromTop(search.displayedHeight()));
    area.removeFromTop(spacing);
    settingsViewport.setBounds(area);

    auto unplaced = settingsControls();
    const auto put = [&](SettingsRow& row, juce::Component& control, juce::Rectangle<int> bounds)
    {
        row.put(control, bounds);
        unplaced.removeFirstMatchingValue(&control);
    };
    const auto finishRow = [&](size_t index, int width)
    {
        settingsRows[index]->layoutRow({0, static_cast<int>(index) * step, area.getWidth(), size}, width);
    };

    auto& main = *settingsRows[mainRow];
    int x = 0;
    const auto addMain = [&](juce::Component& control)
    {
        put(main, control, {x, 0, size, size});
        x += step;
    };
    addMain(slotsControl);
    addMain(snapshotsControl);
    addMain(modeControl);
    addMain(displayControl);
    addMain(takeControl);
    addMain(freezeControl);
    addMain(compensationControl);
    addMain(screensaverControl);
    for (size_t index = 0; index + 1 < mainActions.size(); ++index)
        if (auto* control = mainActions[index].getComponent())
            addMain(*control);
    addMain(windowWidthControl);
    addMain(dockSizeControl);
    addMain(alwaysOnTopControl);
    put(main, oscPanel, {x, 0, contentWidth, size});
    x += contentWidth + spacing;

    // Reuse the existing group separator directly before ABOUT, which is
    // always the last control in MAIN (after the OSC group).
    main.setGroupSeparator({});
    if (auto* about = mainActions.back().getComponent())
    {
        constexpr int separatorWidth = 2;
        main.setGroupSeparator({x - (spacing + separatorWidth) / 2, 0, separatorWidth, size});
        addMain(*about);
    }
    finishRow(mainRow, x - spacing);

    const auto layoutPanel = [&](size_t index, juce::Component* panel, int width)
    {
        if (panel != nullptr)
            put(*settingsRows[index], *panel, {0, 0, width, size});
        finishRow(index, width);
    };
    layoutPanel(animationRow, animationContent, animationContent != nullptr ? animationContent->preferredEmbeddedWidth() : 0);

    laidOutCorrMode = getCorrSettingsMode();
    for (size_t section = 0; section < ana::settings_detail::sectionKeys.size(); ++section)
    {
        auto& row = *settingsRows[firstModuleRow + section];
        x = 0;
        const auto place = [&](juce::Component& control)
        {
            if (!control.isVisible()) return;
            control.getProperties().set("settingsModule", ana::settings_detail::sectionKeys[section]);
            put(row, control, {x, 0, size, size});
            x += step;
        };
        const auto group = [&](std::initializer_list<juce::Component*> controls)
        {
            for (auto* control : controls) place(*control);
        };
        const auto time = [&](ParameterControl& milliseconds, ParameterControl& note, ControlButton& mode)
        {
            const juce::Rectangle<int> bounds(x, 0, size, size);
            put(row, milliseconds, bounds);
            put(row, note, bounds);
            x += step;
            place(mode);
        };

        if(section==3)
        {
            group({ &lvlsSettings.rmsWindowControl,&lvlsSettings.peakHoldControl,
                &lvlsSettings.readoutIntervalControl,
                &lvlsSettings.peakRangeHighControl,&lvlsSettings.peakRangeLowControl,

                &lvlsSettings.loudnessRangeHighControl,&lvlsSettings.loudnessRangeLowControl });
            group({ &lvlsSettings.clearOnPlayButton,&lvlsSettings.resetClickButton });
            group({ &lvlsSettings.peakRmsVisibleButton,&lvlsSettings.loudnessVisibleButton,
                &lvlsSettings.metricsVisibleButton });
        }
        else if(section==0 || section==1)
        {
            auto& spec=section==0 ? specSettings : specMapSettings;
            place(spec.monitorModeControl);
            if(section==1)
            {
                time(spec.mapTimeControl,spec.mapTimeNoteControl,spec.mapTimeBaseButton);
                group({ &spec.frequencyScaleControl,&spec.mapColourMapControl,
                    &spec.fftSizeControl,&spec.mapTimeOverlapControl });
                group({ &spec.slopeControl,&spec.rangeHighControl,&spec.rangeLowControl,
                    &spec.highQualityRenderingButton,&spec.mapLeftToRightButton });
            }
            else
            {
                place(spec.splitViewButton);
                group({ &spec.frequencyScaleControl,&spec.fftSizeControl,&spec.fftOverlapControl,
                    &spec.averageTimeControl,&spec.smoothingControl,&spec.slopeControl });
                group({ &spec.filledDisplayButton,&spec.secondGraphButton,
                    &spec.firstGraphTypeControl,&spec.firstGraphColourControl,
                    &spec.secondGraphTypeControl,&spec.secondGraphColourControl,&spec.graphOpacityControl });
            }
            if(section==0) group({ &spec.antiAliasButton });
            group({ &spec.clearOnPlayButton,&spec.resetClickButton });
            group({ &spec.cursorButton,&spec.cursorVerticalButton,
                &spec.horizontalZoomButton,&spec.verticalZoomButton,
                &spec.horizontalReadoutsButton,&spec.verticalReadoutsButton });
            group({ &spec.cursorNotesButton });
        }
        else if(section==2)
        {
            auto& corr = laidOutCorrMode == 2 ? corrSignedSettings : laidOutCorrMode == 1 ? corrFreqSettings : corrSettings;
            group({ &corrModeControl,&corr.frequencyScaleControl,&corr.fftSizeControl,&corr.fftOverlapControl,
                &corr.averageTimeControl,&corr.smoothingControl });
            group({ &corr.filledDisplayButton,&corr.secondGraphButton,
                &corr.firstGraphTypeControl,&corr.firstGraphColourControl,
                &corr.secondGraphTypeControl,&corr.secondGraphColourControl,&corr.graphOpacityControl });
            group({ &corr.clearOnPlayButton,&corr.resetClickButton });
            group({ &corr.cursorButton,&corr.cursorVerticalButton,
                &corr.horizontalZoomButton,&corr.verticalZoomButton,
                &corr.horizontalReadoutsButton,&corr.verticalReadoutsButton });
            group({ &corr.cursorNotesButton });
        }
        else
        {
            time(scopSettings.timeControl,scopSettings.timeNoteControl,scopSettings.timeBaseButton);
            group({ &scopSettings.slopeControl, &scopSettings.linkedNormalizeButton, &overallFullControl, &scopClearControl,
                    &scopSettings.overallMonitorControl });
            place(scopSettings.crossoverCountControl);
            for(auto& control:scopSettings.crossoverControls) place(*control);
            group({ &scopSettings.equalHeightButton,&scopSettings.leftToRightButton,
                &scopSettings.styleControl,&scopSettings.opacityControl });
            group({ &scopSettings.horizontalZoomButton,&scopSettings.verticalZoomButton,
                &scopSettings.horizontalReadoutsButton,&scopSettings.verticalReadoutsButton });
            group({ &scopSettings.monitorControlsButton,&scopSettings.toolsButton });
        }
        finishRow(firstModuleRow + section, juce::jmax(0, x - spacing));
    }
    for (auto* control : unplaced)
        control->setBounds({});

    const auto contentHeight = static_cast<int>(settingsRows.size()) * step - spacing;
    settingsContent.setSize(area.getWidth(), juce::jmax(contentHeight, settingsViewport.getHeight()));
    setScrollPosition(juce::jlimit(0, getScrollMaximum(), getScrollPosition()));
    if (onScrollChanged) onScrollChanged();
}
