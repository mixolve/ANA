#include "shared/shell/ControlDock.h"
#include "shared/shell/AboutPanel.h"
#include "shared/shell/SlotsPanel.h"
#include "shared/shell/NumericValueBox.h"
#include "shared/shell/HostShortcutDocumentWindow.h"
#include "shared/shell/EdgeResizeHandle.h"
#include "Editor.h"
#include "EditorSizeLimits.h"
#include "Processor.h"
#include "offline/shell/EditorRenderer.h"
#include "shared/shell/Theme.h"
#include "shared/shell/EditorMinimumWidth.h"
#include "shared/shell/AuxiliaryWindowFocus.h"
#include "shared/shell/GraphColours.h"
#include "shared/shell/EditorWindowResize.h"
#include "shared/shell/WindowGeometry.h"
#include "shared/scop/Layout.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <cstdio>
#include <cstring>
#include <set>
#include <utility>

using ana::editor_detail::minimumEditorHeight;
using ana::editor_detail::minimumEditorWidth;

namespace
{
// SCOP reserves minimum height for visible bands; other pages use compact bounds.
constexpr int defaultEditorHeight = minimumEditorHeight;
constexpr int maximumSettingsWindowHeight = 1200;
constexpr auto settingsVisibilityKey = "ana.settings.dock.visible";
constexpr auto settingsHeightKey = "ana.settings.expanded.height";
constexpr int snapshotFileMagic = 0x414e4153; // "ANAS"
constexpr int snapshotFileVersion = 3;
constexpr int maximumSnapshotNameLength = 256;
constexpr const char* snapshotFileExtension = ".anasnapshot";
constexpr const char* snapshotFileWildcard = "*.anasnapshot";

const auto& snapshotColourOptions = ana::ui::graphColourOptions;


juce::String formatSnapshotGain(const float gainDb)
{
    const auto clamped = juce::jlimit(SpecView::snapshotGainMinimumDb, SpecView::snapshotGainMaximumDb, gainDb);
    const auto absolute = juce::String(std::abs(clamped), 2).paddedLeft('0', 5);
    return juce::String(clamped >= 0.0f ? "+" : "-") + absolute;
}

class InvisibleResizableEdgeComponent final : public EdgeResizeHandle
{
public:
    InvisibleResizableEdgeComponent(juce::AudioProcessorEditor* editor,
        juce::ResizableEdgeComponent::Edge edge)
        : EdgeResizeHandle(*editor,
            edge == juce::ResizableEdgeComponent::leftEdge || edge == juce::ResizableEdgeComponent::rightEdge
                ? Axis::horizontal : Axis::vertical, 1, 100000,
            edge == juce::ResizableEdgeComponent::leftEdge || edge == juce::ResizableEdgeComponent::topEdge),
          target(*editor), side(edge) {}
    void mouseDown(const juce::MouseEvent& event) override
    { nativeResize.begin(target, side); EdgeResizeHandle::mouseDown(event); }
    void mouseDrag(const juce::MouseEvent& event) override
    { EdgeResizeHandle::mouseDrag(event); nativeResize.update(); }
    void mouseUp(const juce::MouseEvent&) override { nativeResize.update(); nativeResize.end(); }
private:
    juce::AudioProcessorEditor& target;
    juce::ResizableEdgeComponent::Edge side;
    EditorWindowResize nativeResize;
};

class InvisibleResizableCornerComponent final : public EdgeResizeHandle
{
public:
    explicit InvisibleResizableCornerComponent(juce::AudioProcessorEditor* editor)
        : EdgeResizeHandle(*editor, Axis::both, 1, 100000),
          target(*editor) {}
    void mouseDown(const juce::MouseEvent& event) override
    { nativeResize.beginCorner(target); EdgeResizeHandle::mouseDown(event); }
    void mouseDrag(const juce::MouseEvent& event) override
    { EdgeResizeHandle::mouseDrag(event); nativeResize.update(); }
    void mouseUp(const juce::MouseEvent&) override { nativeResize.update(); nativeResize.end(); }
private:
    juce::AudioProcessorEditor& target;
    EditorWindowResize nativeResize;
};

class EditorSizeConstrainer final : public juce::ComponentBoundsConstrainer
{
public:
    void applyBoundsToComponent(juce::Component& component, juce::Rectangle<int> bounds) override
    {
        // The host owns the editor's origin. JUCE's left/top edge resizers
        // otherwise shift the plugin inside its host instead of resizing it.
        bounds.setPosition(component.getPosition());
        juce::ComponentBoundsConstrainer::applyBoundsToComponent(component, bounds);
    }
};

class SettingsPage final : public juce::Component, private juce::ComponentListener
{
public:
    explicit SettingsPage(juce::Component& content)
    {
        setWantsKeyboardFocus(true);
        back.setSquareStyle(true);
        back.setSquareRailVisible(true);
        back.setSlotIndicatorVisible(false);
        back.onClick = [this] { if (onBack) onBack(); };
        addAndMakeVisible(back);

        scrollSlider.setRange(0.0, 1.0);
        scrollSlider.textFromValueFunction = [](double value)
        { return juce::String(juce::roundToInt(value * 99.0)).paddedLeft('0', 2); };
        scrollSlider.valueFromTextFunction = [](const juce::String& value)
        { return juce::jlimit(0.0, 1.0, value.getDoubleValue() / 99.0); };
        scrollSlider.onValueChange = [this]
        { viewport.setViewPosition(0, juce::roundToInt(scrollSlider.getValue() * maxScroll())); };
        scrollControl.setName("settings-page-vertical-scroll");
        scrollControl.setSquareStyle([] { return juce::String("VERTICAL\nSCROLL"); });
        scrollControl.setScrollTilePresentation(false);
        scrollControl.setSlotIndicatorVisible(false);
        scrollControl.setSquareDragScale(-0.5);
        scrollControl.onResetRequested = [this] { scrollSlider.setValue(0.0, juce::sendNotificationSync); };
        addAndMakeVisible(scrollControl);

        viewport.setScrollBarsShown(false, false, false, false);
        viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        viewport.setWantsKeyboardFocus(false);
        viewport.setViewedComponent(&content, false);
        content.addComponentListener(this);
        viewport.onViewChanged = [this] { syncScroll(); };
        addAndMakeVisible(viewport);
    }

    explicit SettingsPage(AboutPanel& document)
        : SettingsPage(static_cast<juce::Component&>(document))
    {
        aboutDocument = &document;
    }

    ~SettingsPage() override
    {
        if (auto* content = viewport.getViewedComponent()) content->removeComponentListener(this);
        viewport.onViewChanged = nullptr;
        viewport.setViewedComponent(nullptr, false);
    }

    std::function<void()> onBack;
    std::function<void()> onClose;
    std::function<void(bool)> onInvertShow;

    void enableInvertShow(bool enabled)
    {
        scrollControl.setSquareFooterVisible(true);
        invertShow.setButtonText("IS");
        invertShow.setToggleState(enabled, juce::dontSendNotification);
        invertShow.onClick = [this] { if (onInvertShow) onInvertShow(invertShow.getToggleState()); };
        addAndMakeVisible(invertShow);
    }

    void setInvertShow(bool enabled)
    {
        invertShow.setToggleState(enabled, juce::dontSendNotification);
        repaint();
    }

    void hide()
    {
        if (onClose) onClose();
        setVisible(false);
    }

    void paint(juce::Graphics& graphics) override { graphics.fillAll(ana::ui::square::panelBackground); }

    void resized() override
    {
        using namespace ana::ui::square;
        auto bounds = getLocalBounds().reduced(spacing);
        bounds.removeFromTop(spacing);
        if (aboutDocument != nullptr)
        {
            back.setBounds(bounds.removeFromLeft(size).withHeight(size));
            scrollControl.setBounds(bounds.removeFromRight(size).withHeight(size));
            bounds.reduce(spacing, 0);
        }
        else
        {
            const auto header = bounds.removeFromTop(size);
            back.setBounds(header.withWidth(size));
            scrollControl.setBounds(header.withLeft(header.getRight() - size));
            bounds.removeFromTop(spacing);
        }
        // Subpages (ABOUT, SLOTS, SNAPSHOTS) have no help toggle. Keep
        // SNAPSHOTS' existing INVERT SHOW action across the entire footer.
        if (invertShow.isVisible())
            invertShow.setBounds(footerBounds(scrollControl.getBounds()));
        viewport.setBounds(bounds);
        if (auto* content = viewport.getViewedComponent())
        {
            const auto height = aboutDocument != nullptr ? aboutDocument->getPreferredHeight(bounds.getWidth())
                                                         : content->getHeight();
            content->setSize(bounds.getWidth(), height);
        }
        viewport.setViewPosition(0, juce::jlimit(0, maxScroll(), viewport.getViewPositionY()));
        syncScroll();
    }

    void mouseWheelMove(const juce::MouseEvent& event, const juce::MouseWheelDetails& wheel) override
    {
        if (!scrollControl.isInteractionEnabled() || scrollControl.isBeingEdited()
            || !scrollControl.getBounds().contains(event.getEventRelativeTo(this).getPosition()))
            return;
        using namespace ana::ui::square;
        const auto travel = rail(scrollControl.getLocalBounds()).getWidth() - indicatorSize;
        const auto fine = event.mods.isShiftDown() ? 0.1 : 1.0;
        scrollSlider.setValue(scrollSlider.getValue() - wheel.deltaY * fine * size / (16.0 * travel),
                              juce::sendNotificationSync);
    }

    bool keyPressed(const juce::KeyPress& key) override
    {
        if (aboutDocument != nullptr || !key.isKeyCode(juce::KeyPress::escapeKey) || !onBack) return false;
        onBack();
        return true;
    }

private:
    void componentMovedOrResized(juce::Component&, bool, bool resized) override
    {
        if (resized) syncScroll();
    }

    int maxScroll() const
    {
        const auto* content = viewport.getViewedComponent();
        return content != nullptr ? juce::jmax(0, content->getHeight() - viewport.getHeight()) : 0;
    }

    void syncScroll()
    {
        const auto maximum = maxScroll();
        const auto value = maximum > 0 ? juce::jlimit(0.0, 1.0, double(viewport.getViewPositionY()) / maximum) : 0.0;
        scrollSlider.setValue(value, juce::dontSendNotification);
        scrollControl.setInteractionEnabled(maximum > 0);
        scrollControl.repaint();
    }

    class Viewport final : public juce::Viewport
    {
    public:
        std::function<void()> onViewChanged;
        void visibleAreaChanged(const juce::Rectangle<int>&) override
        { if (onViewChanged) onViewChanged(); }
        void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override {}
    };
    Viewport viewport;
    AboutPanel* aboutDocument = nullptr;
    ControlButton back { "BACK" };
    juce::Slider scrollSlider;
    NumericValueBox scrollControl { scrollSlider };
    AnaDockToggle invertShow { "vertical-scroll-invert-show" };
};

class SettingsWindowContent final : public juce::Component, private juce::Timer
{
    static constexpr int frameThickness = 2;

public:
    void paint(juce::Graphics& g) override { g.fillAll(ana::ui::square::panelBackground); }
    void paintOverChildren(juce::Graphics& g) override
    {
        NumericValueBox::paintRangeIndicators(g, *this);
        paintSearchHighlight(g);
        if (!dock.dockOnly()) controlHelp.paint(g, *this);
        g.setColour(ana::ui::background);
        g.drawRect(getLocalBounds(), frameThickness);
    }
    explicit SettingsWindowContent(SettingsPanel& panelIn)
        : dock(panelIn.getProcessor(),panelIn), panel(panelIn)
    {
        getProperties().set("emptyEditorBackground",true);
        panel.getProperties().set("externalSettingsFrame",true);
        addAndMakeVisible(panel);
        addAndMakeVisible(dock);
        getProperties().set(ana::ui::square::invertShowProperty, dock.isInvertShowEnabled());
        dock.onInvertShowChanged = [this](bool enabled)
        {
            getProperties().set(ana::ui::square::invertShowProperty, enabled);
            if (snapshotsPage != nullptr) snapshotsPage->setInvertShow(enabled);
        };
        addMouseListener(this, true);
        startTimerHz(40);
    }

    ~SettingsWindowContent() override { stopTimer(); }

    void showPopup(const juce::Rectangle<int> anchorBounds,
                   const juce::StringArray& choices,
                   const int selectedIndex,
                   std::function<void(int)> onSelect,
                   std::vector<bool> enabledChoices = {})
    {
        dismissChoicePrompt();

        juce::Component::SafePointer<SettingsWindowContent> safeContent(this);
        choicePrompt = std::make_unique<ChoicePopup>(
            anchorBounds, choices, std::move(enabledChoices), selectedIndex,
            [safeContent, select = std::move(onSelect)] (const int index)
            {
                if (safeContent != nullptr && select != nullptr)
                    select(index);
            },
            [safeContent]
            {
                if (safeContent != nullptr) safeContent->dismissChoicePrompt();
            });
        addAndMakeVisible(*choicePrompt);
        choicePrompt->setBounds(getLocalBounds());
        choicePrompt->toFront(true);
    }

    void showAboutPage()
    {
        if (aboutPage == nullptr)
        {
            about = std::make_unique<AboutPanel>();
            aboutPage = std::make_unique<SettingsPage>(*about);
        }
        showPage(*aboutPage);
    }

    void dismissAboutPage()
    {
        if (activePage == aboutPage.get()) dismissPage();
    }

    void showSlotsPopup()
    {
        if (slotsPage == nullptr)
        {
            slotsPage = std::make_unique<SettingsPage>(searchableSlots());
            slotsPage->onClose = [this] { slotsList->cancelMove(); };
        }
        showPage(*slotsPage);
    }

    void showSnapshotsPopup(juce::Component& snapshots, std::function<void()> onClose)
    {
        if (snapshotsPage == nullptr)
        {
            snapshotsPage = std::make_unique<SettingsPage>(snapshots);
            snapshotsPage->onClose = std::move(onClose);
            snapshotsPage->enableInvertShow(dock.isInvertShowEnabled());
            snapshotsPage->onInvertShow = [this](bool enabled) { dock.setInvertShow(enabled); };
        }
        showPage(*snapshotsPage);
    }

    std::function<void()> onContentSizeChanged;

    void addPageSearchResults(juce::Component& snapshots, std::vector<ana::ui::SettingsSearch::Result>& results)
    {
        using Search = ana::ui::SettingsSearch;
        Search::appendControls(results, searchableSlots(), "SLOTS", Search::Page::slots);
        Search::appendControls(results, snapshots, "SNAP SHOTS", Search::Page::snapshots);
    }

    void revealSearchResult(juce::Component& target)
    {
        ana::ui::SettingsSearch::reveal(target, *this);
        searchTarget = &target;
        searchStarted = juce::Time::getMillisecondCounter();
        repaint();
    }

    void dismissPage()
    {
        if (activePage == nullptr) return;
        auto* page = std::exchange(activePage, nullptr);
        page->hide();
        resized();
        if (onContentSizeChanged) onContentSizeChanged();
    }

    void showChoicePrompt(ParameterControl& control)
    {
        const auto choices = control.getChoiceNames();
        if (choices.isEmpty())
            return;

        juce::Component::SafePointer<ParameterControl> safeControl(&control);
        showPopup(getLocalArea(&control, control.getValueBounds()), choices, control.getSelectedChoiceIndex(),
                  [safeControl] (const int selectedIndex)
                  {
                      if (safeControl != nullptr)
                          safeControl->setSelectedChoiceIndex(selectedIndex);
                  }, control.getEnabledChoices());
    }

    void dismissChoicePrompt()
    {
        choicePrompt.reset();
    }

    void resized() override
    {
        auto area=getLocalBounds();
        panel.setVisible(!dock.dockOnly() && activePage == nullptr);
        dock.setVisible(activePage == nullptr);
        if (activePage != nullptr)
        {
            activePage->setBounds(area);
            activePage->toFront(false);
        }
        if(dock.dockOnly()) { panel.setBounds({}); dock.setBounds(area); }
        else
        {
            dock.setBounds(area.removeFromBottom(ControlDock::expandedHeight));
            panel.setBounds(area);
        }
        if (choicePrompt != nullptr)
        {
            choicePrompt->setBounds(getLocalBounds());
            choicePrompt->toFront(true);
        }
    }

public:
    ControlDock dock;
private:
    SlotsPanel& searchableSlots()
    {
        if (slotsList == nullptr)
        {
            slotsList = std::make_unique<SlotsPanel>(panel.getProcessor().getHostSlots());
            slotsList->setSize(0, SlotsPanel::contentHeight);
        }
        return *slotsList;
    }

    void paintSearchHighlight(juce::Graphics& g)
    {
        if (searchTarget == nullptr || !searchTarget->isShowing()) return;
        const auto elapsed = juce::Time::getMillisecondCounter() - searchStarted;
        if (elapsed >= 1100 || (elapsed / 140) % 2 != 0) return;
        const juce::Graphics::ScopedSaveState state(g);
        for (auto* parent = searchTarget->getParentComponent(); parent != nullptr && parent != this; parent = parent->getParentComponent())
            if (dynamic_cast<juce::Viewport*>(parent) != nullptr)
                g.reduceClipRegion(getLocalArea(parent, parent->getLocalBounds()));
        g.setColour(ana::ui::white);
        g.drawRect(getLocalArea(searchTarget, searchTarget->getLocalBounds()), 2);
    }

    void showPage(SettingsPage& page)
    {
        panel.dismissParameterEditors();
        dismissChoicePrompt();
        if (activePage != nullptr && activePage != &page) activePage->hide();
        activePage = &page;
        page.onBack = [this] { dismissPage(); };
        addAndMakeVisible(page);
        resized();
        page.toFront(true);
        page.grabKeyboardFocus();
        if (onContentSizeChanged) onContentSizeChanged();
    }

    void timerCallback() override
    {
       #if JUCE_MAC
        updateNativeHover();
       #endif
        if (isShowing())
        {
            if (activePage != nullptr)
            {
                dock.refreshInvertShow();
                dock.refreshControlHelp();
            }
            if (onContentSizeChanged) onContentSizeChanged();
        }
        controlHelp.update(*this, !dock.dockOnly() && dock.isControlHelpEnabled());
        if (searchTarget != nullptr)
        {
            repaint(getLocalArea(searchTarget, searchTarget->getLocalBounds()));
            if (juce::Time::getMillisecondCounter() - searchStarted >= 1100) searchTarget = nullptr;
        }
    }

   #if JUCE_MAC
    void updateNativeHover()
    {
        auto* window = getTopLevelComponent();
        const auto screen = juce::Desktop::getMousePosition();
        const auto point = getLocalPoint(nullptr, screen);
        const auto active = isShowing() && getLocalBounds().contains(point)
            && ana::ui::hiddenValueDrags == 0 && auxiliaryWindowIsUnderPointer(*window);
        window->getProperties().set(ana::ui::auxiliaryPointerInside, active);
        auto* target = active ? getComponentAt(point) : nullptr;
        if (target == hoverTarget.getComponent() && point == lastHoverPoint) return;

        const auto repaintPath = [this](juce::Component* component)
        {
            for (; component != nullptr && component != this; component = component->getParentComponent())
                if (dynamic_cast<NumericValueBox*>(component) != nullptr
                    || dynamic_cast<ControlButton*>(component) != nullptr
                    || dynamic_cast<AnaDockToggle*>(component) != nullptr
                    || dynamic_cast<SlotIndicator*>(component) != nullptr
                    || dynamic_cast<EllipsisLabel*>(component) != nullptr)
                    component->repaint();
        };
        if (hoverTarget.getComponent() != target) repaintPath(hoverTarget);
        repaintPath(target);
        hoverTarget = target;
        lastHoverPoint = point;
    }

    juce::Component::SafePointer<juce::Component> hoverTarget;
    juce::Point<int> lastHoverPoint;
   #endif

    void mouseEnter(const juce::MouseEvent& event) override { refreshTopGapCursor(event); }
    void mouseMove(const juce::MouseEvent& event) override { refreshTopGapCursor(event); }

    void refreshTopGapCursor(const juce::MouseEvent& event)
    {
        if (dock.dockOnly() || activePage != nullptr
            || event.mods.isAnyMouseButtonDown() || ana::ui::hiddenValueDrags > 0)
            return;

        const auto position = event.getEventRelativeTo(this).getPosition();
        const auto viewportTop = getLocalPoint(&panel, juce::Point<int>(0, panel.getScrollViewportTop())).y;
        if (getLocalBounds().withBottom(viewportTop).contains(position))
        {
            // The host can change the system cursor independently of JUCE's cached cursor.
            auto mouse = event.source;
            mouse.forceMouseCursorUpdate();
        }
    }

    SettingsPanel& panel;
    ana::ui::ControlHelp controlHelp;
    std::unique_ptr<AboutPanel> about;
    std::unique_ptr<SlotsPanel> slotsList;
    std::unique_ptr<SettingsPage> slotsPage, snapshotsPage, aboutPage;
    SettingsPage* activePage = nullptr;
    juce::Component::SafePointer<juce::Component> searchTarget;
    uint32_t searchStarted = 0;
    std::unique_ptr<ChoicePopup> choicePrompt;
};

class SnapshotRow final : public juce::Component
{
public:
    SnapshotRow(SpecView& specViewIn, const size_t snapshotIndexIn,
                const int initialColourIndex)
        : specView(specViewIn), snapshotIndex(snapshotIndexIn)
    {
        getProperties().set("emptyEditorBackground", true);

        gainSlider.setRange(SpecView::snapshotGainMinimumDb,
                            SpecView::snapshotGainMaximumDb, 0.01);
        gainSlider.setValue(0.0, juce::dontSendNotification);
        gainSlider.textFromValueFunction = [] (double value)
        { return formatSnapshotGain(static_cast<float>(value)); };
        gainSlider.valueFromTextFunction = [] (const juce::String& value)
        { return value.trim().getDoubleValue(); };
        gainSlider.onValueChange = [this]
        {
            if (!updatingGainValue && isAvailable())
                setGainDb(static_cast<float>(gainSlider.getValue()));
        };
        gainControl.setSquareStyle([] { return juce::String("GAIN"); });
        gainControl.setSlotIndicatorVisible(false);
        gainControl.setNumericControlEnabled(true);
        gainControl.onResetRequested = [this]
        {
            if (isAvailable()) setGainDb(0.0f);
        };
        addAndMakeVisible(gainControl);
        gainControl.onEditorVisibilityChanged = [this] (bool editing)
        { if (onTextEditingChanged) onTextEditingChanged(editing); };

        for (auto* control : std::array<NumericValueBox*, 5> {
                 &cameraControl, &colourControl, &exportControl, &importControl, &visibilityControl })
        {
            control->setNumericControlEnabled(false);
            control->setSlotIndicatorVisible(false);
            addAndMakeVisible(*control);
        }
        cameraControl.setDiscreteAction("MAKE\nSNAP", [this]
        {
            if (isAvailable() && specView.captureSnapshot(snapshotIndex))
            {
                setHidden(false);
                exportControl.setInteractionEnabled(true);
                if (onSnapshotDataChanged) onSnapshotDataChanged();
            }
        });
        exportControl.setDiscreteAction("EXPORT\nONE", [this]
        { if (isAvailable() && onExportRequested) onExportRequested(*this); });
        importControl.setDiscreteAction("IMPORT\nONE", [this]
        { if (isAvailable() && onImportRequested) onImportRequested(*this); });

        colourSlider.setRange(0.0, double(snapshotColourOptions.size() - 1), 1.0);
        colourControl.setSquareStyle([] { return juce::String("COLOUR"); });
        colourControl.setDiscreteChoiceCount(static_cast<int>(snapshotColourOptions.size()));
        colourControl.displayTextProvider = [this]
        { return juce::String(snapshotColourOptions[static_cast<size_t>(colourIndex)].name); };
        colourControl.onChoiceClicked = [this](int direction)
        {
            if (!isAvailable()) return;
            const auto count = static_cast<int>(snapshotColourOptions.size());
            setColourIndex((colourIndex + (direction < 0 ? count - 1 : 1)) % count);
        };
        colourControl.onDiscreteEdited = [this]
        { if (isAvailable()) setColourIndex(juce::roundToInt(colourSlider.getValue())); };

        visibilityControl.setSquareStyle([] { return juce::String("VISI\nBILITY"); });
        visibilitySlider.setRange(0.0, 1.0, 1.0);
        visibilityControl.setDiscreteChoiceCount(2);
        visibilityControl.setBinaryToggle(true);
        visibilitySlider.onValueChange = [this]
        {
            if (isAvailable()) specView.setSnapshotVisible(snapshotIndex, visibilitySlider.getValue() >= 0.5);
        };
        visibilityControl.onChoiceClicked = [this](int)
        {
            if (isAvailable())
                visibilitySlider.setValue(1.0 - visibilitySlider.getValue(), juce::sendNotificationSync);
        };
        visibilityControl.displayTextProvider = [this]
        { return visibilitySlider.getValue() >= 0.5 ? juce::String("VISIBLE") : juce::String("HIDDEN"); };

        // Stable action IDs are used when the user pins controls in the dock.
        cameraControl.setName("snapshots.shot");
        visibilityControl.setName("snapshots.hide");

        colourIndex = initialColourIndex;
        bindGainAttachment();
        syncFromSnapshot();
    }

    void resized() override
    {
        using namespace ana::ui::square;
        const auto visibleColumns = juce::jmax(1, (getWidth() + spacing) / (size + spacing));
        std::array<juce::Component*, 6> controls {
            &cameraControl, &gainControl, &colourControl,
            &visibilityControl, &importControl, &exportControl
        };
        for (int index = 0; index < static_cast<int>(controls.size()); ++index)
            controls[static_cast<size_t>(index)]->setBounds(
                (index % visibleColumns) * (size + spacing),
                (index / visibleColumns) * (size + spacing), size, size);
    }

    juce::Array<juce::Component*> dockableControls()
    { return { &cameraControl, &visibilityControl }; }
    void dismissEditor() { gainControl.hideEditor(true); }
    void beginReorder() { dismissEditor(); gainAttachment.reset(); }
    void finishReorder(size_t first, size_t last)
    {
        auto& parameters = specView.getProcessor().getParameters();
        for (auto index = first; index <= last && index < 64; ++index)
            if (auto* parameter = parameters.getParameter(snapshotGainId(index)))
                parameter->setValueNotifyingHost(parameter->convertTo0to1(specView.getSnapshotGain(index)));
        bindGainAttachment();
    }

    size_t getSnapshotIndex() const noexcept { return snapshotIndex; }
    void setSnapshotIndex(const size_t newSnapshotIndex)
    {
        if (snapshotIndex != newSnapshotIndex)
        {
            snapshotIndex = newSnapshotIndex;
            bindGainAttachment();
        }
        syncFromSnapshot();
    }
    bool isAvailable() const noexcept { return snapshotIndex < specView.getSnapshotCount(); }
    void syncAvailability()
    {
        const auto available = isAvailable();
        cameraControl.setInteractionEnabled(available);
        colourControl.setInteractionEnabled(available);
        exportControl.setInteractionEnabled(available && specView.hasSnapshotData(snapshotIndex));
        importControl.setInteractionEnabled(available);
        visibilityControl.setInteractionEnabled(available);
        gainControl.setInteractionEnabled(available);
    }
    juce::String getSnapshotName() const { return specView.getSnapshotName(snapshotIndex); }

    void setColourIndex(const int newIndex)
    {
        if (!isAvailable()) return;
        colourIndex = juce::jlimit(0, static_cast<int>(snapshotColourOptions.size()) - 1, newIndex);
        colourSlider.setValue(double(colourIndex), juce::dontSendNotification);
        specView.setSnapshotColour(snapshotIndex, ana::ui::graphColour(colourIndex));
        colourControl.repaint();
    }

    void setGainDb(const float gainDb)
    {
        if (!isAvailable()) return;
        const auto clamped = juce::jlimit(SpecView::snapshotGainMinimumDb,
                                         SpecView::snapshotGainMaximumDb, gainDb);
        const auto quantised = std::round(clamped * 100.0f) * 0.01f;
        specView.setSnapshotGain(snapshotIndex, quantised);
        const juce::ScopedValueSetter<bool> guard(updatingGainValue, true);
        gainSlider.setValue(quantised, juce::sendNotificationSync);
        gainControl.repaint();
    }

    void syncFromSnapshot()
    {
        const auto hidden = !specView.isSnapshotVisible(snapshotIndex);
        visibilitySlider.setValue(hidden ? 0.0 : 1.0, juce::dontSendNotification);
        visibilityControl.repaint();
        syncGainFromSnapshot();
        const auto snapshotColour = specView.getSnapshotColour(snapshotIndex);
        for (size_t index = 0; index < snapshotColourOptions.size(); ++index)
            if (ana::ui::graphColour(static_cast<int>(index)) == snapshotColour)
            {
                colourIndex = static_cast<int>(index);
                colourSlider.setValue(double(colourIndex), juce::dontSendNotification);
                break;
            }
        colourControl.repaint();
        syncAvailability();
    }

    std::function<void(SnapshotRow&)> onImportRequested;
    std::function<void(SnapshotRow&)> onExportRequested;
    std::function<void()> onSnapshotDataChanged;
    std::function<void(bool)> onTextEditingChanged;

private:
    static juce::String snapshotGainId(size_t i)
    { return "snapshot_gain_" + juce::String(static_cast<int>(i) + 1); }
    void setHidden(bool hidden)
    {
        specView.setSnapshotVisible(snapshotIndex, !hidden);
        visibilitySlider.setValue(hidden ? 0.0 : 1.0, juce::dontSendNotification);
        visibilityControl.repaint();
    }
    void bindGainAttachment()
    {
        const auto savedGain = specView.getSnapshotGain(snapshotIndex);
        gainAttachment.reset();
        {
            const juce::ScopedValueSetter<bool> guard(updatingGainValue, true);
            if (snapshotIndex < 64)
                gainAttachment = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(
                    specView.getProcessor().getParameters(), snapshotGainId(snapshotIndex), gainSlider);
            gainSlider.setValue(savedGain, juce::sendNotificationSync);
        }
        if (isAvailable())
            specView.setSnapshotGain(snapshotIndex, savedGain);
        gainControl.repaint();
    }
    void syncGainFromSnapshot()
    {
        const juce::ScopedValueSetter<bool> guard(updatingGainValue, true);
        gainSlider.setValue(specView.getSnapshotGain(snapshotIndex), juce::sendNotificationSync);
        gainControl.repaint();
    }

    SpecView& specView;
    size_t snapshotIndex = 0;
    int colourIndex = 0;
    bool updatingGainValue = false;
    juce::Slider gainSlider, cameraSlider, colourSlider, exportSlider, importSlider, visibilitySlider;
    NumericValueBox gainControl { gainSlider };
    NumericValueBox cameraControl { cameraSlider };
    NumericValueBox colourControl { colourSlider };
    NumericValueBox exportControl { exportSlider };
    NumericValueBox importControl { importSlider };
    NumericValueBox visibilityControl { visibilitySlider };
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> gainAttachment;
};
} // namespace

// Name tiles are the only per-snapshot UI objects. All six actions above
// are shared and rebound to the selected tile.
class SnapshotNameTile final : public juce::Component
{
public:
    SnapshotNameTile(SpecView& view, size_t indexIn) : specView(view), index(indexIn)
    {
        getProperties().set("controlHelp", "SNAPSHOT. Click to select it or drag to change its position.");
        label.setFont(ana::ui::makeFont());
        label.setJustificationType(juce::Justification::centred);
        label.setColour(juce::Label::textWhenEditingColourId, ana::ui::background);
        label.setColour(juce::TextEditor::highlightColourId, ana::ui::background);
        label.setColour(juce::TextEditor::highlightedTextColourId, ana::ui::white);
        label.setColour(juce::CaretComponent::caretColourId, ana::ui::background);
        label.setEditable(false, false, false);
        label.onTextChange = [this]
        {
            auto name = label.getText().trim().substring(0, maximumSnapshotNameLength);
            if (name.isEmpty()) name = defaultName();
            specView.setSnapshotName(index, name);
            getProperties().set("searchTitle", name);
            if (name != label.getText()) label.setText(name, juce::dontSendNotification);
            repaint();
        };
        label.onEditorVisibilityChanged = [this](bool editing)
        {
            label.setVisible(editing);
            if (onTextEditingChanged) onTextEditingChanged(editing);
            repaint();
        };
        addChildComponent(label);
        refresh();
    }

    ~SnapshotNameTile() override
    {
        if (dragging) beginDragAutoRepeat(0);
    }

    void paint(juce::Graphics& g) override
    {
        using namespace ana::ui::square;
        const auto bounds = getLocalBounds();
        const auto textArea = textBounds(bounds, false);
        paintBody(g, bounds);
        const auto editing = label.isBeingEdited();
        const auto hovered = hover.ready(textArea, !dragging && !editing);
        paintTextButton(g, textArea, hovered, dragging || pressed || selected || editing, true);
        if (!editing && drawCaption(g, label.getText(), textArea, captionClock.elapsed(label.getText())))
            ana::ui::scheduleMarqueeRepaint(*this, marqueePending);
    }

    void resized() override { label.setBounds(ana::ui::square::textBounds(getLocalBounds(), false)); }
    void setSnapshotIndex(size_t newIndex) { index = newIndex; refresh(); }
    size_t getSnapshotIndex() const noexcept { return index; }
    void refresh()
    {
        auto name = specView.getSnapshotName(index);
        label.setText(name.isNotEmpty() ? name : defaultName(), juce::dontSendNotification);
        getProperties().set("searchTitle", label.getText());
        repaint();
    }
    void beginRename() { label.setVisible(true); label.showEditor(); }
    void dismissEditor() { label.hideEditor(true); }
    void setSelected(bool value) { selected = value; repaint(); }
    void cancelDrag()
    {
        if (dragging) beginDragAutoRepeat(0);
        dragging = pressed = false;
        setMouseCursor(juce::MouseCursor::NormalCursor);
        repaint();
    }

    std::function<void(size_t)> onSelected;
    std::function<void(bool)> onTextEditingChanged;
    std::function<void(SnapshotNameTile&, const juce::MouseEvent&, bool)> onDrag;

private:
    juce::String defaultName() const { return "SNAPS " + juce::String(static_cast<int>(index + 1)); }
    void mouseDown(const juce::MouseEvent& event) override
    {
        if (!event.mods.isLeftButtonDown() || event.mods.isPopupMenu()) return;
        pressed = true;
        if (onSelected) onSelected(index);
        repaint();
    }
    void mouseDrag(const juce::MouseEvent& event) override
    {
        if (!pressed || (!dragging && event.getDistanceFromDragStart() < 4)) return;
        if (!dragging)
        {
            dragging = true;
            setMouseCursor(juce::MouseCursor::DraggingHandCursor);
            beginDragAutoRepeat(40);
            repaint();
        }
        if (onDrag) onDrag(*this, event, false);
    }
    void mouseUp(const juce::MouseEvent& event) override
    {
        const auto wasDragging = dragging;
        cancelDrag();
        if (wasDragging && onDrag) onDrag(*this, event, true);
    }

    SpecView& specView;
    size_t index;
    EllipsisLabel label;
    ana::ui::square::Hover hover { *this };
    ana::ui::square::CaptionClock captionClock;
    bool selected = false, pressed = false, dragging = false, marqueePending = false;
};

class SnapshotsWindowContent final : public juce::Component
{
public:
    explicit SnapshotsWindowContent(SpecView& specViewIn)
        : specView(specViewIn), actionsRow(specViewIn, 0, ana::ui::defaultGraphColourIndex)
    {
        setName("unit.snapshots");
        getProperties().set("emptyEditorBackground", true);
        setOpaque(false);
        addControl.setDiscreteAction("ADD", [this] { addSnapshotRow(); });
        addAndMakeVisible(addControl);
        bulkImportControl.setDiscreteAction("IMPORT\nALL", [this] { beginBulkSnapshotImport(); });
        addAndMakeVisible(bulkImportControl);
        bulkExportControl.setDiscreteAction("EXPORT\nALL", [this] { beginBulkSnapshotExport(); });
        addAndMakeVisible(bulkExportControl);
        deleteControl.setDiscreteAction("DELETE", [this]
        { if (hasSelection()) deleteSnapshotRow(selectedSnapshot); });
        addAndMakeVisible(deleteControl);
        renameControl.setDiscreteAction("RENAME", [this]
        {
            if (hasSelection() && selectedSnapshot < snapshotRows.size())
            {
                revealSelected();
                snapshotRows[selectedSnapshot]->beginRename();
            }
        });
        addAndMakeVisible(renameControl);
        actionsRow.onSnapshotDataChanged = [this] { refreshBulkExport(); };

        actionsRow.onImportRequested = [this](SnapshotRow&)
        { clearInteractionSelection(); beginSnapshotImport(); };
        actionsRow.onExportRequested = [this](SnapshotRow&)
        { clearInteractionSelection(); beginSnapshotExport(); };
        actionsRow.onTextEditingChanged = [this](bool editing)
        { if (onTextEditingChanged) onTextEditingChanged(editing); };
        addAndMakeVisible(actionsRow);

        specView.onSnapshotStateRestored = [this] { restoreSnapshotRows(); };
        restoreSnapshotRows();
    }

    ~SnapshotsWindowContent() override
    {
        specView.onSnapshotStateRestored = nullptr;
    }

    juce::Array<juce::Component*> dockableControls()
    { return actionsRow.dockableControls(); }

    void paint(juce::Graphics& graphics) override
    { graphics.fillAll(ana::ui::square::panelBackground); }

    void resized() override
    {
        using namespace ana::ui::square;
        constexpr int stride = size + spacing;
        const auto visibleColumns = gridColumns();
        const auto position = [visibleColumns](int index)
        { return juce::Rectangle<int>((index % visibleColumns) * stride, (index / visibleColumns) * stride, size, size); };
        addControl.setBounds(position(0));
        deleteControl.setBounds(position(1));
        renameControl.setBounds(position(2));
        bulkImportControl.setBounds(position(4));
        bulkExportControl.setBounds(position(5));
        const auto actionHeight = actionRows() * stride;
        actionsRow.setBounds(0, actionHeight, getWidth(), actionHeight - spacing);
        for (size_t index = 0; index < snapshotRows.size(); ++index)
            snapshotRows[index]->setBounds(position(static_cast<int>(index)).translated(0, 2 * actionHeight));
        updateHeight();
    }

    std::function<void(bool)> onTextEditingChanged;

    void dismissEditors()
    {
        cancelSnapshotDrag();
        actionsRow.dismissEditor();
        for (auto& row : snapshotRows) row->dismissEditor();
    }

private:
    static constexpr size_t invalidIndex = static_cast<size_t>(-1);
    bool hasSelection() const noexcept
    { return selectedSnapshot < specView.getSnapshotCount(); }
    int gridColumns() const
    {
        using namespace ana::ui::square;
        return juce::jmax(1, (getWidth() + spacing) / (size + spacing));
    }

    int actionRows() const { return (6 + gridColumns() - 1) / gridColumns(); }

    void updateHeight()
    {
        using namespace ana::ui::square;
        const auto count = static_cast<int>(snapshotRows.size());
        const auto visibleColumns = gridColumns();
        const auto rows = (count + visibleColumns - 1) / visibleColumns;
        const auto height = (2 * actionRows() + rows) * (size + spacing) - spacing;
        if (getHeight() != height) setSize(getWidth(), height);
    }

    void selectSnapshot(size_t index)
    {
        if (index >= snapshotRows.size()) return;
        selectedSnapshot = index;
        for (size_t i = 0; i < snapshotRows.size(); ++i)
            snapshotRows[i]->setSelected(i == index);
        actionsRow.setSnapshotIndex(index);
        deleteControl.setInteractionEnabled(true);
        renameControl.setInteractionEnabled(true);
    }

    void restoreSnapshotRows()
    {
        cancelSnapshotDrag();
        const auto previousSelection = selectedSnapshot;
        snapshotRows.clear();
        for (size_t index = 0; index < specView.getSnapshotCount(); ++index)
            addNameTile(index);
        if (!snapshotRows.empty())
            selectSnapshot(previousSelection == invalidIndex ? 0
                : std::min(previousSelection, snapshotRows.size() - 1));
        else
        {
            selectedSnapshot = invalidIndex;
            actionsRow.syncAvailability();
            deleteControl.setInteractionEnabled(false);
            renameControl.setInteractionEnabled(false);
        }
        resized();
        refreshBulkExport();
        revealSelected();
    }

    void revealSelected()
    {
        if (!hasSelection()) return;
        auto* viewport = findParentComponentOfClass<juce::Viewport>();
        if (viewport == nullptr || viewport->getViewedComponent() == nullptr) return;
        const auto bounds = viewport->getViewedComponent()->getLocalArea(this, snapshotRows[selectedSnapshot]->getBounds());
        const auto position = viewport->getViewPositionY();
        if (bounds.getY() < position)
            viewport->setViewPosition(0, bounds.getY());
        else if (bounds.getBottom() > position + viewport->getHeight())
            viewport->setViewPosition(0, bounds.getBottom() - viewport->getHeight());
    }

    void addNameTile(size_t index)
    {
        auto row = std::make_unique<SnapshotNameTile>(specView, index);
        row->onSelected = [this](size_t selected) { selectSnapshot(selected); };
        row->onDrag = [this](SnapshotNameTile& tile, const juce::MouseEvent& event, bool released)
        { dragSnapshot(tile, event, released); };
        row->onTextEditingChanged = [this](bool editing)
        { if (onTextEditingChanged) onTextEditingChanged(editing); };
        addAndMakeVisible(*row);
        snapshotRows.push_back(std::move(row));
    }

    void moveTile(size_t from, size_t to)
    {
        if (from == to) return;
        const auto source = snapshotRows.begin() + static_cast<std::ptrdiff_t>(from);
        const auto destination = snapshotRows.begin() + static_cast<std::ptrdiff_t>(to);
        if (source < destination) std::rotate(source, source + 1, destination + 1);
        else std::rotate(destination, source, source + 1);
        resized();
    }

    void cancelSnapshotDrag()
    {
        if (dragPosition == invalidIndex) return;
        auto& tile = *snapshotRows[dragPosition];
        tile.cancelDrag();
        moveTile(dragPosition, tile.getSnapshotIndex());
        dragPosition = invalidIndex;
    }

    void dragSnapshot(SnapshotNameTile& tile, const juce::MouseEvent& event, bool released)
    {
        using namespace ana::ui::square;
        constexpr int stride = size + spacing;
        const auto from = tile.getSnapshotIndex();
        if (dragPosition == invalidIndex) dragPosition = from;
        const auto screen = event.source.getScreenPosition();
        auto* viewport = findParentComponentOfClass<juce::Viewport>();
        bool insideViewport = viewport != nullptr
            && viewport->getLocalBounds().toFloat().contains(viewport->getLocalPoint(nullptr, screen));
        if (insideViewport && !released)
        {
            const auto viewportPoint = viewport->getLocalPoint(nullptr, screen).roundToInt();
            viewport->autoScroll(viewportPoint.x, viewportPoint.y, 2 * spacing, spacing);
        }
        const auto point = getLocalPoint(nullptr, screen).roundToInt();
        const auto gridTop = 2 * actionRows() * stride;
        const auto overGrid = insideViewport && getLocalBounds().contains(point) && point.y >= gridTop;
        if (overGrid)
        {
            const auto visibleColumns = gridColumns();
            const auto index = ((point.y - gridTop) / stride) * visibleColumns + juce::jmin(visibleColumns - 1, point.x / stride);
            const auto to = juce::jmin(static_cast<size_t>(index), snapshotRows.size() - 1);
            moveTile(dragPosition, to);
            dragPosition = to;
        }
        if (!released) return;
        if (!overGrid)
        {
            cancelSnapshotDrag();
            return;
        }

        const auto to = std::exchange(dragPosition, invalidIndex);
        if (from == to) return;
        actionsRow.beginReorder();
        if (!specView.moveSnapshotSlot(from, to))
        {
            moveTile(to, from);
            actionsRow.finishReorder(from, from);
            return;
        }
        for (size_t index = juce::jmin(from, to); index <= juce::jmax(from, to); ++index)
            snapshotRows[index]->setSnapshotIndex(index);
        actionsRow.finishReorder(juce::jmin(from, to), juce::jmax(from, to));
        selectSnapshot(to);
    }

    size_t addSnapshotRow()
    {
        cancelSnapshotDrag();
        const auto index = specView.addSnapshotSlot();
        specView.setSnapshotName(index, "SNAPS " + juce::String(static_cast<int>(index + 1)));
        specView.setSnapshotColour(index, ana::ui::graphColour(ana::ui::defaultGraphColourIndex));
        addNameTile(index);
        selectSnapshot(index);
        resized();
        revealSelected();
        return index;
    }

    void deleteSnapshotRow(size_t index)
    {
        cancelSnapshotDrag();
        if (index >= snapshotRows.size() || !specView.removeSnapshotSlot(index)) return;
        snapshotRows.erase(snapshotRows.begin() + static_cast<std::ptrdiff_t>(index));
        for (size_t i = index; i < snapshotRows.size(); ++i)
            snapshotRows[i]->setSnapshotIndex(i);
        if (snapshotRows.empty())
        {
            selectedSnapshot = invalidIndex;
            actionsRow.syncAvailability();
            deleteControl.setInteractionEnabled(false);
            renameControl.setInteractionEnabled(false);
        }
        else selectSnapshot(std::min(index, snapshotRows.size() - 1));
        resized();
        refreshBulkExport();
    }

    void clearInteractionSelection()
    {
        juce::Component::unfocusAllComponents();
    }

    void beginBulkSnapshotImport()
    {
        const auto startDirectory = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
        snapshotFileChooser = std::make_unique<juce::FileChooser>(
            "IMPORT SNAPS", startDirectory, snapshotFileWildcard);
        juce::Component::SafePointer<SnapshotsWindowContent> safeContent(this);
        snapshotFileChooser->launchAsync(
            juce::FileBrowserComponent::openMode
                | juce::FileBrowserComponent::canSelectFiles
                | juce::FileBrowserComponent::canSelectMultipleItems,
            [safeContent] (const juce::FileChooser& chooser)
            {
                if (safeContent == nullptr) return;
                for (const auto& file : chooser.getResults())
                {
                    if (file.getFullPathName().isEmpty()) continue;
                    const auto index = safeContent->addSnapshotRow();
                    if (!safeContent->importSnapshotFromFile(index, file))
                        safeContent->deleteSnapshotRow(index);
                }
            });
    }

    bool canExportSnapshots() const
    {
        for (size_t index = 0; index < specView.getSnapshotCount(); ++index)
            if (specView.hasSnapshotData(index)) return true;
        return false;
    }

    void refreshBulkExport() { bulkExportControl.setInteractionEnabled(canExportSnapshots()); }

    juce::String snapshotFileStem(size_t index) const
    {
        auto stem = juce::File::createLegalFileName(specView.getSnapshotName(index).trim());
        return stem.isNotEmpty() ? stem : "snapshot";
    }

    void beginBulkSnapshotExport()
    {
        if (!canExportSnapshots()) return;
        const auto directory = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
        snapshotFileChooser = std::make_unique<juce::FileChooser>("EXPORT ALL SNAPSHOTS", directory, juce::String());
        juce::Component::SafePointer<SnapshotsWindowContent> safeContent(this);
        snapshotFileChooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
            [safeContent](const juce::FileChooser& chooser)
            {
                if (safeContent == nullptr) return;
                const auto folder = chooser.getResult();
                if (!folder.isDirectory()) return;
                int failed = 0;
                for (size_t index = 0; index < safeContent->specView.getSnapshotCount(); ++index)
                {
                    if (!safeContent->specView.hasSnapshotData(index)) continue;
                    const auto file = folder.getNonexistentChildFile(
                        safeContent->snapshotFileStem(index), snapshotFileExtension, false);
                    if (!safeContent->exportSnapshotToFile(index, file)) ++failed;
                }
                if (failed != 0)
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "EXPORT ALL",
                        juce::String(failed) + " snapshot files could not be saved.");
            });
    }

    void beginSnapshotExport()
    {
        if (!hasSelection() || !specView.hasSnapshotData(selectedSnapshot)) return;
        const auto index = selectedSnapshot;
        const auto defaultFile = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
            .getChildFile(snapshotFileStem(index) + snapshotFileExtension);
        snapshotFileChooser = std::make_unique<juce::FileChooser>(
            "EXPORT ONE SNAPSHOT", defaultFile, snapshotFileWildcard);
        juce::Component::SafePointer<SnapshotsWindowContent> safeContent(this);
        snapshotFileChooser->launchAsync(
            juce::FileBrowserComponent::saveMode
                | juce::FileBrowserComponent::canSelectFiles
                | juce::FileBrowserComponent::warnAboutOverwriting,
            [safeContent, index] (const juce::FileChooser& chooser)
            {
                if (safeContent == nullptr) return;
                const auto file = chooser.getResult();
                if (file.getFullPathName().isNotEmpty())
                    safeContent->exportSnapshotToFile(index, file);
            });
    }

    void beginSnapshotImport()
    {
        if (!hasSelection()) return;
        const auto index = selectedSnapshot;
        const auto startDirectory = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
        snapshotFileChooser = std::make_unique<juce::FileChooser>(
            "IMPORT SNAPS", startDirectory, snapshotFileWildcard);
        juce::Component::SafePointer<SnapshotsWindowContent> safeContent(this);
        snapshotFileChooser->launchAsync(
            juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
            [safeContent, index] (const juce::FileChooser& chooser)
            {
                if (safeContent == nullptr) return;
                const auto file = chooser.getResult();
                if (file.getFullPathName().isNotEmpty())
                    safeContent->importSnapshotFromFile(index, file);
            });
    }

    bool exportSnapshotToFile(size_t index, const juce::File& requestedFile)
    {
        if (index >= specView.getSnapshotCount() || !specView.hasSnapshotData(index)) return false;
        const auto file = requestedFile.hasFileExtension("anasnapshot")
            ? requestedFile : requestedFile.withFileExtension(snapshotFileExtension);
        juce::MemoryOutputStream output;
        if (!output.writeInt(snapshotFileMagic)
            || !output.writeInt(snapshotFileVersion)
            || !output.writeString(specView.getSnapshotName(index))
            || !specView.writeSnapshot(index, output)) return false;
        return file.replaceWithData(output.getData(), output.getDataSize());
    }

    bool importSnapshotFromFile(size_t index, const juce::File& file)
    {
        if (index >= specView.getSnapshotCount()) return false;
        juce::FileInputStream input(file);
        if (input.failedToOpen() || input.readInt() != snapshotFileMagic) return false;
        if (input.readInt() != snapshotFileVersion) return false;
        auto importedName = input.readString().trim();
        if (importedName.length() > maximumSnapshotNameLength) return false;
        if (!specView.readSnapshot(index, input)) return false;
        if (importedName.isEmpty())
            importedName = "SNAPS " + juce::String(static_cast<int>(index + 1));
        specView.setSnapshotName(index, importedName);
        if (index < snapshotRows.size()) snapshotRows[index]->refresh();
        if (index == selectedSnapshot) actionsRow.syncFromSnapshot();
        refreshBulkExport();
        return true;
    }

    SpecView& specView;
    juce::Slider addSlider, bulkImportSlider, bulkExportSlider, deleteSlider, renameSlider;
    NumericValueBox addControl { addSlider };
    NumericValueBox bulkImportControl { bulkImportSlider };
    NumericValueBox bulkExportControl { bulkExportSlider };
    SnapshotRow actionsRow;
    NumericValueBox deleteControl { deleteSlider };
    NumericValueBox renameControl { renameSlider };
    std::vector<std::unique_ptr<SnapshotNameTile>> snapshotRows;
    size_t selectedSnapshot = invalidIndex;
    size_t dragPosition = invalidIndex;
    std::unique_ptr<juce::FileChooser> snapshotFileChooser;
};

class SettingsWindow final : public HostShortcutDocumentWindow
{
    class HeightEdge final : public juce::ResizableEdgeComponent
    {
    public:
        HeightEdge(SettingsWindow& windowIn, juce::ComponentBoundsConstrainer& constrainer, Edge edge)
            : juce::ResizableEdgeComponent(&windowIn, &constrainer, edge), window(windowIn)
        {
            setAlwaysOnTop(true);
            setMouseClickGrabsKeyboardFocus(false);
        }

        void paint(juce::Graphics&) override {}

        void mouseDown(const juce::MouseEvent& event) override
        {
            startHeight = window.getHeight();
            juce::ResizableEdgeComponent::mouseDown(event);
        }

        void mouseUp(const juce::MouseEvent& event) override
        {
            juce::ResizableEdgeComponent::mouseUp(event);
            if (window.getHeight() != startHeight && !window.content.dock.dockOnly())
                window.rememberExpandedHeight(window.getHeight());
        }

    private:
        SettingsWindow& window;
        int startHeight = 0;
    };

public:
    SettingsWindow(SettingsPanel& panel, SnapshotsWindowContent& snapshots, std::function<void()> closeCallbackIn)
        : HostShortcutDocumentWindow(ana::ui::square::panelBackground, Side::right),
          panelRef(panel),
          content(panel),
          closeCallback(std::move(closeCallbackIn))
    {
        setUsingNativeTitleBar(false);
        setTitleBarHeight(0);
        setDropShadowEnabled(false);
        setResizable(false, false);
        setConstrainer(&heightConstrainer);
        addChildComponent(topResize);
        addChildComponent(bottomResize);
        content.getProperties().set("topGapDragOnly", true);
        content.setSize(expandedWidth(), minimumEditorHeight);
        setContentNonOwned(&content, false);
        enableBackgroundDragging(content);
        content.onContentSizeChanged = [this] { fitToContent(); };
        panelRef.onTextEditingChanged = [this] (const bool isEditing)
        {
            setTextInputActive(isEditing);
        };
        content.dock.onModeChanged=[this] { applyDockMode(); };
        panelRef.onOpenSlots = [this]
        {
            expandForPage();
            content.showSlotsPopup();
        };
        panelRef.onOpenSnapshots = [this, &snapshots]
        {
            expandForPage();
            content.showSnapshotsPopup(snapshots, [&snapshots] { snapshots.dismissEditors(); });
        };
        panelRef.appendPageSearchResults = [this, &snapshots](auto& results) { content.addPageSearchResults(snapshots, results); };
        panelRef.onSearchResult = [this](ana::ui::SettingsSearch::Result result)
        {
            using Search = ana::ui::SettingsSearch;
            if (result.scrollTop) { panelRef.setScrollPosition(0); return; }
            if (result.target == nullptr) return;
            if (result.page == Search::Page::slots && panelRef.onOpenSlots) panelRef.onOpenSlots();
            if (result.page == Search::Page::snapshots && panelRef.onOpenSnapshots) panelRef.onOpenSnapshots();
            if (result.target != nullptr) content.revealSearchResult(*result.target);
        };
        applyDockMode();
        restoreAlwaysOnTop();
        initialiseDesktopPeer();
       #if JUCE_MAC
        searchShortcut = installAuxiliaryReturnShortcut(*this, [this] { return tryFocusSearch(); });
       #endif
    }

    void restoreAlwaysOnTop()
    {
        const bool pinned = panelRef.isAlwaysOnTopRequested();
        if (pinned != isAlwaysOnTop())
            setAuxiliaryAlwaysOnTop(pinned);
    }

    void applyDockMode()
    {
        panelRef.dismissParameterEditors();
        content.dismissChoicePrompt();
        setBackgroundDragSnappingEnabled(content.dock.dockOnly());
        if (content.dock.dockOnly()) content.dismissPage();
        fitToContent();
        content.resized();
    }

    ~SettingsWindow() override
    {
       #if JUCE_MAC
        removeAuxiliaryReturnShortcut(searchShortcut);
       #endif
        disableBackgroundDragging();
        panelRef.onTextEditingChanged = nullptr;
        panelRef.onOpenSlots = nullptr;
        panelRef.onOpenSnapshots = nullptr;
        panelRef.appendPageSearchResults = nullptr;
        panelRef.onSearchResult = nullptr;
        clearContentComponent();
        setConstrainer(nullptr);
    }

    void showFor(juce::Component& owner)
    {
        if (!initialPositionRestored)
        {
            initialPositionRestored = true;
            const auto& state = panelRef.getProcessor().getParameters().state;
            const auto dockOnly = content.dock.dockOnly();
            const auto* xKey = dockOnly ? "ana.settings.dock.x" : "ana.settings.expanded.x";
            const auto* yKey = dockOnly ? "ana.settings.dock.y" : "ana.settings.expanded.y";
            if (state.hasProperty(xKey) && state.hasProperty(yKey))
            {
                auto bounds = getBounds();
                bounds.setPosition(static_cast<int>(state.getProperty(xKey)),
                                   static_cast<int>(state.getProperty(yKey)));
                showAt(owner, bounds);
            }
            else
                showBeside(owner);
        }
        else
            showAt(owner, getBounds());
        rememberDockGeometry();
        scheduleDockMouseRegionSync();
    }

    void showAtScreensetBounds(juce::Component& owner, juce::Rectangle<int> bounds)
    {
        initialPositionRestored = true;
        if (!content.dock.dockOnly() && bounds.getHeight() > 0)
            rememberExpandedHeight(bounds.getHeight());
        setTopLeftPosition(bounds.getPosition());
        fitToContent();
        showAt(owner, getBounds());
        rememberDockGeometry();
        scheduleDockMouseRegionSync();
    }

    void moved() override { rememberDockGeometry(); }
    void resized() override
    {
        HostShortcutDocumentWindow::resized();
        auto bounds = getLocalBounds();
        topResize.setBounds(bounds.removeFromTop(2));
        bottomResize.setBounds(bounds.removeFromBottom(4));
        rememberDockGeometry();
    }

    void rememberDockGeometry()
    {
        if (!initialPositionRestored || !isVisible()) return;
        const auto bounds = getBounds();
        if (bounds.isEmpty()) return;
        auto& state = panelRef.getProcessor().getParameters().state;
        const auto put = [&state](const char* key, int value)
        {
            if (static_cast<int>(state.getProperty(key, -999999)) != value)
                state.setProperty(key, value, nullptr);
        };
        if (content.dock.dockOnly())
        {
            put("ana.settings.dock.x", bounds.getX());
            put("ana.settings.dock.y", bounds.getY());
        }
        else
        {
            put("ana.settings.expanded.x", bounds.getX());
            put("ana.settings.expanded.y", bounds.getY());
        }
    }

    void showAboutPage()
    {
        expandForPage();
        content.showAboutPage();
    }

    void dismissAboutPage() { content.dismissAboutPage(); }

    void showChoicePrompt(ParameterControl& control)
    {
        content.showChoicePrompt(control);
    }

    void refreshPinnedControlVisuals() { content.dock.refreshPinnedControlVisuals(); }

    void refreshFor(juce::Component& owner)
    {
        content.dismissChoicePrompt();
        showFor(owner);
        // Finish any deferred inline-editor focus restoration before raising
        // the updated settings once. Do not pin it above the main window.
        juce::Component::SafePointer<SettingsWindow> safeWindow(this);
        juce::MessageManager::callAsync([safeWindow]
        {
            if (safeWindow != nullptr && safeWindow->isVisible())
                safeWindow->toFront(false);
        });
    }

    void hideWindow()
    {
        panelRef.dismissParameterEditors();
        content.dismissChoicePrompt();
        content.dismissPage();
        hideAuxiliaryWindow();
    }

   #if !JUCE_MAC
    bool keyPressed(const juce::KeyPress& key) override
    {
        if (key == juce::KeyPress::returnKey && tryFocusSearch()) return true;
        return HostShortcutDocumentWindow::keyPressed(key);
    }
   #endif

    void closeButtonPressed() override
    {
        if (closeCallback)
            closeCallback();
        else
            hideWindow();
    }

private:
    bool tryFocusSearch()
    {
        if (juce::Component::getCurrentlyModalComponent() != nullptr
            || dynamic_cast<juce::TextEditor*>(juce::Component::getCurrentlyFocusedComponent()) != nullptr)
            return false;
        return panelRef.focusSearch();
    }

    int expandedWidth() const
    {
        using namespace ana::ui::square;
        return gridWidth(settingsColumns(panelRef.getProcessor().getParameters().state)) + 2 * spacing;
    }

    void rememberExpandedHeight(int height)
    {
        auto& state = panelRef.getProcessor().getParameters().state;
        if (static_cast<int>(state.getProperty(settingsHeightKey, 0)) != height)
            state.setProperty(settingsHeightKey, height, nullptr);
    }

    void fitToContent()
    {
        const auto expanded = !content.dock.dockOnly();
        topResize.setVisible(expanded);
        bottomResize.setVisible(expanded);
        if (expanded && (topResize.isMouseButtonDown() || bottomResize.isMouseButtonDown()))
            return;

        if (!expanded)
        {
            const auto size = content.dock.collapsedSize();
            heightConstrainer.setSizeLimits(size.x, size.y, size.x, size.y);
            if (getWidth() != size.x || getHeight() != size.y)
                setSize(size.x, size.y);
            return;
        }

        const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(getScreenBounds());
        const auto maximumHeight = display != nullptr
            ? juce::jlimit(1, maximumSettingsWindowHeight, static_cast<int>(display->userBounds.getHeight()))
            : maximumSettingsWindowHeight;
        const auto minimum = juce::jmin(minimumEditorHeight, maximumHeight);
        const auto width = expandedWidth();
        const auto& state = panelRef.getProcessor().getParameters().state;
        const auto preferredHeight = static_cast<int>(state.getProperty(settingsHeightKey, minimum));
        const auto height = juce::jlimit(minimum, maximumHeight, preferredHeight);
        heightConstrainer.setSizeLimits(width, minimum, width, maximumHeight);
        if (getWidth() != width || getHeight() != height)
            setSize(width, height);
    }

    void expandForPage()
    {
        if (!content.dock.dockOnly()) return;
        panelRef.getProcessor().getParameters().state.setProperty("ana.dock.only", false, nullptr);
        applyDockMode();
    }

    // REAPER restores screenset windows using native positioning, while JUCE
    // maintains its own peer / mouse hit-test geometry. After a project or a
    // screenset restore the dock can be drawn at the right coordinates but the
    // collapse/orientation buttons do not receive clicks until the user moves
    // the window. Perform the same native position notification that a drag
    // performs, then refresh the child hit-test rectangles. The delayed pass
    // covers REAPER positioning the HWND after our screenset callback returns.
    void syncDockMouseRegions()
    {
        if (!isVisible() || getPeer() == nullptr)
            return;
        // Works for the expanded dock too. Don't move the native window to
        // the same point: on macOS this is not a hit-test repair and may cause
        // extra window-server work during screenset restores.
       #if JUCE_MAC
        enableAuxiliaryMouseMoveEvents(*this);
       #endif
        content.resized();
        content.dock.resized();
        content.dock.repaint();
        if (ana::ui::hiddenValueDrags == 0)
            juce::Desktop::getInstance().getMainMouseSource().forceMouseCursorUpdate();
    }

    void scheduleDockMouseRegionSync()
    {
        const auto generation = ++dockMouseSyncGeneration;
        juce::Component::SafePointer<SettingsWindow> safe(this);
        const auto sync = [safe, generation]
        {
            if (safe != nullptr && safe->dockMouseSyncGeneration == generation)
                safe->syncDockMouseRegions();
        };
        juce::MessageManager::callAsync(sync);
        juce::Timer::callAfterDelay(120, sync);
    }

    SettingsPanel& panelRef;
    SettingsWindowContent content;
    juce::ComponentBoundsConstrainer heightConstrainer;
    HeightEdge topResize { *this, heightConstrainer, juce::ResizableEdgeComponent::topEdge };
    HeightEdge bottomResize { *this, heightConstrainer, juce::ResizableEdgeComponent::bottomEdge };
    std::function<void()> closeCallback;
   #if JUCE_MAC
    void* searchShortcut = nullptr;
   #endif
    bool initialPositionRestored = false;
    unsigned int dockMouseSyncGeneration = 0;
};

namespace
{
// Prevent duplicated FX instances from registering the same screenset identifier.
std::set<std::string> registeredAnaDockIds;
}

PluginEditor::PluginEditor(PluginProcessor& processorRef)
    : AudioProcessorEditor(&processorRef)
    , AudioProcessorEditorARAExtension(&processorRef)
    , audioProcessor(processorRef),
      scopDisplay(processorRef),
      settingsComponent(processorRef),
      specDisplay(processorRef),
      corrDisplay(processorRef),
      lvlsDisplay(processorRef)
{
    if (auto* view = getARAEditorView<ana::offline::EditorView>())
        view->attachStateProcessor(audioProcessor);
    displayedStateRevision = audioProcessor.getStateRevision();
    squareResizeMode = static_cast<bool>(audioProcessor.getParameters().state.getProperty("ui.square-resize", false));
    getProperties().set("emptyEditorBackground",true);
    setName("editor");
#if JUCE_MAC
    squareResizeKeyboardMonitor = editor_window_resize::installSquareResizeShortcut(*this, [this] { toggleSquareResizeMode(); });
#endif
    for (auto* component : std::array<juce::Component*, 4> { &scopDisplay, &specDisplay, &corrDisplay, &lvlsDisplay })
        addAndMakeVisible(*component);

    updateButton.onClick = [this] { if(!udDragMoved) showAnalyzerSettings(!showingAnalyzerSettings); };
    updateButton.addMouseListener(this,false);
    aboutButton.setSquareRailVisible(true);
    aboutButton.setTooltip("ABOUT");
    updateButton.setTooltip("SETTINGS / UPDATE STATUS");
    updateButton.getProperties().set("controlHelp", "UD. Opens or closes settings and shows offline update progress. Drag to move the window.");
    updateButton.setSlotIndicatorVisible(false);
    updateButton.setTextHorizontalInset(2);
    updateButton.setComponentID("update-settings");
    aboutButton.addMouseListener(this, false);
    aboutButton.onClick = [this]
    {
        if (settingsWindow != nullptr && (animationOverlay == nullptr || !animationOverlay->isVisible()))
            settingsWindow->showAboutPage();
    };
    addChildComponent(updateButton);
    updateButton.setVisible(true);

    // Two independent buttons in the UD row, styled exactly like UD.
    for (auto* button : { &readoutCopyButton, &readoutPasteButton })
    {
        button->setSlotIndicatorVisible(false);
        button->setTextHorizontalInset(2);
        button->setMouseClickGrabsKeyboardFocus(false);
        addChildComponent(*button);
    }
    readoutCopyButton.setTooltip("COPY READOUT SELECTION");
    readoutPasteButton.setTooltip("PASTE INTO READOUT");
    readoutCopyButton.onClick = [this] { performReadoutClipboardAction(false); };
    readoutPasteButton.onClick = [this] { performReadoutClipboardAction(true); };

    // Both inline labels (SCOP) and compact numeric readouts (SPEC/MAP,
    // CORR) use the same UD-row clipboard controls. Pure display-only cursor
    // labels are deliberately left non-editable.
    const auto configureReadout = [this](auto& control)
    {
        control.closeOnOutsideClick = true;
        control.onReadoutClipboardRequested = [this](CopyPasteTextEditor& editor)
        {
            showReadoutClipboard(editor);
            return true;
        };
        control.onAllowReadoutClipboardMouse = [this](const juce::Component* target)
        {
            return target == &readoutCopyButton || target == &readoutPasteButton
                || (target != nullptr && (readoutCopyButton.isParentOf(target)
                                        || readoutPasteButton.isParentOf(target)));
        };
        control.onReadoutEditorClosed = [this] { hideReadoutClipboard(); };
    };
    const auto configureReadouts = [&](auto&& visit, juce::Component& parent) -> void
    {
        if (auto* label = dynamic_cast<EllipsisLabel*>(&parent))
        {
            if (label->isEditable()) configureReadout(*label);
        }
        else if (auto* parameter = dynamic_cast<ParameterControl*>(&parent))
        {
            auto& box = parameter->getValueBox();
            if (!box.isSquare()) configureReadout(box);
        }
        for (auto* child : parent.getChildren())
            visit(visit, *child);
    };
    for (auto* view : std::array<juce::Component*, 4> { &scopDisplay, &specDisplay, &corrDisplay, &lvlsDisplay })
        configureReadouts(configureReadouts, *view);

    refreshButton.onClick = [this]
    {
        audioProcessor.requestOfflineRefresh();
        refreshOfflineSelectionButtons();
        updateButton.setButtonText("00");
    };

    locationButton.onClick = [this]
    {
        if (!audioProcessor.isOfflineMode()) return;
        auto* parameter=audioProcessor.getParameters().getParameter(PluginProcessor::offlineMonitorParameterId);
        parameter->beginChangeGesture();
        audioProcessor.setOfflineMonitorLocation(! audioProcessor.isOfflineMonitorLocation());
        parameter->endChangeGesture();
        refreshOfflineSelectionButtons();
        resized();
        scopDisplay.refreshWaveform();
    };
    locationButton.setClickingTogglesState(true);
    keepSecondTakeButton.setClickingTogglesState(true);
    locationButton.getProperties().set("oscParameterId",PluginProcessor::offlineMonitorParameterId);
    keepSecondTakeButton.getProperties().set("oscParameterId",PluginProcessor::offlineKeepSecondTakeParameterId);
    refreshButton.setSquareRailVisible(true);
    refreshButton.getProperties().set("oscParameterId",PluginProcessor::offlineRefreshParameterId);
    locationButton.setInteractionEnabled(false);
    keepSecondTakeButton.setInteractionEnabled(false);
    refreshButton.setInteractionEnabled(false);
    settingsComponent.attachMainControl(locationButton, 0);
    settingsComponent.attachMainControl(keepSecondTakeButton, 1);
    settingsComponent.attachMainControl(refreshButton, 2);
    settingsComponent.attachMainControl(aboutButton, 3, false);
    snapshotsContent = std::make_unique<SnapshotsWindowContent>(specDisplay);
    settingsComponent.setSnapshotDockControls(snapshotsContent->dockableControls());
    snapshotsContent->onTextEditingChanged = [this](bool editing)
    {
        if (settingsComponent.onTextEditingChanged)
            settingsComponent.onTextEditingChanged(editing);
    };
    animationSettingsPanel=std::make_unique<AnimationSettingsPanel>(audioProcessor.getParameters());
    animationSettingsPanel->setName("unit.animation");
    animationSettingsPanel->onTextEditingChanged=[this](bool editing) { if (settingsComponent.onTextEditingChanged) settingsComponent.onTextEditingChanged(editing); };
    settingsComponent.attachAnimationContent(*animationSettingsPanel);
    settingsComponent.onAlwaysOnTopChanged = [this] { updateAlwaysOnTop(); };
    settingsComponent.onTakeChanged = [this] { scopDisplay.refreshWaveform(); };
    keepSecondTakeButton.onClick = [this]
    {
        if (!audioProcessor.isOfflineMode()) return;
        auto* parameter=audioProcessor.getParameters().getParameter(PluginProcessor::offlineKeepSecondTakeParameterId);
        parameter->beginChangeGesture();
        audioProcessor.setOfflineKeepSecondTake(! audioProcessor.isOfflineKeepSecondTake());
        parameter->endChangeGesture();
        refreshOfflineSelectionButtons();
    };



    settingsComponent.onDisplaySettingsChanged = [this]
    {
        scopDisplay.refreshDisplaySettings();
        // Horizontal controls change how much height each SCOP band needs.
        // Recalculate the host resize constraint as soon as a setting changes.
        if (activePage == ana::AnalyzerPage::scop)
        {
            updateResizeLimits();
            const auto minimum = minimumHeightForCurrentPage();
            if (getHeight() < minimum)
                setSize(getWidth(), minimum);
        }
        specDisplay.resized();
        specDisplay.repaint();
        corrDisplay.resized();
        corrDisplay.repaint();
        lvlsDisplay.resized();
        if (settingsWindow != nullptr) settingsWindow->refreshPinnedControlVisuals();
    };
    settingsComponent.onScopBandLayoutChanged = [this]
    {
        scopDisplay.refreshBandLayout();
        updateResizeLimits();
        const auto minHeight = minimumHeightForCurrentPage();
        if (getHeight() < minHeight)
            setSize(getWidth(), minHeight);
    };
    settingsComponent.onScopLinkedNormalizeChanged = [this](bool enabled)
    { scopDisplay.setLinkedNormalization(enabled); };
    settingsComponent.onScopSlopeChanged = [this]
    {
        if (audioProcessor.isOfflineMode())
            scopDisplay.refreshWaveform();
    };
    settingsComponent.onLvlsPartsLayoutChanged = [this] { lvlsDisplay.resized(); };
    settingsComponent.onAnalysisModeChanged = [this]
    {
        timerCallback();
        if (settingsWindow != nullptr) settingsWindow->refreshPinnedControlVisuals();
    };
    settingsComponent.onDisplaySelected = [safeEditor = juce::Component::SafePointer<PluginEditor>(this)] (int index)
    {
        if (safeEditor == nullptr) return;
        auto& editor = *safeEditor;
        if (index == 0 || index == 1)
        {
            editor.audioProcessor.setSpecMapView(index == 1);
            editor.showAnalyzerPage(ana::AnalyzerPage::spec, editor.showingAnalyzerSettings);
            editor.specDisplay.refreshMode();
        }
        else if (index == 2)
        {
            editor.showAnalyzerPage(ana::AnalyzerPage::corr, editor.showingAnalyzerSettings);
            editor.corrDisplay.refreshMode();
        }
        else if (index == 3)
            editor.showAnalyzerPage(ana::AnalyzerPage::lvls, editor.showingAnalyzerSettings);
        else if (index == 4)
            editor.showAnalyzerPage(ana::AnalyzerPage::scop, editor.showingAnalyzerSettings);
        editor.settingsComponent.refreshExternalState();
        editor.repaint();
    };
    settingsComponent.onChoiceRequested = [this] (ParameterControl& control)
    {
        if (settingsWindow != nullptr)
            settingsWindow->showChoicePrompt(control);
    };

    settingsComponent.onFreezeChanged = [this](bool frozen)
    {
        if (audioProcessor.isOfflineMode()) return;

        switch (activePage)
        {
            case ana::AnalyzerPage::spec: audioProcessor.getSpecProcessor().setFrozen(frozen); break;
            case ana::AnalyzerPage::corr: audioProcessor.getCorrProcessor().setFrozen(frozen); break;
            case ana::AnalyzerPage::lvls: audioProcessor.setLvlsFrozen(frozen); break;
            case ana::AnalyzerPage::scop: scopDisplay.setFrozen(frozen); break;
        }
    };

    showAnalyzerPage(audioProcessor.getAnalyzerPageState(),
                     false);


    timerCallback();
    startTimerHz(15);
    editorSizeConstrainer = std::make_unique<EditorSizeConstrainer>();
    setConstrainer(editorSizeConstrainer.get());
    setResizable(true, false);
    leftEdgeResizer = std::make_unique<InvisibleResizableEdgeComponent>(
        this, juce::ResizableEdgeComponent::leftEdge);
    topEdgeResizer = std::make_unique<InvisibleResizableEdgeComponent>(
        this, juce::ResizableEdgeComponent::topEdge);
    rightEdgeResizer = std::make_unique<InvisibleResizableEdgeComponent>(
        this, juce::ResizableEdgeComponent::rightEdge);
    bottomEdgeResizer = std::make_unique<InvisibleResizableEdgeComponent>(
        this, juce::ResizableEdgeComponent::bottomEdge);
    leftEdgeResizer->setAlwaysOnTop(true);
    topEdgeResizer->setAlwaysOnTop(true);
    rightEdgeResizer->setAlwaysOnTop(true);
    bottomEdgeResizer->setAlwaysOnTop(true);
    cornerResizer = std::make_unique<InvisibleResizableCornerComponent>(this);
    cornerResizer->setAlwaysOnTop(true);
    addAndMakeVisible(*cornerResizer);
    addAndMakeVisible(*leftEdgeResizer);
    addAndMakeVisible(*topEdgeResizer);
    addAndMakeVisible(*rightEdgeResizer);
    addAndMakeVisible(*bottomEdgeResizer);
    const auto minimumWidth = minimumEditorWidth();
    updateResizeLimits();
    const auto savedSize = audioProcessor.getLastEditorSize();
    setSize(juce::jlimit(minimumWidth, getConstrainer()->getMaximumWidth(),
                         savedSize.x > 0 ? savedSize.x : minimumWidth),
            juce::jlimit(minimumHeightForCurrentPage(), getConstrainer()->getMaximumHeight(),
                         savedSize.y > 0 ? savedSize.y : defaultEditorHeight));
    dockScreensetInitializationComplete = true;
    registerDockScreenset();
    if (bool(audioProcessor.getParameters().state.getProperty(settingsVisibilityKey, false)))
        showAnalyzerSettings(true);
}

PluginEditor::~PluginEditor()
{
    // Disconnect all main-view callbacks before their owner is destroyed.
    const auto detachReadout = [](auto& control)
    {
        control.onReadoutClipboardRequested = {};
        control.onAllowReadoutClipboardMouse = {};
        control.onReadoutEditorClosed = {};
    };
    const auto detachReadouts = [&](auto&& visit, juce::Component& parent) -> void
    {
        if (auto* label = dynamic_cast<EllipsisLabel*>(&parent))
            detachReadout(*label);
        else if (auto* parameter = dynamic_cast<ParameterControl*>(&parent))
            detachReadout(parameter->getValueBox());
        for (auto* child : parent.getChildren())
            visit(visit, *child);
    };
    for (auto* view : std::array<juce::Component*, 4> { &scopDisplay, &specDisplay, &corrDisplay, &lvlsDisplay })
        detachReadouts(detachReadouts, *view);
    readoutClipboardEditor = nullptr;
    readoutCopyButton.setVisible(false);
    readoutPasteButton.setVisible(false);
    stopTimer();
    if (auto* view = getARAEditorView<ana::offline::EditorView>())
        view->detachStateProcessor();
    unregisterDockScreenset();
#if JUCE_MAC
    editor_window_resize::removeSquareResizeShortcut(squareResizeKeyboardMonitor);
#endif
    snapshotsContent->onTextEditingChanged = nullptr;
    settingsWindow.reset();
    settingsComponent.setSnapshotDockControls({});
    snapshotsContent.reset();
    animationSettingsPanel->onTextEditingChanged=nullptr;
    settingsComponent.detachAnimationContent();
    animationSettingsPanel.reset();
    animationOverlay.reset();
    animationBackdrop.reset();
    updateButton.removeMouseListener(this);
    aboutButton.removeMouseListener(this);
    setConstrainer(nullptr);
    if (displayedStateRevision == audioProcessor.getStateRevision() && getWidth() > 0 && getHeight() > 0)
        audioProcessor.setLastEditorSize(getWidth(), getHeight());
}

void PluginEditor::registerDockScreenset()
{
    auto& state = audioProcessor.getParameters().state;
    auto id = state.getProperty("ana.settings.dock.screensetId").toString();
    std::string key = "ANA_DOCK_" + id.toStdString();
    if (dockScreensetRegistered)
    {
        if (dockScreensetId == key)
            return;
        unregisterDockScreenset();
    }
    if (id.isEmpty() || registeredAnaDockIds.contains(key))
    {
        id = juce::Uuid().toString().removeCharacters("-{}");
        key = "ANA_DOCK_" + id.toStdString();
        state.setProperty("ana.settings.dock.screensetId", id, nullptr);
    }

    dockScreensetId = std::move(key);
    dockScreensetRegistered = audioProcessor.registerDockScreenset(
        dockScreensetId.c_str(), &PluginEditor::dockScreensetCallback, this);
    if (dockScreensetRegistered)
        registeredAnaDockIds.insert(dockScreensetId);
}

void PluginEditor::unregisterDockScreenset()
{
    if (!dockScreensetRegistered)
        return;
    audioProcessor.unregisterDockScreenset(this);
    registeredAnaDockIds.erase(dockScreensetId);
    dockScreensetRegistered = false;
}

std::intptr_t PluginEditor::dockScreensetCallback(int action, const char*,
                                                  void* context, void* data, int size)
{
    if (context == nullptr)
        return 0;
    return static_cast<PluginEditor*>(context)->handleDockScreenset(action, data, size);
}

std::intptr_t PluginEditor::handleDockScreenset(int action, void* data, int size)
{
    // Actions defined by REAPER's reaper_plugin.h (screensetNewCallbackFunc).
    constexpr int getWindow = 0;
    constexpr int isDocked = 1;
    constexpr int saveState = 0x101;
    constexpr int loadState = 0x100;
    constexpr int wantSize = 0x102;
    if (action == wantSize)
        return 256;
    if (action == isDocked)
        return 0; // Floating JUCE window, not a REAPER docker tab.
    if (action == getWindow)
        return settingsWindow != nullptr && settingsWindow->isVisible()
            && settingsWindow->getPeer() != nullptr
            ? reinterpret_cast<std::intptr_t>(settingsWindow->getPeer()->getNativeHandle()) : 0;

    if (action == saveState)
    {
        const auto& state = audioProcessor.getParameters().state;
        const bool visible = showingAnalyzerSettings && settingsWindow != nullptr
            && settingsWindow->isVisible();
        const bool dockOnly = bool(state.getProperty("ana.dock.only", false));
        const bool vertical = bool(state.getProperty("ana.dock.vertical", false));
        const auto bounds = settingsWindow != nullptr ? settingsWindow->getBounds()
            : juce::Rectangle<int>(int(state.getProperty("ana.settings.dock.x", 0)),
                                   int(state.getProperty("ana.settings.dock.y", 0)), 0, 0);
        char output[160] {};
        const auto count = std::snprintf(output, sizeof(output), "1|%d|%d|%d|%d|%d|%d|%d",
            int(visible), int(dockOnly), int(vertical),
            bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight());
        if (data == nullptr || size < 1 || count < 0 || count >= size)
            return 0;
        std::memcpy(data, output, static_cast<size_t>(count) + 1);
        return count + 1;
    }
    if (action == loadState)
    {
        // REAPER may request this during a screenset change. Do not mutate
        // the editor hierarchy from inside the host callback.
        juce::String serialized;
        if (data != nullptr && size > 0)
        {
            const auto* bytes = static_cast<const char*>(data);
            int len = 0;
            while (len < size && bytes[len] != '\0') ++len;
            serialized = juce::String::fromUTF8(bytes, len);
        }
        juce::Component::SafePointer<PluginEditor> safeEditor(this);
        juce::MessageManager::callAsync([safeEditor, serialized]
        {
            if (safeEditor != nullptr)
                safeEditor->loadDockScreensetState(serialized);
        });
    }
    return 0;
}

void PluginEditor::loadDockScreensetState(juce::String serialized)
{
    if (serialized.isEmpty())
        return;
    const auto fields = juce::StringArray::fromTokens(serialized, "|", "");
    if (fields.size() != 8 || fields[0] != "1")
        return;
    const bool visible = fields[1].getIntValue() != 0;
    if (!visible)
    {
        showAnalyzerSettings(false);
        return;
    }

    auto& state = audioProcessor.getParameters().state;
    state.setProperty("ana.dock.only", fields[2].getIntValue() != 0, nullptr);
    state.setProperty("ana.dock.vertical", fields[3].getIntValue() != 0, nullptr);
    showAnalyzerSettings(true);
    if (settingsWindow == nullptr)
        return;
    settingsWindow->applyDockMode();
    const auto savedBounds = juce::Rectangle<int>(fields[4].getIntValue(), fields[5].getIntValue(),
                                                  fields[6].getIntValue(), fields[7].getIntValue());
    settingsWindow->showAtScreensetBounds(*this, savedBounds);
}

void PluginEditor::showAnalyzerSettings(const bool shouldShowSettings)
{
    auto& state = audioProcessor.getParameters().state;
    if (bool(state.getProperty(settingsVisibilityKey, false)) != shouldShowSettings)
        state.setProperty(settingsVisibilityKey, shouldShowSettings, nullptr);
    if (shouldShowSettings && settingsWindow == nullptr)
    {
        settingsWindow = std::make_unique<SettingsWindow>(
            settingsComponent, *snapshotsContent, [this] { showAnalyzerSettings(false); });
    }

    showAnalyzerPage(activePage, shouldShowSettings);
}

void PluginEditor::showAnalyzerPage(const ana::AnalyzerPage page,
                                               const bool shouldShowSettings)
{
    if (page != activePage && readoutCopyButton.isVisible())
        hideReadoutClipboard();
    const auto previousPage = activePage;
    activePage = page;
    audioProcessor.setAnalyzerPageState(page);
    // Switching DISPLAY must never force the host window taller. Keep the
    // compact constraint until the user starts resizing vertically.
    if (previousPage != page)
    {
        deferOfflineScopMinimum = page == ana::AnalyzerPage::scop
            && audioProcessor.isOfflineMode() && getConstrainer() != nullptr
            && getHeight() > 0 && getHeight() < requiredHeightForCurrentPage();
        heightAtScopSwitch = getHeight();
    }
    showingAnalyzerSettings = shouldShowSettings;
    updateButton.setEnabled(true);
    updateButton.setToggleState(showingAnalyzerSettings, juce::dontSendNotification);
    scopDisplay.setVisible(page == ana::AnalyzerPage::scop);
    specDisplay.setVisible(page == ana::AnalyzerPage::spec);
    corrDisplay.setVisible(page == ana::AnalyzerPage::corr);
    lvlsDisplay.setVisible(page == ana::AnalyzerPage::lvls);
    const auto settingsContextChanged = settingsComponent.setAnalyzerContext(
        page, getActiveSettingsViewMode());
    if (settingsWindow != nullptr)
    {
        if (showingAnalyzerSettings)
        {
            if (settingsContextChanged)
                settingsWindow->refreshFor(*this);
            else
                settingsWindow->showFor(*this);
        }
        else
            settingsWindow->hideWindow();
    }

    if (getConstrainer() != nullptr)
    {
        updateResizeLimits();
        const auto minHeight = minimumHeightForCurrentPage();
        if (getHeight() < minHeight)
            setSize(getWidth(), minHeight);
    }
    resized();
    repaint();
}

juce::String PluginEditor::getActiveSettingsViewMode() const
{
    if (activePage == ana::AnalyzerPage::spec)
        return specDisplay.getSettingsViewModeName();
    if (activePage == ana::AnalyzerPage::corr)
        return corrDisplay.getSettingsViewModeName();
    return {};
}

void PluginEditor::showAnimation(const bool active)
{
    if (! active && (automaticPauseAnimation || animationPausedSince >= 0.0))
    {
        pauseAnimationDismissed = true;
        automaticPauseAnimation = false;
    }
    if (active) ensureAnimationComponents();
    if (audioProcessor.isScreensaverEnabled() != active)
        if (auto* parameter = audioProcessor.getParameters().getParameter(PluginProcessor::screensaverParameterId))
        {
            parameter->beginChangeGesture();
            parameter->setValueNotifyingHost(active ? 1.0f : 0.0f);
            parameter->endChangeGesture();
        }
    if (animationOverlay != nullptr)
    {
        if (active)
        {
            animationBackdrop->setBounds(getLocalBounds().reduced(2));
            animationBackdrop->setVisible(true);
            animationBackdrop->toFront(false);
            // Paint the software backing before GL replaces the overlay's
            // normal paint with an initially empty CachedComponentImage.
            if (auto* peer = getPeer()) peer->performAnyPendingRepaintsNow();
        }
        animationOverlay->setBounds(getLocalBounds().reduced(2));
        animationOverlay->setActive(active);
        if (active)
        {
            if (settingsWindow != nullptr) settingsWindow->dismissAboutPage();
            animationOverlay->toFront(false);
            updateButton.toFront(false);
        }
        else
        {
            animationBackdrop->setVisible(false);
            repaint();
            if (auto* peer = getPeer()) peer->performAnyPendingRepaintsNow();
        }
    }
}

void PluginEditor::ensureAnimationComponents()
{
    if (animationOverlay == nullptr)
    {
        animationBackdrop = std::make_unique<AnimationBackdrop>();
        addChildComponent(*animationBackdrop);
        animationOverlay = std::make_unique<AnimationOverlay>(audioProcessor.getParameters(), animationSettings);
        animationOverlay->onSettingsRequested = [this] { showAnimationSettings(); };
        animationOverlay->onClose = [this] { showAnimation(false); };
        addChildComponent(*animationOverlay);
    }
}

void PluginEditor::showAnimationSettings()
{
    showAnalyzerSettings(true);
    audioProcessor.getParameters().state.setProperty("ana.dock.only",false,nullptr);
    if (settingsWindow!=nullptr) settingsWindow->applyDockMode();
    settingsComponent.openAnimationBlock();
}

void PluginEditor::updateAlwaysOnTop()
{
    mainWindowPin.update(*this, settingsComponent.isAlwaysOnTopRequested());
    if (settingsWindow != nullptr)
        settingsWindow->restoreAlwaysOnTop();
}

void PluginEditor::syncDisplayedEditorSize()
{
    // A host can display the editor's native view fitted into an FX window of a
    // different aspect (for example while the window is being resized), which
    // stretches the drawn UI. A uniform host UI scale is deliberate and is
    // preserved; only a stretched view is corrected by adopting the size the
    // host is really showing.
    auto* peer = getPeer();
    if (peer == nullptr || ! isShowing()
        || juce::Desktop::getInstance().getMainMouseSource().isDragging())
        return;

    window_geometry::resetViewContentsScale(*this);

    const auto peerBounds = peer->getBounds();
    auto displayed = juce::Point<int>(peerBounds.getWidth(), peerBounds.getHeight());
    if (displayed.getX() <= 0 || displayed.getY() <= 0)
        return;

    // The host window's content is the size the user really sees: when it is
    // smaller than our view, the host is fitting the editor into it.
    if (const auto content = window_geometry::getHostContentSize(*this);
        content.getX() > 0 && content.getY() > 0
        && content.getX() <= displayed.getX()
        && content.getY() <= displayed.getY())
        displayed = content;

    const auto scaleX = static_cast<double>(displayed.getX()) / juce::jmax(1, getWidth());
    const auto scaleY = static_cast<double>(displayed.getY()) / juce::jmax(1, getHeight());
    if (scaleX >= 1.0 && scaleY >= 1.0)
        return;

    if (juce::jmax(scaleX, scaleY) / juce::jmin(scaleX, scaleY) < 1.1)
        return;

    // Wait until the host has stopped resizing before adopting its size.
    if (displayed != lastDisplayedEditorSize)
    {
        lastDisplayedEditorSize = displayed;
        return;
    }

    setSize(displayed.getX(), displayed.getY());
    repaint();
}


void PluginEditor::timerCallback()
{
    refreshReadoutClipboardState();
    controlHelp.update(*this, bool(audioProcessor.getParameters().state.getProperty(
        ana::ui::controlHelpEnabledProperty, false)));
    if (auto* view = getARAEditorView<ana::offline::EditorView>())
        view->synchroniseClipState();
    if (dockScreensetInitializationComplete)
        registerDockScreenset();
    const auto stateChanged = displayedStateRevision != audioProcessor.getStateRevision();
    if (stateChanged)
    {
        restoreProcessorState();
        const bool settingsVisible = bool(audioProcessor.getParameters().state.getProperty(settingsVisibilityKey, false));
        if (settingsVisible && settingsWindow != nullptr)
            settingsWindow->applyDockMode();
        if (settingsVisible != showingAnalyzerSettings)
            showAnalyzerSettings(settingsVisible);
    }
    else syncDisplayedEditorSize();
    updateAlwaysOnTop();
    loadAnimationSettings(*animationSettings, audioProcessor.getParameters());
    const auto animationActive = audioProcessor.isScreensaverEnabled();
    if (automaticPauseAnimation && !animationActive)
    {
        automaticPauseAnimation = false;
        pauseAnimationDismissed = true;
    }
    const auto pauseMode = animationSettings->playOnPause.load();
    const auto transport = audioProcessor.getHostTransportState();
    const auto paused = pauseMode && transport == 0;
    if (paused)
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        if (animationPausedSince < 0.0) animationPausedSince = now;
        if (!pauseAnimationDismissed && !animationActive
            && now - animationPausedSince >= animationSettings->pauseDelayMs.load())
        {
            showAnimation(true);
            automaticPauseAnimation = true;
        }
    }
    else
    {
        animationPausedSince = -1.0;
        if (automaticPauseAnimation || (pauseMode && transport == 1 && animationActive))
            showAnimation(false);
        automaticPauseAnimation = false;
        pauseAnimationDismissed = false;
    }
    const auto shouldShowAnimation = audioProcessor.isScreensaverEnabled();
    if (shouldShowAnimation != (animationOverlay != nullptr && animationOverlay->isVisible()))
        showAnimation(shouldShowAnimation);
    const auto offline = audioProcessor.isOfflineMode();
    const auto modeAvailable = audioProcessor.isOfflineAvailable();
    if (displayedOffline != offline || displayedModeAvailable != modeAvailable)
    {
        if (displayedOffline && ! offline)
            audioProcessor.cancelOfflineAnalysis();
        displayedOffline = offline;
        displayedModeAvailable = modeAvailable;
        specDisplay.refreshMode();
        corrDisplay.refreshMode();
        scopDisplay.refreshMode();
        settingsComponent.refreshExternalState();
        settingsComponent.resized();
        lvlsDisplay.resized();
        resized();
        repaint();
    }
    if (offline || showingAnalyzerSettings)
    {
        refreshOfflineSelectionButtons();
        refreshButton.setToggleState(false, juce::dontSendNotification);
    }
    if (offline) refreshOfflineUpdateStatus();
    else updateButton.setButtonText("UD");
    // In realtime the offline action controls remain disabled. Polling their
    // source/track state every 66 ms takes the offline-selection mutex on the
    // GUI thread while the analysis worker may be updating it. Only refresh
    // continuously when offline actually needs the live track information.
    if (offline || stateChanged || !offlineActionControlsInitialized)
    {
        refreshOfflineActionControls();
        offlineActionControlsInitialized = true;
    }

    const auto restoredPage = audioProcessor.getAnalyzerPageState();
    if (restoredPage != activePage)
        showAnalyzerPage(restoredPage, showingAnalyzerSettings);
    if (auto* bounds = getConstrainer())
    {
        const auto minimum = minimumHeightForCurrentPage();
        if (bounds->getMinimumHeight() != minimum)
        {
            updateResizeLimits();
            if (getHeight() < minimum)
                setSize(getWidth(), minimum);
        }
    }

    if (settingsComponent.setAnalyzerContext(activePage, getActiveSettingsViewMode())
        && showingAnalyzerSettings && settingsWindow != nullptr)
        settingsWindow->refreshFor(*this);
    const auto frozen = [this]
    {
        switch (activePage)
        {
            case ana::AnalyzerPage::spec: return audioProcessor.getSpecProcessor().isFrozen();
            case ana::AnalyzerPage::corr: return audioProcessor.getCorrProcessor().isFrozen();
            case ana::AnalyzerPage::lvls: return audioProcessor.getLvlsProcessor().isFrozen();
            case ana::AnalyzerPage::scop: return scopDisplay.isFrozen();
        }
        return false;
    }();
    settingsComponent.setActionStates(frozen, audioProcessor.isScopFullSourceView(),
                                      !audioProcessor.isOfflineMode(), audioProcessor.getScopSingleViewBand() < 0);

    if (editorSizeSavePending
        && juce::Time::getMillisecondCounterHiRes() >= editorSizeSaveDeadlineMilliseconds)
    {
        audioProcessor.setLastEditorSize(pendingEditorSize.x, pendingEditorSize.y);
        editorSizeSavePending = false;
    }
}

void PluginEditor::refreshOfflineSelectionButtons()
{
    const auto choices = audioProcessor.getSourceChoices();
    const auto takeEnabled = audioProcessor.isOfflineMode() && audioProcessor.isOfflineSourceAvailable()
        && !audioProcessor.isOfflineMonitorLocation();
    const auto hasTake = [&choices, takeEnabled](int number)
    {
        return takeEnabled && std::any_of(choices.begin(), choices.end(), [number](const auto& choice)
        {
            return choice.takeNumber == number;
        });
    };
    settingsComponent.setTakeChoices(hasTake(1), hasTake(2), audioProcessor.getSelectedOfflineTakeNumber());
    refreshOfflineActionControls();
}



bool PluginEditor::keyPressed(const juce::KeyPress& key)
{
    const auto modifiers = key.getModifiers();
    if ((key.isKeyCode('R') || key.isKeyCode('r'))
        && modifiers.isCtrlDown() && modifiers.isAltDown() && modifiers.isShiftDown()
       #if JUCE_MAC
        && !modifiers.isCommandDown()
       #endif
    )
    {
        toggleSquareResizeMode();
        return true;
    }
    return juce::AudioProcessorEditor::keyPressed(key);
}

void PluginEditor::refreshReadoutClipboardState()
{
    if (!readoutCopyButton.isVisible() && !readoutPasteButton.isVisible())
        return;

    auto* editor = readoutClipboardEditor.getComponent();
    if (editor == nullptr)
    {
        hideReadoutClipboard();
        return;
    }

    // Selection may change via the keyboard or pointer while CP/PST are open.
    // Do not rely on the selection captured on the initial right click.
    readoutClipboardSelection = editor->getHighlightedRegion();
    readoutCopyButton.setInteractionEnabled(!readoutClipboardSelection.isEmpty());
    readoutPasteButton.setInteractionEnabled(!editor->isReadOnly());
}

void PluginEditor::showReadoutClipboard(CopyPasteTextEditor& editor)
{
    // A second right click on the same editor closes the inline menu.
    if (readoutCopyButton.isVisible() && readoutClipboardEditor == &editor)
    {
        hideReadoutClipboard();
        editor.grabKeyboardFocus();
        return;
    }

    readoutClipboardEditor = &editor;
    readoutCopyButton.setVisible(true);
    readoutPasteButton.setVisible(true);
    refreshReadoutClipboardState();
    resized();
    editor.grabKeyboardFocus();
}

void PluginEditor::hideReadoutClipboard()
{
    const auto wasVisible = readoutCopyButton.isVisible() || readoutPasteButton.isVisible();
    readoutCopyButton.setVisible(false);
    readoutPasteButton.setVisible(false);
    readoutClipboardEditor = nullptr;
    readoutClipboardSelection = { 0, 0 };
    if (wasVisible) resized();
}

void PluginEditor::performReadoutClipboardAction(bool paste)
{
    auto editor = readoutClipboardEditor;
    if (editor == nullptr) { hideReadoutClipboard(); return; }

    const auto selection = editor->getHighlightedRegion();
    // Never copy the old selection after the user has cleared it.
    if ((!paste && selection.isEmpty()) || (paste && editor->isReadOnly()))
    {
        refreshReadoutClipboardState();
        return;
    }

    hideReadoutClipboard();
    if (editor == nullptr) return;
    editor->setHighlightedRegion(selection);
    editor->performPopupMenuAction(paste ? juce::StandardApplicationCommandIDs::paste
                                         : juce::StandardApplicationCommandIDs::copy);
    if (editor != nullptr && editor->isShowing()) editor->grabKeyboardFocus();
}

void PluginEditor::mouseDown(const juce::MouseEvent& event)
{
    if (event.originalComponent == &aboutButton && event.mods.isPopupMenu())
        showAnimation(true);
    else if(event.originalComponent==&updateButton && event.mods.isLeftButtonDown())
    {
        udDragPressed=true; udDragMoved=false;
        udDragStart=event.source.getScreenPosition().roundToInt();
    }
    else
        juce::AudioProcessorEditor::mouseDown(event);
}

void PluginEditor::mouseDrag(const juce::MouseEvent& event)
{
    if(event.originalComponent==&updateButton && udDragPressed)
    {
        if(!udDragMoved && event.getDistanceFromDragStart()>=4)
        { udDragMoved=true; windowDragHandle.beginDragAt(udDragStart); }
        if(windowDragHandle.isDragging()) windowDragHandle.dragTo(event.source.getScreenPosition().roundToInt());
    }
    else if (windowDragHandle.isDragging())
    {
        if (event.mods.isLeftButtonDown())
            windowDragHandle.dragTo(event.source.getScreenPosition().roundToInt());
        else
            windowDragHandle.endDragAt(event.source.getScreenPosition().roundToInt());
    }
    else
        juce::AudioProcessorEditor::mouseDrag(event);
}

void PluginEditor::mouseUp(const juce::MouseEvent& event)
{
    if (windowDragHandle.isDragging())
        windowDragHandle.endDragAt(event.source.getScreenPosition().roundToInt());
    else
        juce::AudioProcessorEditor::mouseUp(event);
    udDragPressed=false; udDragMoved=false;
}

void PluginEditor::refreshOfflineUpdateStatus()
{
    const auto progress = audioProcessor.getOfflineAnalysisProgress();
    updateButton.setButtonText(progress < 0 ? juce::String("ER")
                                           : progress >= 100 ? juce::String("UD")
                                          : juce::String(progress).paddedLeft('0', 2));
}



void PluginEditor::refreshOfflineActionControls()
{
    settingsComponent.setTrackInfo(audioProcessor.getOfflineTrackNumber(), audioProcessor.getOfflineTrackName());
    const auto monitorLocation = audioProcessor.isOfflineMonitorLocation();
    const auto locationText = juce::String("MONITOR");
    if (locationButton.getButtonText() != locationText)
        locationButton.setButtonText(locationText);
    locationButton.setToggleState(monitorLocation, juce::dontSendNotification);
    locationButton.setInteractionEnabled(audioProcessor.isOfflineMode() && audioProcessor.isOfflineLocationAvailable());
    locationButton.setTooltip(monitorLocation ? "LOCATION: MONITOR (SWITCH TO TRACK)" : "LOCATION: TRACK (SWITCH TO MONITOR)");
    keepSecondTakeButton.setToggleState(audioProcessor.isOfflineKeepSecondTake(), juce::dontSendNotification);
    keepSecondTakeButton.setInteractionEnabled(audioProcessor.isOfflineMode() && audioProcessor.isOfflineSourceAvailable());
    refreshButton.setInteractionEnabled(audioProcessor.isOfflineMode());
    refreshButton.setToggleState(false, juce::dontSendNotification);
}
