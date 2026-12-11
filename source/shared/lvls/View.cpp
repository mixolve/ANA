#include "View.h"
#include "shared/shell/AnalyzerViewUtilities.h"
#include "shared/scop/Layout.h"
#include "shared/lvls/Settings.h"
#include "shared/lvls/Processor.h"
#include "shell/Processor.h"
#include "shared/shell/Theme.h"

#include <algorithm>
#include <cmath>
#include <limits>

using ana::ui::analyzer_detail::readParameterValue;

namespace
{
int lvlsScaleLabelWidth() noexcept { return ana::ui::textControlWidth(3); }
int lvlsReadoutWidth() noexcept { return ana::ui::textControlWidth(7); }
int metricReadoutWidth() noexcept { return ana::ui::textControlWidth(7); }
int metricLabelWidth(const char* label) noexcept { return ana::ui::textControlWidth(label); }
constexpr std::array<const char*, 12> metricNames {
    "TP", "LRA",
    "HW+", "HW-",
    "PEAK-LR", "LUFS-LR",
    "PEAK-MS", "LUFS-MS",
    "RMS-LR", "RMS-HW",
    "RMS-MS", "LUFS-HW"
};
int metricsLabelWidth() noexcept
{
    int width = 0;
    for (const auto* name : metricNames)
        width = std::max(width, metricLabelWidth(name));
    return width;
}
int metricsMinimumWidth() noexcept
{
    const auto cellWidth = metricsLabelWidth() + ana::ui::gap.pixels()
        + metricReadoutWidth();
    return cellWidth * 2 + ana::ui::gap.pixels();
}

struct LvlsMetricCell
{
    juce::Rectangle<int> label;
    juce::Rectangle<int> readout;
};

struct LvlsMetricsLayout
{
    juce::Rectangle<int> header;
    juce::Rectangle<int> diffsHeader;
    std::array<LvlsMetricCell, metricNames.size()> cells {};
};

LvlsMetricsLayout makeLvlsMetricsLayout(juce::Rectangle<int> bounds,juce::Rectangle<int> headerBounds) noexcept
{
    LvlsMetricsLayout layout;
    if (bounds.isEmpty())
        return layout;
    layout.header = bounds.removeFromTop(std::min(ana::ui::controlHeight, bounds.getHeight())).getIntersection(headerBounds);
    ana::ui::gap.removeFromTop(bounds);
    const auto gap = ana::ui::gap.pixels();
    constexpr int columns = 2;
    constexpr int fields = columns * 2;
    const auto availableWidth = std::max(0, layout.header.getWidth() - (fields - 1) * gap);
    const auto fieldBounds = [&](int field, int rowOffset)
    {
        const auto left = availableWidth * field / fields;
        const auto right = availableWidth * (field + 1) / fields;
        return juce::Rectangle<int>(layout.header.getX() + field * gap + left,
                                    bounds.getY() + rowOffset, right - left,
                                    ana::ui::controlHeight).getIntersection(bounds);
    };
    constexpr int rowsBeforeDiffs = 2;
    const auto rowStep = ana::ui::controlHeight + gap;
    layout.diffsHeader = layout.header.translated(0, (rowsBeforeDiffs + 1) * rowStep);
    for (size_t index = 0; index < layout.cells.size(); ++index)
    {
        const auto rowIndex = static_cast<int>(index) / columns;
        const auto columnIndex = static_cast<int>(index) % columns;
        if (juce::String(metricNames[index]).isEmpty())
            continue;
        const auto rowOffset = rowIndex * rowStep
            + (rowIndex >= rowsBeforeDiffs ? rowStep : 0);
        layout.cells[index].label = fieldBounds(2 * columnIndex, rowOffset);
        layout.cells[index].readout = fieldBounds(2 * columnIndex + 1, rowOffset);
    }
    return layout;
}

juce::Rectangle<int> reserveHeaderButtons(const juce::Component& view,juce::Rectangle<int> header)
{
    const int left=header.getY()<ana::ui::analyzer_detail::topLeftOverlayBottom(view)?ana::ui::analyzer_detail::topLeftOverlayWidth(view):0;
    return header.getIntersection({left, header.getY(), std::max(0, view.getWidth() - left), header.getHeight()});
}

// Signed level differences in dB. The floor (-120 dB) represents silence,
// so it must not be treated as a finite measurement when subtracting levels.
juce::String formatLevelDifference(const float first, const float second)
{
    constexpr auto silence = ana::lvls::LvlsProcessor::minimumDecibels + 0.05f;
    if (first <= silence && second <= silence) return "---";
    if (first <= silence) return "-INF";
    if (second <= silence) return "+INF";
    const auto difference = first - second;
    return juce::String::formatted("%+07.2f", std::abs(difference) < 0.005f ? 0.0f : difference);
}

using ana::ui::analyzer_detail::formatReadoutLevel;

juce::String formatLufsReadout(const double level)
{
    return level <= -119.9 ? juce::String("-INF") : formatReadoutLevel(level);
}

juce::String formatLevelScaleTick(const int value)
{
    return juce::String::formatted("%+03d", value);
}

}

LvlsView::LvlsView(PluginProcessor& processorRef)
    : processor(processorRef)
{
    setName("lvls-display");
    refreshPersistentViewState();
    peakModeButton.onClick = [this]
    {
        showPeakLvls = true;
        setPersistentParameter(PluginProcessor::lvlsPeakModeParameterId, 1.0f);
        peakModeButton.setToggleState(true, juce::dontSendNotification);
        rmsModeButton.setToggleState(false, juce::dontSendNotification);
        repaint();
    };
    rmsModeButton.onClick = [this]
    {
        showPeakLvls = false;
        setPersistentParameter(PluginProcessor::lvlsPeakModeParameterId, 0.0f);
        peakModeButton.setToggleState(false, juce::dontSendNotification);
        rmsModeButton.setToggleState(true, juce::dontSendNotification);
        repaint();
    };
    peakChannelModeButton.onClick = [this]
    {
        showMidSideLvls = ! showMidSideLvls;
        setPersistentParameter(PluginProcessor::lvlsMidSideModeParameterId,
                               showMidSideLvls ? 1.0f : 0.0f);
        peakChannelModeButton.setToggleState(showMidSideLvls, juce::dontSendNotification);
        repaint();
    };
    peakModeButton.setToggleState(showPeakLvls, juce::dontSendNotification);
    rmsModeButton.setToggleState(! showPeakLvls, juce::dontSendNotification);
    peakChannelModeButton.setToggleState(showMidSideLvls, juce::dontSendNotification);
    loudnessChannelButton.onClick = [this]
    {
        setPersistentParameter(PluginProcessor::lvlsLoudnessChannelParameterId,
                               static_cast<float>((loudnessChannel + 1) % 3));
        timerCallback();
    };
    stereoInputButton.onClick = [this]
    {
        setPersistentParameter(PluginProcessor::lvlsStereoInputParameterId,
                               static_cast<float>((stereoInput + 1) % 3));
        timerCallback();
    };
    stereoInputButton.getProperties().set("controlHelp", "LR / L / R. Selects both channels, left or right in ST mode. M and S keep your selection.");
    addAndMakeVisible(stereoInputButton);
    addAndMakeVisible(loudnessChannelButton);
    addAndMakeVisible(peakModeButton);
    addAndMakeVisible(rmsModeButton);
    addAndMakeVisible(peakChannelModeButton);
    startTimerHz(30);
}

void LvlsView::paint(juce::Graphics& graphics)
{
    graphics.fillAll(ana::ui::windowBackground);

    const auto minimumLvlsColumnWidth = std::max(ana::lvls::meterWidth + 2, lvlsReadoutWidth());
    const auto minimumLoudnessColumnWidth = std::max(ana::lvls::meterWidth + 2, lvlsReadoutWidth());
    const auto parts = getPartBounds();
    const auto visibleParts = getVisibleParts();
    auto peakRmsBounds = parts[0];
    auto lufsBounds = parts[1];
    const auto metricsBounds = parts[2];
    const auto scaleSideWidth = lvlsScaleLabelWidth() + ana::ui::gap.pixels();
    const auto peakScalesVisible = peakRmsBounds.getWidth()
        >= minimumLvlsColumnWidth * 2 + ana::ui::gap.pixels() + scaleSideWidth * 2;
    auto peakLvlsHorizontalBounds = peakRmsBounds;
    if (peakScalesVisible)
        peakLvlsHorizontalBounds.reduce(scaleSideWidth, 0);
    const auto peakLvlsWidth = std::max(1,
        (peakLvlsHorizontalBounds.getWidth() - ana::ui::gap.pixels()) / 2);
    const auto lufsScalesVisible = lufsBounds.getWidth()
        >= minimumLoudnessColumnWidth * 3 + ana::ui::gap.pixels() * 2 + scaleSideWidth * 2;
    auto lufsLvlsHorizontalBounds = lufsBounds;
    if (lufsScalesVisible)
        lufsLvlsHorizontalBounds.reduce(scaleSideWidth, 0);
    const auto lufsLvlsWidth = std::max(1,
        (lufsLvlsHorizontalBounds.getWidth() - ana::ui::gap.pixels() * 2) / 3);
    const auto peakChannelOffset = showMidSideLvls ? size_t { 2 } : size_t { 0 };

    const auto displayFont = ana::ui::makeFont();
    const auto peakLow = readParameterValue(processor, PluginProcessor::lvlsPeakRangeLowParameterId, ana::lvls::defaultDisplayLowDecibels);
    const auto peakHigh = std::max(peakLow + 0.1f,
                                   readParameterValue(processor, PluginProcessor::lvlsPeakRangeHighParameterId, ana::lvls::defaultDisplayHighDecibels));
    const auto lufsLow = readParameterValue(processor, PluginProcessor::lvlsLoudnessRangeLowParameterId, ana::lvls::defaultDisplayLowDecibels);
    const auto lufsHigh = std::max(lufsLow + 0.1f,
                                   readParameterValue(processor, PluginProcessor::lvlsLoudnessRangeHighParameterId, ana::lvls::defaultDisplayHighDecibels));
    const auto normalise = [] (const float value, const float low, const float high)
    {
        return juce::jlimit(0.0f, 1.0f, (value - low) / (high - low));
    };
    const auto drawScale = [&] (const juce::Rectangle<float> bounds, const float low, const float high,
                                const bool drawLeftLabels, const bool drawRightLabels,
                                const bool lufsScale)
    {
        graphics.setFont(displayFont);
        const auto span = high - low;
        const auto minorStep = span <= 12.0f ? 1 : span <= 24.0f ? 2 : span <= 48.0f ? 5 : 10;
        const auto minimumLabelSpacing = static_cast<float>(ana::ui::baseFontSize
            + ana::ui::gap.pixels() / 2);
        const auto maximumLabelIntervals = std::max(2, 1 + static_cast<int>(std::floor(
            bounds.getHeight() / std::max(1.0f, minimumLabelSpacing))));
        const auto requiredMajorStep = span / static_cast<float>(maximumLabelIntervals);
        const auto chooseMajorMultiplier = [] (const float minimumMultiplier)
        {
            for (const auto candidate : std::array<int, 8> { 1, 2, 3, 5, 10, 20, 50, 100 })
                if (static_cast<float>(candidate) >= minimumMultiplier)
                    return candidate;
            return 100;
        };
        const auto majorStep = minorStep * chooseMajorMultiplier(
            requiredMajorStep / static_cast<float>(minorStep));
        const auto highestTick = static_cast<int>(std::floor(high / static_cast<float>(minorStep))) * minorStep;
        const auto lowestTick = static_cast<int>(std::ceil(low / static_cast<float>(minorStep))) * minorStep;
        for (auto tick = highestTick; tick >= lowestTick; tick -= minorStep)
        {
            const auto value = static_cast<float>(tick);
            const auto y = bounds.getBottom() - normalise(value, low, high) * bounds.getHeight();
            const auto isMajorTick = tick % majorStep == 0;
            if (! isMajorTick)
                continue;
            const auto lineY = juce::roundToInt(y);
            graphics.setColour(ana::ui::dark);
            graphics.fillRect(juce::roundToInt(bounds.getX()), lineY,
                              juce::roundToInt(bounds.getWidth()), 1);

            const auto labelY = lineY - ana::ui::controlHeight / 2;
            const auto label = lufsScale && tick <= -120 ? juce::String("-INF")
                                                          : formatLevelScaleTick(tick);
            graphics.setColour(ana::ui::light);
            if (drawLeftLabels)
                graphics.drawText(label,
                                  juce::roundToInt(bounds.getX()) - ana::ui::gap.pixels() - lvlsScaleLabelWidth(),
                                  labelY, lvlsScaleLabelWidth(), ana::ui::controlHeight,
                                  juce::Justification::centredRight, true);
            if (drawRightLabels)
                graphics.drawText(label,
                                  juce::roundToInt(bounds.getRight()) + ana::ui::gap.pixels(),
                                  labelY, lvlsScaleLabelWidth(), ana::ui::controlHeight,
                                  juce::Justification::centredLeft, true);
        }
    };
    const auto drawPeakRmsLvls = [&] (juce::Rectangle<int> bounds, const size_t channel,
                                       const bool drawLeftScale, const bool drawRightScale)
    {
        const auto showReadout = bounds.getHeight() >= ana::ui::controlHeight * 4;
        auto readoutBounds = bounds.removeFromBottom(ana::ui::controlHeight);
        ana::ui::gap.removeFromBottom(bounds);
        const auto barFrame = bounds;
        auto bar = barFrame.toFloat().reduced(1.0f, 0.0f);
        if (bar.isEmpty())
            return;
        graphics.setColour(ana::ui::dark);
        graphics.fillRect(bar);
        const auto lvlsValue = showPeakLvls
            ? peakValues[channel] : rmsValues[channel];
        const auto lvlsTop = bar.getBottom()
            - normalise(lvlsValue, peakLow, peakHigh) * bar.getHeight();
        graphics.setColour(ana::ui::light);
        graphics.fillRect(bar.getX(), lvlsTop, bar.getWidth(), bar.getBottom() - lvlsTop);
        graphics.setColour(ana::ui::white);
        graphics.fillRect(bar.getX(), lvlsTop, bar.getWidth(), 1.0f);
        if (showPeakLvls)
        {
            const auto holdY = bar.getBottom()
                - normalise(peakHoldValues[channel], peakLow, peakHigh) * bar.getHeight();
            graphics.setColour(ana::ui::white);
            graphics.fillRect(bar.getX(), holdY - 0.5f, bar.getWidth(), 2.0f);
        }
        drawScale(bar, peakLow, peakHigh, drawLeftScale, drawRightScale, false);
        graphics.setColour(ana::ui::light);
        graphics.drawRect(barFrame, 1);
        if (showReadout)
        {
            graphics.setColour(ana::ui::light);
            graphics.setColour(ana::ui::dark); graphics.fillRect(readoutBounds);
            graphics.setColour(ana::ui::light); graphics.drawRect(readoutBounds, 1.0f);
            graphics.setFont(displayFont);
            graphics.setColour(ana::ui::white);
            const auto readoutValue = showPeakLvls
                ? readoutValues.peakDecibels[channel] : readoutValues.rmsDecibels[channel];
            graphics.drawText(readoutValue <= -119.95f ? juce::String("-INF")
                                                     : formatReadoutLevel(readoutValue), ana::ui::readoutTextBounds(readoutBounds),
                              juce::Justification::centred, true);
        }
    };
    const auto drawLufsLvls = [&] (juce::Rectangle<int> bounds, const juce::String& title,
                                    const float value, const float readoutValue, const float maximum,
                                    const bool drawLeftScale,
                                    const bool drawRightScale)
    {
        auto titleBounds = reserveHeaderButtons(*this,bounds.removeFromTop(ana::ui::controlHeight));
        graphics.setFont(displayFont);
        graphics.setColour(ana::ui::light);
        graphics.setColour(ana::ui::dark); graphics.fillRect(titleBounds);
        graphics.setColour(ana::ui::light); graphics.drawRect(titleBounds, 1);
        graphics.setColour(ana::ui::white);
        graphics.drawText(title, titleBounds, juce::Justification::centred, true);
        ana::ui::gap.removeFromTop(bounds);
        auto maximumBounds = bounds.removeFromTop(ana::ui::controlHeight);
        graphics.setColour(ana::ui::light);
        graphics.setColour(ana::ui::dark); graphics.fillRect(maximumBounds);
        graphics.setColour(ana::ui::light); graphics.drawRect(maximumBounds, 1.0f);
        graphics.setColour(ana::ui::white);
        graphics.drawText(maximum <= -119.95f ? juce::String("-INF") : formatLufsReadout(maximum),
                          ana::ui::readoutTextBounds(maximumBounds), juce::Justification::centred, true);
        ana::ui::gap.removeFromTop(bounds);
        const auto showReadout = bounds.getHeight() >= ana::ui::controlHeight * 4;
        auto readoutBounds = bounds.removeFromBottom(ana::ui::controlHeight);
        ana::ui::gap.removeFromBottom(bounds);
        const auto barFrame = bounds;
        auto bar = barFrame.toFloat().reduced(1.0f, 0.0f);
        if (bar.isEmpty())
            return;
        graphics.setColour(ana::ui::dark);
        graphics.fillRect(bar);
        const auto top = bar.getBottom() - normalise(value, lufsLow, lufsHigh) * bar.getHeight();
        graphics.setColour(ana::ui::light);
        graphics.fillRect(bar.getX(), top, bar.getWidth(), bar.getBottom() - top);
        const auto markerY = bar.getBottom()
            - normalise(value, lufsLow, lufsHigh) * bar.getHeight();
        graphics.setColour(ana::ui::white);
        graphics.fillRect(bar.getX(), markerY, bar.getWidth(), 1.0f);
        drawScale(bar, lufsLow, lufsHigh, drawLeftScale, drawRightScale, true);
        graphics.setColour(ana::ui::light);
        graphics.drawRect(barFrame, 1);
        if (showReadout)
        {
            graphics.setColour(ana::ui::light);
            graphics.setColour(ana::ui::dark); graphics.fillRect(readoutBounds);
            graphics.setColour(ana::ui::light); graphics.drawRect(readoutBounds, 1.0f);
            graphics.setFont(displayFont);
            graphics.setColour(ana::ui::white);
            graphics.drawText(readoutValue <= -119.95f ? juce::String("-INF")
                                                : formatLufsReadout(readoutValue), ana::ui::readoutTextBounds(readoutBounds),
                              juce::Justification::centred, true);
        }
    };

    if (visibleParts[0])
    {
        peakRmsBounds.removeFromTop(ana::ui::controlHeight);
        ana::ui::gap.removeFromTop(peakRmsBounds);
        const auto peakGroupWidth = peakLvlsHorizontalBounds.getWidth();
        auto peakLabelBounds = peakRmsBounds.removeFromTop(ana::ui::controlHeight);
        peakLabelBounds.setX(peakLvlsHorizontalBounds.getX());
        peakLabelBounds.setWidth(peakGroupWidth);
        ana::ui::FixedGapRow peakLabelRow(peakLabelBounds);
        const std::array<juce::String, 2> peakLabels = showMidSideLvls
            ? std::array<juce::String, 2> { "M", "S" }
            : std::array<juce::String, 2> { "L", "R" };
        for (const auto& label : peakLabels)
        {
            auto labelBounds = peakLabelRow.takeLeft(peakLvlsWidth);
            graphics.setColour(ana::ui::light);
            graphics.setColour(ana::ui::dark); graphics.fillRect(labelBounds);
            graphics.setColour(ana::ui::light); graphics.drawRect(labelBounds, 1.0f);
            graphics.setFont(displayFont);
            graphics.setColour(ana::ui::white);
            graphics.drawText(label, labelBounds, juce::Justification::centred, true);
        }
        ana::ui::gap.removeFromTop(peakRmsBounds);
        auto peakMaximumBounds = peakRmsBounds.removeFromTop(ana::ui::controlHeight);
        peakMaximumBounds.setX(peakLvlsHorizontalBounds.getX());
        peakMaximumBounds.setWidth(peakGroupWidth);
        ana::ui::FixedGapRow peakMaximumRow(peakMaximumBounds);
        for (size_t channel = 0; channel < 2; ++channel)
        {
            const auto maximumBounds = peakMaximumRow.takeLeft(peakLvlsWidth);
            const auto valueIndex = peakChannelOffset + channel;
            const auto maximum = showPeakLvls ? peakMaximumValues[valueIndex] : rmsMaximumValues[valueIndex];
            graphics.setColour(ana::ui::light);
            graphics.setColour(ana::ui::dark); graphics.fillRect(maximumBounds);
            graphics.setColour(ana::ui::light); graphics.drawRect(maximumBounds, 1.0f);
            graphics.setColour(ana::ui::white);
            graphics.drawText(maximum <= -119.95f ? juce::String("-INF") : formatReadoutLevel(maximum),
                              ana::ui::readoutTextBounds(maximumBounds), juce::Justification::centred, true);
        }
        ana::ui::gap.removeFromTop(peakRmsBounds);
        peakRmsBounds.setX(peakLvlsHorizontalBounds.getX());
        peakRmsBounds.setWidth(peakGroupWidth);
        ana::ui::FixedGapRow peakRow(peakRmsBounds);
        drawPeakRmsLvls(peakRow.takeLeft(peakLvlsWidth), peakChannelOffset, peakScalesVisible, false);
        drawPeakRmsLvls(peakRow.takeLeft(peakLvlsWidth), peakChannelOffset + 1, false, peakScalesVisible);
    }

    if (visibleParts[1])
    {
        const auto lufsGroupWidth = lufsLvlsHorizontalBounds.getWidth();
        auto loudnessHeader = loudnessHeaderBounds(lufsBounds);
        loudnessHeader.setRight(stereoInputButton.getX() - ana::ui::gap.pixels());
        graphics.setColour(ana::ui::light);
        graphics.setColour(ana::ui::dark); graphics.fillRect(loudnessHeader);
        graphics.setColour(ana::ui::light); graphics.drawRect(loudnessHeader, 1.0f);
        graphics.setFont(displayFont);
        graphics.setColour(ana::ui::white);
        graphics.drawText("LOUDNESS", loudnessHeader, juce::Justification::centred, true);
        lufsBounds.removeFromTop(ana::ui::controlHeight);
        ana::ui::gap.removeFromTop(lufsBounds);
        lufsBounds.setX(lufsLvlsHorizontalBounds.getX());
        lufsBounds.setWidth(lufsGroupWidth);
        ana::ui::FixedGapRow lufsRow(lufsBounds);
        drawLufsLvls(lufsRow.takeLeft(lufsLvlsWidth), "M", momentaryLufs,
                      readoutLoudnessValues.momentaryLufs, momentaryMaximumLufs, lufsScalesVisible, false);
        drawLufsLvls(lufsRow.takeLeft(lufsLvlsWidth), "S", shortTermLufs,
                      readoutLoudnessValues.shortTermLufs, shortTermMaximumLufs, false, false);
        drawLufsLvls(lufsRow.takeLeft(lufsLvlsWidth), "I", integratedLufs,
                      readoutLoudnessValues.integratedLufs, integratedMaximumLufs, false, lufsScalesVisible);
    }

    if (visibleParts[2] && ! metricsBounds.isEmpty())
    {
        const auto metrics = makeLvlsMetricsLayout(metricsBounds,reserveHeaderButtons(*this,metricsBounds.withHeight(ana::ui::controlHeight)));
        graphics.setFont(displayFont);
        const auto drawHeader = [&](const juce::String& title, juce::Rectangle<int> bounds)
        {
            graphics.setColour(ana::ui::dark);
            graphics.fillRect(bounds);
            graphics.setColour(ana::ui::light);
            graphics.drawRect(bounds, 1);
            graphics.setColour(ana::ui::white);
            graphics.drawText(title, bounds, juce::Justification::centred, true);
        };
        drawHeader("OTHERS", metrics.header);
        drawHeader("DIFFS", metrics.diffsHeader);
        const std::array<juce::String, metricNames.size()> readouts {
            metricsTruePeak <= -119.95f ? juce::String("-INF")
                : formatReadoutLevel(metricsTruePeak),
            formatReadoutLevel(loudnessRange),
            halfWaveReadouts[0], halfWaveReadouts[1],
            metricsDifferenceReadouts[0], formatLevelDifference(readoutValues.integratedLR[0], readoutValues.integratedLR[1]),
            metricsDifferenceReadouts[1], formatLevelDifference(readoutValues.integratedMS[0], readoutValues.integratedMS[1]),
            metricsDifferenceReadouts[2], halfWaveRmsDifferenceReadout,
            metricsDifferenceReadouts[3], formatLevelDifference(readoutValues.integratedHW[0], readoutValues.integratedHW[1])
        };
        for (size_t index = 0; index < metrics.cells.size(); ++index)
        {
            const auto& cell = metrics.cells[index];
            if (cell.label.isEmpty() || cell.readout.isEmpty())
                continue;
            graphics.setColour(ana::ui::light);
            graphics.setColour(ana::ui::dark); graphics.fillRect(cell.label);
            graphics.setColour(ana::ui::light); graphics.drawRect(cell.label, 1.0f);
            graphics.setColour(ana::ui::dark); graphics.fillRect(cell.readout);
            graphics.setColour(ana::ui::light); graphics.drawRect(cell.readout, 1.0f);
            graphics.setColour(ana::ui::white);
            graphics.drawText(metricNames[index], cell.label, juce::Justification::centred, true);
            graphics.drawText(readouts[index], ana::ui::readoutTextBounds(cell.readout),
                              juce::Justification::centred, true);
        }
    }

}

juce::Rectangle<int> LvlsView::loudnessHeaderBounds(juce::Rectangle<int> part) const
{
    const auto gap = ana::ui::gap.pixels();
    const auto scaleWidth = lvlsScaleLabelWidth() + gap;
    const auto columnWidth = std::max(ana::lvls::meterWidth + 2, lvlsReadoutWidth());
    if (part.getWidth() >= 3 * columnWidth + 2 * gap + 2 * scaleWidth)
        part.reduce(scaleWidth, 0);
    return reserveHeaderButtons(*this, part.withHeight(ana::ui::controlHeight));
}

void LvlsView::resized()
{
    const auto showLoudness = getVisibleParts()[1];
    loudnessChannelButton.setVisible(showLoudness);
    stereoInputButton.setVisible(showLoudness);
    auto header = loudnessHeaderBounds(getPartBounds()[1]);
    loudnessChannelButton.setBounds(header.removeFromRight(ana::ui::textControlWidth("ST")));
    ana::ui::gap.removeFromRight(header);
    stereoInputButton.setBounds(header.removeFromRight(ana::ui::textControlWidth("LR")));
    layoutPeakModeButtons();
    repaint();
}

void LvlsView::layoutPeakModeButtons()
{
    const auto showPeakControls = getVisibleParts()[0];
    peakModeButton.setVisible(showPeakControls);
    rmsModeButton.setVisible(showPeakControls);
    peakChannelModeButton.setVisible(showPeakControls);
    if (! showPeakControls)
        return;

    const auto partBounds = getPartBounds()[0];
    const auto minimumLvlsColumnWidth = std::max(ana::lvls::meterWidth + 2, lvlsReadoutWidth());
    const auto scaleSideWidth = lvlsScaleLabelWidth() + ana::ui::gap.pixels();
    const auto scalesVisible = partBounds.getWidth()
        >= minimumLvlsColumnWidth * 2 + ana::ui::gap.pixels() + scaleSideWidth * 2;
    const auto peakPreferredWidth = peakModeButton.getPreferredWidth();
    const auto rmsPreferredWidth = rmsModeButton.getPreferredWidth();
    const auto preferredWidth = peakPreferredWidth + rmsPreferredWidth
        + peakChannelModeButton.getPreferredWidth();
    const auto buttonGaps = 2 * ana::ui::gap.pixels();
    auto headerBounds = reserveHeaderButtons(*this, partBounds.withHeight(ana::ui::controlHeight));
    if (scalesVisible)
    {
        const auto aligned = headerBounds.getIntersection(partBounds.reduced(scaleSideWidth, 0));
        if (aligned.getWidth() >= preferredWidth + buttonGaps)
            headerBounds = aligned;
    }
    const auto availableButtonWidth = std::max(0, headerBounds.getWidth() - buttonGaps);
    const auto extraPerButton = std::max(0, availableButtonWidth - preferredWidth) / 3;
    const auto peakWidth = availableButtonWidth < preferredWidth
        ? (availableButtonWidth * peakPreferredWidth + preferredWidth / 2) / preferredWidth
        : peakPreferredWidth + extraPerButton;
    const auto rmsWidth = availableButtonWidth < preferredWidth
        ? ((availableButtonWidth - peakWidth) * rmsPreferredWidth
           + (preferredWidth - peakPreferredWidth) / 2)
            / (preferredWidth - peakPreferredWidth)
        : rmsPreferredWidth + extraPerButton;
    ana::ui::FixedGapRow buttonRow(headerBounds);
    peakModeButton.setBounds(buttonRow.takeLeft(peakWidth));
    rmsModeButton.setBounds(buttonRow.takeLeft(rmsWidth));
    peakChannelModeButton.setBounds(buttonRow.remaining());
}

std::array<bool, 3> LvlsView::getVisibleParts() const noexcept
{
    const auto enabled = [this] (const char* parameterId)
    {
        const auto* value = processor.getRawParameterValue(parameterId);
        return value == nullptr || value->load(std::memory_order_relaxed) >= 0.5f;
    };
    return {
        enabled(PluginProcessor::lvlsPeakRmsVisibleParameterId),
        enabled(PluginProcessor::lvlsLoudnessVisibleParameterId),
        enabled(PluginProcessor::lvlsMetricsVisibleParameterId)
    };
}

std::array<int, 3> LvlsView::getMinimumPartWidths(int leftOverlayWidth) noexcept
{
    using ana::ui::textControlWidth;
    const auto gap = ana::ui::gap.pixels();
    const auto lvlsColumnWidth = std::max(ana::lvls::meterWidth + 2, lvlsReadoutWidth());
    const auto peakHeaderWidth = leftOverlayWidth + textControlWidth(peakCaption)
        + textControlWidth(rmsCaption) + textControlWidth(msCaption) + 2 * gap;
    return {
        std::max(peakHeaderWidth, lvlsColumnWidth * 2 + gap),
        lvlsColumnWidth * 3 + 2 * gap,
        metricsMinimumWidth()
    };
}

int LvlsView::minimumWidth(int leftOverlayWidth) noexcept
{
    const auto widths = getMinimumPartWidths(leftOverlayWidth);
    return widths[0] + widths[1] + widths[2] + 2 * ana::ui::gap.pixels();
}

std::array<juce::Rectangle<int>, 3> LvlsView::getPartBounds() const noexcept
{
    std::array<juce::Rectangle<int>, 3> bounds;
    const auto visible = getVisibleParts();
    const auto visibleCount = static_cast<int>(std::count(visible.begin(), visible.end(), true));
    if (visibleCount == 0)
        return bounds;

    auto remaining = getLocalBounds();
    const auto usableWidth = std::max(0, remaining.getWidth()
        - ana::ui::gap.pixels() * (visibleCount - 1));
    const auto minimumWidths = getMinimumPartWidths(
        ana::ui::analyzer_detail::topLeftOverlayWidth(*this));
    auto minimumTotal = 0;
    for (size_t index = 0; index < visible.size(); ++index)
        if (visible[index])
            minimumTotal += minimumWidths[index];
    std::array<int, 3> widths {};

    if (usableWidth < minimumTotal)
    {
        // Keep the two-column OTHERS layout and compress the meters first.
        const auto pinnedOthers = visible[2] ? std::min(usableWidth, minimumWidths[2]) : 0;
        widths[2] = pinnedOthers;
        const auto meterSpace = std::max(0, usableWidth - pinnedOthers);
        const auto meterMinimum = (visible[0] ? minimumWidths[0] : 0)
            + (visible[1] ? minimumWidths[1] : 0);
        if (meterMinimum > 0)
        {
            widths[0] = visible[0] ? juce::roundToInt(
                static_cast<double>(meterSpace) * minimumWidths[0] / meterMinimum) : 0;
            widths[1] = visible[1] ? meterSpace - widths[0] : 0;
        }
        else if (! visible[2])
            widths[0] = usableWidth;
    }
    else
    {
        std::array<bool, 3> fixed {};
        auto remainingWidth = usableWidth;
        auto remainingParts = visibleCount;

        for (size_t pass = 0; pass < widths.size(); ++pass)
        {
            auto fixedOne = false;
            for (size_t index = 0; index < widths.size(); ++index)
            {
                if (! visible[index] || fixed[index])
                    continue;

                if (remainingWidth >= remainingParts * minimumWidths[index])
                    continue;

                widths[index] = minimumWidths[index];
                remainingWidth -= widths[index];
                --remainingParts;
                fixed[index] = true;
                fixedOne = true;
            }

            if (! fixedOne)
                break;
        }

        auto lastFlexible = widths.size();
        for (size_t index = 0; index < widths.size(); ++index)
            if (visible[index] && ! fixed[index])
                lastFlexible = index;

        for (size_t index = 0; index < widths.size(); ++index)
        {
            if (! visible[index] || fixed[index])
                continue;

            if (index == lastFlexible)
                widths[index] = remainingWidth;
            else
            {
                widths[index] = juce::roundToInt(static_cast<double>(remainingWidth) / remainingParts);
                remainingWidth -= widths[index];
                --remainingParts;
            }
        }
    }

    auto placed = 0;
    for (size_t index = 0; index < bounds.size(); ++index)
    {
        if (! visible[index])
            continue;
        bounds[index] = remaining.removeFromLeft(std::min(widths[index], remaining.getWidth()));
        ++placed;
        if (placed < visibleCount)
            ana::ui::gap.removeFromLeft(remaining);
    }
    return bounds;
}

void LvlsView::mouseDown(const juce::MouseEvent& event)
{
    if (event.originalComponent != this || processor.isOfflineMode()
        || processor.getLvlsProcessor().isFrozen())
        return;

    const auto* resetClick = processor.getRawParameterValue(PluginProcessor::lvlsResetClickParameterId);
    if (resetClick == nullptr || resetClick->load(std::memory_order_relaxed) < 0.5f)
        return;

    const auto parts = getPartBounds();
    if (std::any_of(parts.begin(), parts.end(),
        [&event](const auto& part) { return part.contains(event.getPosition()); }))
        processor.clearLvlsProcessor();
}

void LvlsView::timerCallback()
{
    if (!isShowing()) return;
    refreshPersistentViewState();
    auto* displayedLvls = &processor.getLvlsProcessor();
    auto displayRevision = displayedLvls->getRevision();
    std::shared_ptr<const ana::offline::AnalysisResult> analysis;
    if (processor.isOfflineMode())
    {
        if (processor.getAnalyzerPageState() != ana::AnalyzerPage::lvls)
            return;
        processor.requestOfflineAnalysis(size_t { 1 });
        analysis = processor.getAnalysisResult();
        if (analysis == nullptr || analysis->lvls == nullptr)
            return;
        displayedLvls = analysis->lvls.get();
        displayRevision = analysis->revision;
    }
    const auto offlineMode = processor.isOfflineMode();
    const auto modeChanged = displayedOffline != offlineMode;
    if (modeChanged)
    {
        displayedOffline = offlineMode;
        readoutWindowStarted = false;
        displayedRevision = std::numeric_limits<uint64_t>::max();
    }

    const auto intervalMs = juce::jlimit(0, 3000, juce::roundToInt(readParameterValue(
        processor, PluginProcessor::lvlsReadoutIntervalMsParameterId,
        ana::lvls::defaultReadoutIntervalMilliseconds)));
    const auto now = static_cast<uint32_t>(juce::Time::getMillisecondCounter());
    const auto resetEpoch = displayedLvls->getResetEpoch();
    const auto intervalChanged = intervalMs != lastReadoutIntervalMs;
    const auto resetChanged = resetEpoch != lastReadoutResetEpoch;
    const auto windowDue = ! offlineMode && intervalMs > 0 && readoutWindowStarted
        && static_cast<uint32_t>(now - readoutWindowStartMs) >= static_cast<uint32_t>(intervalMs);
    const auto selectedMeter = ana::lvls::LvlsProcessor::meterIndex(loudnessChannel, stereoInput);
    const auto channelChanged = displayedLoudnessChannel != selectedMeter;
    if (displayRevision == displayedRevision && ! intervalChanged && ! resetChanged && ! windowDue && !channelChanged)
        return;

    const auto newAudio = displayRevision != displayedRevision;
    displayedRevision = displayRevision;
    lastReadoutResetEpoch = resetEpoch;
    lastReadoutIntervalMs = intervalMs;

    displayedLoudnessChannel = selectedMeter;
    const auto values = displayedLvls->getValues(static_cast<size_t>(selectedMeter));
    if (channelChanged)
        readoutLoudnessValues = values;

    // Audio processing and meter ballistics are unaffected by the readout hold.
    peakValues = values.peakDecibels;
    rmsValues = values.rmsDecibels;
    peakHoldValues = values.peakHoldDecibels;
    momentaryLufs = values.momentaryLufs;
    shortTermLufs = values.shortTermLufs;
    integratedLufs = values.integratedLufs;

    if (offlineMode)
    {
        // Static item results: true peak / whole-duration RMS, M/S window
        // maxima and final gated I. No trailing block or running I maximum.
        readoutValues = values;
        readoutValues.peakDecibels = values.peakMaximumDecibels;
        readoutValues.peakHoldDecibels = values.peakMaximumDecibels;
        readoutValues.rmsDecibels = values.wholeRmsDecibels;
        readoutValues.rmsMaximumDecibels = values.wholeRmsDecibels;
        peakValues = values.peakMaximumDecibels;
        peakHoldValues = values.peakMaximumDecibels;
        rmsValues = values.wholeRmsDecibels;
        readoutLoudnessValues = values;
        readoutLoudnessValues.momentaryLufs = values.momentaryMaximumLufs;
        readoutLoudnessValues.shortTermLufs = values.shortTermMaximumLufs;
        readoutLoudnessValues.integratedMaximumLufs = values.integratedLufs;
        momentaryLufs = values.momentaryMaximumLufs;
        shortTermLufs = values.shortTermMaximumLufs;
        readoutWindowStarted = false;
    }
    else
    {
        // The audio thread publishes the true peak of *every* block (including
        // between GUI timer callbacks). Consume each batch into this interval.
        const auto newPeaks = displayedLvls->consumeReadoutPeakGains();
        for (size_t channel = 0; channel < pendingPeakReadoutGains.size(); ++channel)
        {
            pendingPeakReadoutGains[channel] = std::max(pendingPeakReadoutGains[channel], newPeaks[channel]);
        }
        if (intervalMs == 0)
        {
            readoutValues = values;
            readoutLoudnessValues = values;
            readoutWindowStarted = false;
            pendingPeakReadoutGains.fill(0.0f);
            readoutWindowHasAudio = false;
        }
        else if (! readoutWindowStarted || intervalChanged || resetChanged)
        {
            // Show a useful initial value immediately, then sample-and-hold
            // complete windows at the selected cadence.
            readoutValues = values;
            readoutLoudnessValues = values;
            readoutWindowStartMs = now;
            readoutWindowStarted = true;
            readoutWindowHasAudio = newAudio;
            // The new window starts now. Discard any peak maxima left over
            // from before the panel opened or while another interval was set.
            pendingPeakReadoutGains.fill(0.0f);
        }
        else
        {
            readoutWindowHasAudio = readoutWindowHasAudio || newAudio;
            if (windowDue)
            {
                if (readoutWindowHasAudio)
                {
                    readoutValues = values;
                    readoutLoudnessValues = values;
                    // PEAK is the true maximum over the whole elapsed interval,
                    // not a decaying meter value sampled at its endpoint.
                    for (size_t channel = 0; channel < pendingPeakReadoutGains.size(); ++channel)
                    {
                        readoutValues.peakDecibels[channel] = juce::Decibels::gainToDecibels(
                            std::max(pendingPeakReadoutGains[channel], 1.0e-6f),
                            ana::lvls::LvlsProcessor::minimumDecibels);
                    }
                }
                pendingPeakReadoutGains.fill(0.0f);
                readoutWindowHasAudio = false;
                readoutWindowStartMs = now;
            }
        }
    }

    peakMaximumValues = readoutValues.peakMaximumDecibels;
    rmsMaximumValues = readoutValues.rmsMaximumDecibels;
    metricsTruePeak = std::max(readoutValues.peakMaximumDecibels[0],
                               readoutValues.peakMaximumDecibels[1]);
    const auto& metricPeaks = displayedOffline ? readoutValues.peakMaximumDecibels
                                                : readoutValues.peakDecibels;
    const auto& metricRms = displayedOffline ? readoutValues.wholeRmsDecibels
                                              : readoutValues.rmsDecibels;
    metricsDifferenceReadouts = {
        formatLevelDifference(metricPeaks[0], metricPeaks[1]),
        formatLevelDifference(metricPeaks[2], metricPeaks[3]),
        formatLevelDifference(metricRms[0], metricRms[1]),
        formatLevelDifference(metricRms[2], metricRms[3])
    };
    const auto positiveHalf = readoutValues.positiveHalfWavePercent;
    halfWaveReadouts = positiveHalf >= 0.0f
        ? std::array<juce::String, 2> {
            juce::String::formatted("%06.2f", positiveHalf),
            juce::String::formatted("%06.2f", 100.0f - positiveHalf) }
        : std::array<juce::String, 2> { "---", "---" };
    halfWaveRmsDifferenceReadout = positiveHalf < 0.0f ? juce::String("---")
        : formatReadoutLevel(readoutValues.halfWaveRmsDifference);
    momentaryMaximumLufs = readoutLoudnessValues.momentaryMaximumLufs;
    shortTermMaximumLufs = readoutLoudnessValues.shortTermMaximumLufs;
    integratedMaximumLufs = readoutLoudnessValues.integratedMaximumLufs;
    loudnessRange = readoutValues.loudnessRange;
    repaint();
}

void LvlsView::setPersistentParameter(const char* parameterId, const float value)
{
    auto* parameter = processor.getActiveParameter(parameterId);
    if (parameter == nullptr)
        return;

    const auto normalised = parameter->convertTo0to1(value);
    if (juce::approximatelyEqual(parameter->getValue(), normalised))
        return;

    parameter->beginChangeGesture();
    parameter->setValueNotifyingHost(normalised);
    parameter->endChangeGesture();
}

void LvlsView::refreshPersistentViewState()
{
    const auto nextChannel = juce::jlimit(0, 2, juce::roundToInt(readParameterValue(
        processor, PluginProcessor::lvlsLoudnessChannelParameterId, 0.0f)));
    if (nextChannel != loudnessChannel)
    {
        loudnessChannel = nextChannel;
        constexpr std::array labels { "ST", "M", "S" };
        loudnessChannelButton.setButtonText(labels[static_cast<size_t>(loudnessChannel)]);
        loudnessChannelButton.setToggleState(loudnessChannel != 0, juce::dontSendNotification);
    }
    stereoInputButton.setEnabled(loudnessChannel == 0);
    const auto nextInput = juce::jlimit(0, 2, juce::roundToInt(readParameterValue(
        processor, PluginProcessor::lvlsStereoInputParameterId, 0.0f)));
    if (nextInput != stereoInput)
    {
        stereoInput = nextInput;
        constexpr std::array labels { "LR", "L", "R" };
        stereoInputButton.setButtonText(labels[static_cast<size_t>(stereoInput)]);
        stereoInputButton.setToggleState(stereoInput != 0, juce::dontSendNotification);
    }
    const auto nextShowPeak = readParameterValue(processor, PluginProcessor::lvlsPeakModeParameterId, 1.0f) >= 0.5f;
    const auto nextShowMidSide = readParameterValue(processor, PluginProcessor::lvlsMidSideModeParameterId, 0.0f) >= 0.5f;
    const auto displayChanged = showPeakLvls != nextShowPeak || showMidSideLvls != nextShowMidSide;
    showPeakLvls = nextShowPeak;
    showMidSideLvls = nextShowMidSide;
    peakModeButton.setToggleState(showPeakLvls, juce::dontSendNotification);
    rmsModeButton.setToggleState(! showPeakLvls, juce::dontSendNotification);
    peakChannelModeButton.setToggleState(showMidSideLvls, juce::dontSendNotification);
    if (displayChanged)
        repaint();
}
