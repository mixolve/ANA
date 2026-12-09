#pragma once

#include "Theme.h"
#include "ValueRange.h"
#include "PointerInput.h"
#include "ValueDragCursor.h"
#include <limits>

namespace ana::ui::square
{
inline constexpr int size = 80;
inline constexpr int spacing = 8;
inline constexpr int columns = 6;
inline constexpr int minimumSettingsColumns = 3;
inline constexpr int maximumSettingsColumns = 12;
inline const juce::Identifier settingsColumnsKey { "ana.settings.columns" };
inline int settingsColumns(const juce::ValueTree& state)
{
    return juce::jlimit(minimumSettingsColumns, maximumSettingsColumns,
        int(state.getProperty(settingsColumnsKey, columns)));
}
inline constexpr int gridWidth(int count) { return count * (size + spacing) - spacing; }
inline constexpr int innerGap = 2;
inline constexpr int edgeInset = innerGap + 1;
inline constexpr int standardTextHeight = 44;
inline constexpr int indicatorSize = (size - standardTextHeight) / 2 - edgeInset - innerGap;
inline constexpr int contentWidth = columns * size + (columns - 1) * spacing;
inline constexpr int windowWidth = contentWidth + 4 * spacing + 40;
inline const juce::Colour panelBackground { 0xff666666 };
inline const juce::Colour disabled { 0xff888888 };
inline juce::Rectangle<int> rail(juce::Rectangle<int> bounds)
{
    return bounds.reduced(edgeInset).withHeight(indicatorSize);
}

inline juce::Rectangle<int> textBounds(juce::Rectangle<int> bounds, bool hasRail, bool hasFooter = false)
{
    auto text = bounds.reduced(edgeInset);
    if (hasRail) text.removeFromTop(indicatorSize + innerGap);
    if (hasFooter) text.removeFromBottom(indicatorSize + innerGap);
    return text;
}

class CaptionClock
{
public:
    double elapsed(const juce::String& text)
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        if (text != lastText)
        {
            lastText = text;
            startedAt = now;
        }
        return (now - startedAt) * 0.001;
    }

private:
    juce::String lastText;
    double startedAt = 0.0;
};

inline bool drawCaption(juce::Graphics& g, const juce::String& source, juce::Rectangle<int> bounds,
                        double elapsed = 0.0)
{
    const juce::Graphics::ScopedSaveState saved(g);
    if (bounds.isEmpty() || !g.reduceClipRegion(bounds)) return false;

    auto text = uppercaseText(source.trim()).replaceCharacter('\r', ' ');
    const auto explicitLines = source.containsChar('\n');
    const auto compound = !explicitLines && text.indexOfChar('-') > 0;
    bool containsLetters = false;
    for (const auto character : text)
        containsLetters = containsLetters || juce::CharacterFunctions::isLetter(character);
    if (compound && containsLetters)
    {
        for (int index = 1; index < text.length(); ++index)
            if (text[index] == '-' && !(index + 1 < text.length()
                && (juce::CharacterFunctions::isDigit(text[index + 1]) || text[index + 1] == '.')
                && (juce::CharacterFunctions::isWhitespace(text[index - 1]) || text[index - 1] == '-')))
                text = text.replaceSection(index, 1, " ");
    }

    const auto font = makeFont();
    const auto lineHeight = juce::jmax(1, juce::roundToInt(font.getHeight()));
    const auto maxLines = juce::jlimit(1, 2, bounds.getHeight() / lineHeight);
    const auto words = juce::StringArray::fromTokens(text, " ", "");
    if (text != "L TO R" && !explicitLines && maxLines > 1 && words.size() > 1
        && (compound || getTextPixelWidth(font, text) > bounds.getWidth()))
    {
        int splitAt = 1, bestWidth = std::numeric_limits<int>::max();
        for (int split = 1; split < words.size(); ++split)
        {
            const auto width = juce::jmax(getTextPixelWidth(font, words.joinIntoString(" ", 0, split)),
                getTextPixelWidth(font, words.joinIntoString(" ", split)));
            if (width < bestWidth) { bestWidth = width; splitAt = split; }
        }
        text = words.joinIntoString(" ", 0, splitAt) + "\n" + words.joinIntoString(" ", splitAt);
    }
    const auto lines = juce::StringArray::fromLines(text);
    const auto count = juce::jmin(maxLines, lines.size());
    auto y = bounds.getCentreY() - count * lineHeight / 2;
    bool scrolling = false;
    g.setFont(font);
    for (int line = 0; line < count; ++line)
    {
        scrolling = drawLoopingText(g, lines[line], bounds.withY(y).withHeight(lineHeight), font,
            juce::Justification::centred, elapsed, true) || scrolling;
        y += lineHeight;
    }
    return scrolling;
}

inline void paintBody(juce::Graphics& g, juce::Rectangle<int> bounds)
{
    g.setColour(dark); g.fillRect(bounds);
    g.setColour(light); g.drawRect(bounds, 1);
}

inline void paintTextButton(juce::Graphics& g, juce::Rectangle<int> bounds,
                            bool hovering, bool pressed, bool enabled)
{
    g.setColour(!enabled ? disabled : pressed ? white : hovering ? panelBackground : light);
    g.fillRect(bounds);
    g.setColour(enabled && hovering && !pressed ? white : background);
}

inline bool drawEmbeddedButtonText(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> bounds,
                                   juce::Colour colour, bool fitWidth = false)
{
    const auto zone = bounds.reduced(1).toFloat();
    if (zone.isEmpty()) return false;
    g.setColour(colour);
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(makeFont(), text.trim(), 0.0f, 0.0f);
    juce::Path ink;
    glyphs.createPath(ink);
    const auto shape = ink.getBounds();
    if (!shape.isEmpty())
    {
        juce::GlyphArrangement reference;
        reference.addLineOfText(makeFont(), "H", 0.0f, 0.0f);
        juce::Path capInk;
        reference.createPath(capInk);
        const auto cap = capInk.getBounds();
        if (cap.isEmpty()) return false;
        const auto heightScale = zone.getHeight() / cap.getHeight();
        const auto scale = fitWidth ? juce::jmin(heightScale, zone.getWidth() / shape.getWidth()) : heightScale;
        const auto width = shape.getWidth() * scale;
        const auto overflow = !fitWidth && width > zone.getWidth();
        const auto period = width + 8.0f;
        const auto offset = overflow ? float(std::fmod(juce::Time::getMillisecondCounterHiRes() * 0.024, double(period))) : 0.0f;
        const auto x = overflow ? zone.getX() - offset : zone.getCentreX() - width * 0.5f;
        const auto y = zone.getCentreY() - cap.getCentreY() * scale;
        const juce::Graphics::ScopedSaveState saved(g);
        g.reduceClipRegion(bounds.reduced(1));
        g.fillPath(ink, juce::AffineTransform::scale(scale).translated(x - shape.getX() * scale, y));
        if (overflow)
        {
            g.fillPath(ink, juce::AffineTransform::scale(scale).translated(x + period - shape.getX() * scale, y));
            return true;
        }
    }
    return false;
}

inline juce::Rectangle<int> footerBounds(juce::Rectangle<int> bounds)
{
    return bounds.reduced(edgeInset).removeFromBottom(indicatorSize);
}

inline const juce::Identifier invertShowProperty { "ana.settings.invertShow" };

inline bool isShowInverted(const juce::Component& component)
{
    for (auto* parent = component.getParentComponent(); parent != nullptr; parent = parent->getParentComponent())
        if (parent->getProperties().contains(invertShowProperty))
            return bool(parent->getProperties()[invertShowProperty]);
    return false;
}

inline juce::Rectangle<int> marker(juce::Rectangle<int> bounds, double position)
{
    const auto track = rail(bounds);
    const auto x = track.getX() + juce::roundToInt((track.getWidth() - track.getHeight())
        * juce::jlimit(0.0, 1.0, position));
    return { x, track.getY(), track.getHeight(), track.getHeight() };
}

// AVA: the moving marker doubles as a one-click reset button, except for
// binary/two-position parameters (which have no reset handle).
inline bool supportsHandleReset(const juce::Slider& slider, int choiceCount)
{
    if (choiceCount == 2 || slider.getMaximum() <= slider.getMinimum()) return false;
    const auto range = slider.getNormalisableRange();
    return !(choiceCount == 0 && range.interval > 0.0 && range.end > range.start
        && range.end - range.start <= range.interval * (1.0 + 1.0e-6));
}

inline bool pointerOver(const juce::Component& component, juce::Rectangle<int> bounds)
{
    return !component.isCurrentlyBlockedByAnotherModalComponent() && isMouseHovering(component, bounds);
}

class Hover final : private juce::MouseListener, private juce::Timer
{
public:
    explicit Hover(juce::Component& owner, bool delayExit = false) : component(owner), retainOnExit(delayExit)
    { component.addMouseListener(this, true); }
    ~Hover() override { component.removeMouseListener(this); }

    bool ready(bool enabled = true)
    {
        return ready(component.getLocalBounds(), enabled);
    }

    bool ready(juce::Rectangle<int> bounds, bool enabled)
    {
        region = bounds;
        canHover = enabled;
        update();
        return shown;
    }

private:
    void update()
    {
        if (!canHover || !component.isEnabled() || !component.isShowing()
            || hiddenValueDrags > 0 || component.isCurrentlyBlockedByAnotherModalComponent())
        {
            requested = shown = false;
            eventInside = false;
            stopTimer();
            return;
        }
        auto eventIsCurrent = eventInside && nativePositionAtEvent == juce::Desktop::getMousePosition();
       #if JUCE_MAC
        if (component.getTopLevelComponent()->getProperties().contains(auxiliaryPointerInside))
            eventIsCurrent = false;
       #endif
        const auto hovering = eventIsCurrent ? region.toFloat().contains(eventPosition)
                                             : pointerOver(component, region);
        if (hovering == requested) return;
        requested = hovering;
        if (!hovering && !retainOnExit)
        {
            shown = false;
            stopTimer();
        }
        else if (shown != requested) startTimer(50);
        else stopTimer();
    }
    void pointerChanged(const juce::MouseEvent& event, bool inside)
    {
        if (!event.source.isMouse()) return;
        eventInside = inside;
        nativePositionAtEvent = juce::Desktop::getMousePosition();
        eventPosition = event.getEventRelativeTo(&component).position;
        update();
        component.repaint();
    }
    void mouseEnter(const juce::MouseEvent& event) override { pointerChanged(event, true); }
    void mouseMove(const juce::MouseEvent& event) override { pointerChanged(event, true); }
    void mouseExit(const juce::MouseEvent& event) override { pointerChanged(event, false); }
    void mouseUp(const juce::MouseEvent& event) override { pointerChanged(event, false); }
    void timerCallback() override
    {
        stopTimer();
        update();
        if (!isTimerRunning()) shown = requested;
        component.repaint();
    }

    juce::Component& component;
    juce::Rectangle<int> region;
    juce::Point<float> eventPosition;
    juce::Point<int> nativePositionAtEvent;
    const bool retainOnExit;
    bool eventInside = false;
    bool canHover = false;
    bool requested = false;
    bool shown = false;
};

// Keep the reset marker's 1px outline fixed in all states. Only the
// interior and glyph change on hover/press; the R is 2px smaller.
inline void paintResetHandle(juce::Graphics& g, juce::Rectangle<int> bounds,
                             bool hovered, bool pressed)
{
    g.setColour(light);
    g.fillRect(bounds);
    g.setColour(pressed ? white : hovered ? panelBackground : light);
    g.fillRect(bounds.reduced(1));
    drawEmbeddedButtonText(g, "R", bounds.reduced(1),
                           hovered && !pressed ? white : background);
}

inline void paintRail(juce::Graphics& g, juce::Rectangle<int> bounds, double position, bool enabled,
                      bool interacting, bool marked)
{
    const auto track = rail(bounds);
    if (marked)
    {
        g.setColour(white);
        g.fillRect(track.getX(), track.getCentreY() - 1, track.getWidth(), 2);
    }
    else
    {
        g.setColour(light);
        g.fillRect(track.toFloat().withY(track.toFloat().getCentreY() - 0.5f).withHeight(1.0f));
    }
    // AVA: the upper potentiometer marker is a position indicator, not a
    // hoverable button. Its optional R reset is handled on mouse-up only.
    g.setColour(enabled && interacting ? white : marked ? white : enabled ? light : disabled);
    g.fillRect(marker(bounds, position));
}

// Lock to one drag axis; Shift fine-adjusts using the same travel scale.
class Drag final
{
public:
    ~Drag() { end(false); }
    void begin(juce::Slider& slider, int count, double unitStep = 0.0, double scale = 1.0,
               bool releaseToCommit = false)
    {
        end(false); target = &slider; choices = count;
        position = ValueRange::rangePosition(slider);
        dragUnitStep = unitStep; dragScale = scale; startValue = slider.getValue(); unitTravel = 0.0;
        commitDiscreteOnRelease = releaseToCommit && count > 1;
        distance = 0.0; axis = 0; moved = false;
    }
    bool active() const { return target != nullptr; }
    bool wasDragged() const { return moved; }
    double visualPosition() const { return position; }
    void drag(const juce::MouseEvent& event, int travel)
    {
        if (!active()) return;
        const auto offset = event.position - event.mouseDownPosition;
        if (axis == 0)
        {
            if (juce::jmax(std::abs(offset.x), std::abs(offset.y)) < 3.0f) return;
            axis = std::abs(offset.x) >= std::abs(offset.y) ? 1 : 2;
            distance = axis == 1 ? double(offset.x) : -double(offset.y);
        }
        const auto next = axis == 1 ? double(offset.x) : -double(offset.y);
        const auto previousDistance = distance;
        const auto increment = (next - distance) * dragScale * (event.mods.isShiftDown() ? 0.1 : 1.0)
            / (2.0 * juce::jmax(1, travel));
        distance = next;
        if (!moved)
        {
            moved = true;
            cursor.hold(event);
            gesture = std::make_unique<juce::Slider::ScopedDragNotification>(*target);
        }
        if (choices > 2)
        {
            const auto period = double(choices) / double(choices - 1);
            position = std::fmod(position + increment, period);
            if (position < 0.0) position += period;
        }
        else position = juce::jlimit(0.0, 1.0, position + increment);
        if (choices > 1)
        {
            const auto index=juce::roundToInt(position*(choices-1))%choices;
            if (!commitDiscreteOnRelease)
                target->setValue(target->proportionOfLengthToValue(double(index)/(choices-1)),juce::sendNotificationSync);
        }
        else if (dragUnitStep > 0.0)
        {
            // Fine-adjusted numeric parameters (SLOPE): the configured unit
            // step is applied directly; the host parameter supplies quantisation.
            unitTravel += (next - previousDistance) * (event.mods.isShiftDown() ? 0.1 : 1.0);
            target->setValue(startValue + unitTravel * dragUnitStep, juce::sendNotificationSync);
            position = ValueRange::rangePosition(*target);
        }
        else target->setValue(ValueRange::valueAt(*target, position), juce::sendNotificationSync);
    }
    void end(bool commit)
    {
        if (commit && target != nullptr && moved && choices > 1)
        {
            const auto index = juce::roundToInt(position * (choices - 1)) % choices;
            target->setValue(target->proportionOfLengthToValue(double(index) / (choices - 1)), juce::sendNotificationSync);
        }
        gesture.reset(); target = nullptr;
        cursor.end();
        commitDiscreteOnRelease = false;
    }
private:
    juce::Component::SafePointer<juce::Slider> target;
    std::unique_ptr<juce::Slider::ScopedDragNotification> gesture;
    double position = 0.0, distance = 0.0;
    double dragUnitStep = 0.0, startValue = 0.0, unitTravel = 0.0;
    double dragScale = 1.0;
    int axis = 0, choices = 0;
    bool moved = false, commitDiscreteOnRelease = false;
    ValueDragCursor cursor;
};
}
