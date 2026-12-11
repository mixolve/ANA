#pragma once

#include "shared/shell/Controls.h"
#include "shared/shell/ParameterControl.h"
#include "shared/lvls/Processor.h"

#include <cstdint>
#include <JuceHeader.h>

#include <array>
#include <utility>
#include <vector>

class PluginProcessor;

class LvlsView final : public juce::Component, private juce::Timer
{
public:
    explicit LvlsView(PluginProcessor& processorRef);
    static int minimumWidth(int leftOverlayWidth) noexcept;

    void paint(juce::Graphics& graphics) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent& event) override;

private:
    void timerCallback() override;
    void refreshPersistentViewState();
    void setPersistentParameter(const char* parameterId, float value);
    void layoutPeakModeButtons();
    juce::Rectangle<int> loudnessHeaderBounds(juce::Rectangle<int> part) const;
    std::array<bool, 3> getVisibleParts() const noexcept;
    static std::array<int, 3> getMinimumPartWidths(int leftOverlayWidth) noexcept;
    std::array<juce::Rectangle<int>, 3> getPartBounds() const noexcept;

    PluginProcessor& processor;
    std::array<float, 4> peakValues { ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels };
    std::array<float, 4> rmsValues { ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels };
    std::array<float, 4> peakMaximumValues { ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels };
    std::array<float, 4> peakHoldValues { ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels };
    std::array<float, 4> rmsMaximumValues { ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels, ana::lvls::LvlsProcessor::minimumDecibels };
    float momentaryLufs = ana::lvls::LvlsProcessor::minimumDecibels;
    float shortTermLufs = ana::lvls::LvlsProcessor::minimumDecibels;
    float integratedLufs = ana::lvls::LvlsProcessor::minimumDecibels;
    float momentaryMaximumLufs = ana::lvls::LvlsProcessor::minimumDecibels;
    float shortTermMaximumLufs = ana::lvls::LvlsProcessor::minimumDecibels;
    float integratedMaximumLufs = ana::lvls::LvlsProcessor::minimumDecibels;
    float loudnessRange = 0.0f;
    // Numerical readouts hold a snapshot; the meters above remain live.
    ana::lvls::LvlsProcessor::Values readoutValues;
    ana::lvls::LvlsProcessor::Values readoutLoudnessValues;
    std::array<float, 4> pendingPeakReadoutGains {};
    uint64_t lastReadoutResetEpoch = 0;
    uint32_t readoutWindowStartMs = 0;
    int lastReadoutIntervalMs = -1;
    bool readoutWindowStarted = false;
    bool readoutWindowHasAudio = false;
    float metricsTruePeak = ana::lvls::LvlsProcessor::minimumDecibels;
    std::array<juce::String, 4> metricsDifferenceReadouts { "---", "---", "---", "---" };
    std::array<juce::String, 2> halfWaveReadouts { "---", "---" };
    juce::String halfWaveRmsDifferenceReadout { "---" };
    uint64_t displayedRevision = 0;
    bool displayedOffline = false;
    static constexpr auto peakCaption = "PEAK";
    static constexpr auto rmsCaption = "RMS";
    static constexpr auto msCaption = "MS";
    ControlButton peakModeButton { peakCaption };
    ControlButton rmsModeButton { rmsCaption };
    ControlButton peakChannelModeButton { msCaption };
    ControlButton loudnessChannelButton { "ST" };
    ControlButton stereoInputButton { "LR" };
    int stereoInput = 0;
    int loudnessChannel = 0;
    int displayedLoudnessChannel = -1;
    bool showPeakLvls = true;
    bool showMidSideLvls = false;
};
