#pragma once

#include "Controls.h"
#include "ParameterControl.h"
#include "NumericValueBox.h"
#include "SettingsSearch.h"
#include "SettingsSections.h"
#include "SettingsSectionNames.h"
#include "shell/OscPanel.h"
#include "shared/shell/AnalyzerPage.h"
#include "shared/scop/Crossover.h"

#include <cstddef>
#include <JuceHeader.h>

#include <functional>

class PluginProcessor;
class AnimationSettingsPanel;

class SettingsPanel final : public juce::Component, private juce::Timer
{
public:
    explicit SettingsPanel(PluginProcessor& processorRef);
    ~SettingsPanel() override;

    bool setAnalyzerContext(ana::AnalyzerPage page, const juce::String& viewMode);
    PluginProcessor& getProcessor() const { return processor; }
    bool isAlwaysOnTopRequested() const;
    int getScrollMaximum() const;
    int getScrollViewportTop() const { return settingsViewport.getY(); }
    int getScrollPosition() const { return settingsViewport.getViewPositionY(); }
    void setScrollPosition(int position) { settingsViewport.setViewPosition(0, position); }
    std::function<void()> onScrollChanged;
    std::function<void()> onAlwaysOnTopChanged;
    std::function<void()> onOpenSlots;
    std::function<void()> onOpenSnapshots;
    std::function<void()> onTakeChanged;
    void refreshExternalState();
    void setTakeChoices(bool firstAvailable, bool secondAvailable, int selected);
    void setTrackInfo(int trackNumber, const juce::String& trackName);
    bool focusSearch() { return search.focusSearch(); }
    void setSearchClipboardActionTargets(juce::Component* copy, juce::Component* paste)
    { search.setClipboardActionTargets(copy, paste); }
    void performSearchClipboardAction(bool paste) { search.performClipboardAction(paste); }
    std::function<void(bool, bool, bool)> onSearchClipboardActionsChanged;
    std::function<void(std::vector<ana::ui::SettingsSearch::Result>&)> appendPageSearchResults;
    std::function<void(ana::ui::SettingsSearch::Result)> onSearchResult;
    void attachMainControl(ControlButton& control, int index, bool allowDock = true);
    void attachAnimationContent(AnimationSettingsPanel& content);
    void detachAnimationContent();
    void openAnimationBlock();
    void setSnapshotDockControls(const juce::Array<juce::Component*>& controls);
    juce::Array<juce::Component*> dockSources() const;
    void setActionStates(bool frozen, bool fullSource, bool realtime, bool fullSourceEnabled);
    void dismissParameterEditors();
    void paint(juce::Graphics& graphics) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& event) override;
    std::function<void(bool)> onFreezeChanged;
    std::function<void()> onDisplaySettingsChanged;
    std::function<void()> onScopBandLayoutChanged;
    std::function<void(bool)> onScopLinkedNormalizeChanged;
    std::function<void(int)> onDisplaySelected;
    std::function<void()> onAnalysisModeChanged;
    std::function<void()> onScopSlopeChanged;
    std::function<void()> onLvlsPartsLayoutChanged;
    std::function<void(ParameterControl&)> onChoiceRequested;
    std::function<void(ParameterControl&)> onResetRequested;
    std::function<void(bool)> onTextEditingChanged;

private:
    void configureControl(juce::Component* child);
    std::array<juce::Component::SafePointer<ControlButton>,4> mainActions;
    void timerCallback() override;
    void constrainFrequency(size_t crossoverIndex);
    void refreshVisibilityLayout();
    int getCorrSettingsMode() const noexcept;
    juce::Array<juce::Component*> settingsControls() const;

    PluginProcessor& processor;
    ana::ui::SettingsSearch search;
    ControlButton freezeControl { "FREEZE" };
    ControlButton alwaysOnTopControl { "ALWAYS\nON TOP" };
    ControlButton slotsControl { "SLOTS" };
    ControlButton snapshotsControl { "SNAP\nSHOTS" };
    juce::Slider overallFullSlider, scopClearSlider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> overallFullAttachment,scopClearAttachment;
    NumericValueBox overallFullControl { overallFullSlider };
    NumericValueBox scopClearControl { scopClearSlider };
    ParameterControl compensationControl;
    ParameterControl modeControl;
    ParameterControl displayControl;
    ParameterControl corrModeControl;
    int laidOutCorrMode = -1;
    ParameterControl screensaverControl;
    ParameterControl dockSizeControl;
    juce::Slider takeSlider;
    NumericValueBox takeControl { takeSlider };
    bool firstTakeAvailable = false;
    bool secondTakeAvailable = false;
    juce::Slider windowWidthSlider;
    NumericValueBox windowWidthControl { windowWidthSlider };
    AnimationSettingsPanel* animationContent=nullptr;
    OscPanel oscPanel;
    juce::Array<juce::Component*> snapshotDockControls;
    bool syncingDisplayChoice = false;
    int pendingDisplayChoice = -1;
    ScopSettingsSection scopSettings;
    SpecSettingsSection specSettings;
    SpecSettingsSection specMapSettings;
    CorrSettingsSection corrSettings;
    CorrSettingsSection corrSignedSettings;
    CorrSettingsSection corrFreqSettings;
    LvlsSettingsSection lvlsSettings;
    class SettingsRow final : public juce::Component
    {
    public:
        explicit SettingsRow(const juce::String& name);
        ~SettingsRow() override;
        void put(juce::Component& control, juce::Rectangle<int> bounds);
        void layoutRow(juce::Rectangle<int> bounds, int usedWidth);
        void setGroupSeparator(juce::Rectangle<int> bounds) { controls.groupSeparator = bounds; }
        void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
        juce::Array<juce::Component*> getControls() const { return controls.getChildren(); }
        juce::Component& scrollTarget() { return scrollControl; }
    private:
        void syncPosition();
        int maxScroll() const;
        class RowViewport final : public juce::Viewport
        {
        public:
            std::function<void()> onViewChanged;
            void visibleAreaChanged(const juce::Rectangle<int>&) override
            { if (onViewChanged) onViewChanged(); }
            void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override {}
        } viewport;
        class Content final : public juce::Component
        {
        public:
            void paint(juce::Graphics&) override;
            void mouseDown(const juce::MouseEvent&) override;
            void mouseUp(const juce::MouseEvent&) override;
            int usedWidth = 0;
            juce::Rectangle<int> groupSeparator;
        private:
            juce::Component::SafePointer<ControlButton> disabledMarkTarget;
        } controls;
        juce::Slider scrollSlider;
        NumericValueBox scrollControl { scrollSlider };
    };
    enum RowIndex : size_t { mainRow, animationRow, firstModuleRow };
    std::array<std::unique_ptr<SettingsRow>, firstModuleRow + ana::settings_detail::sectionKeys.size()> settingsRows;
    juce::Component settingsContent;
    class PanelViewport final : public juce::Viewport
    {
    public:
        std::function<void()> onViewChanged;
        void visibleAreaChanged(const juce::Rectangle<int>&) override
        { if (onViewChanged) onViewChanged(); }
        void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override {}
    } settingsViewport;
    ana::AnalyzerPage analyzerPage = ana::AnalyzerPage::spec;
    juce::String analyzerViewMode { "FREQ" };
    bool constrainingFrequency = false;
    std::vector<bool> layoutVisibility;
};
