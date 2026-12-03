#pragma once

#include "NumericValueBox.h"
#include "PointerInput.h"
#include <algorithm>
#include <utility>

namespace ana::ui
{
class SettingsSearch final : public juce::Component
{
public:
    enum class Page { main, slots, snapshots };
    struct Result
    {
        juce::String title, path;
        juce::Component::SafePointer<juce::Component> target;
        Page page = Page::main;
        bool scrollTop = false;
    };

    SettingsSearch()
    {
        input.setMultiLine(false);
        input.setReturnKeyStartsNewLine(false);
        input.setScrollbarsShown(false);
        input.setFont(makeFont().withHeight(18.0f));
        input.setJustification(juce::Justification::centred);
        input.setBorder(juce::BorderSize<int>(0));
        input.setComponentID("settings-search-input");
        input.setWantsKeyboardFocus(false);
        input.setMouseClickGrabsKeyboardFocus(false);
        input.setIndents(0, 0);
        input.setColour(juce::TextEditor::backgroundColourId, white);
        input.setColour(juce::TextEditor::textColourId, juce::Colours::transparentBlack);
        input.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        input.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
        input.setColour(juce::TextEditor::highlightColourId, juce::Colour(0xffdddddd));
        input.setColour(juce::TextEditor::highlightedTextColourId, juce::Colours::transparentBlack);
        input.setColour(juce::CaretComponent::caretColourId, background);
        input.onTextChange = [this] { refreshMatches(); };
        addAndMakeVisible(input);

        list.setScrollBarsShown(false, false, true, false);
        list.setMouseClickGrabsKeyboardFocus(false);
        list.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        list.setViewedComponent(&resultsCanvas, false);
        addChildComponent(list);
    }

    ~SettingsSearch() override
    {
        if (listenerRoot != nullptr) listenerRoot->removeMouseListener(&outsideClick);
        list.setViewedComponent(nullptr, false);
    }

    std::function<std::vector<Result>()> getCandidates;
    std::function<void(Result)> onChoose;
    std::function<void()> onLayoutChanged;
    std::function<void(bool)> onEditingChanged;

    void setEmptyLabel(const juce::String& label)
    {
        if (emptyLabel == label) return;
        emptyLabel = label;
        if (!editing) input.repaint();
    }

    bool focusSearch()
    {
        if (!isShowing() || input.hasKeyboardFocus(false)) return false;
        beginEdit();
        input.grabKeyboardFocus();
        input.selectAll();
        return true;
    }

    void finishEdit()
    {
        const auto wasEditing = std::exchange(editing, false);
        const auto hadResults = !results.empty();
        results.clear();
        selected = -1;
        resultsCanvas.setHovered(-1);
        if (listenerRoot != nullptr) listenerRoot->removeMouseListener(&outsideClick);
        listenerRoot = nullptr;
        input.setWantsKeyboardFocus(false);
        if (input.hasKeyboardFocus(false)) input.giveAwayKeyboardFocus();
        input.repaint();
        if (wasEditing && onEditingChanged) onEditingChanged(false);
        if (hadResults && onLayoutChanged) onLayoutChanged();
    }

    int displayedHeight() const
    {
        const auto rows = juce::jmin(4, static_cast<int>(results.size()));
        return rows == 0 ? controlHeight : controlHeight + 2 * gap.pixels() + rows * rowStride - gap.pixels();
    }

    void resized() override
    {
        auto area = getLocalBounds();
        input.setBounds(area.removeFromTop(controlHeight));
        const auto bounds = area.reduced(gap.pixels());
        list.setBounds(bounds);
        list.setVisible(!results.empty());
        const auto height = results.empty() ? 0 : static_cast<int>(results.size()) * rowStride - gap.pixels();
        resultsCanvas.setSize(bounds.getWidth(), height);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(square::panelBackground);
        const auto resultsBounds = getLocalBounds().withTrimmedTop(controlHeight);
        if (resultsBounds.isEmpty()) return;
        g.setColour(white);
        g.drawRect(resultsBounds, 2);
    }

    static void appendControls(std::vector<Result>& entries, juce::Component& component,
                               const juce::String& path, Page page = Page::main)
    {
        if (!component.isVisible()) return;
        auto title = component.getProperties()["searchTitle"].toString();
        if (title.isEmpty())
        {
            if (auto* numeric = dynamic_cast<NumericValueBox*>(&component))
                title = numeric->getSquareCaption();
            else if (auto* button = dynamic_cast<juce::Button*>(&component))
                title = button->getButtonText();
        }
        if (title.isNotEmpty())
        {
            title = uppercaseText(title.replaceCharacters("\n\r-", "   ").trim());
            entries.push_back({title, path + " / " + title, &component, page});
            return;
        }
        for (auto* child : component.getChildren())
            appendControls(entries, *child, path, page);
    }

    static void reveal(juce::Component& target, const juce::Component& owner)
    {
        for (auto* parent = target.getParentComponent(); parent != nullptr && parent != &owner;
             parent = parent->getParentComponent())
            if (auto* viewport = dynamic_cast<juce::Viewport*>(parent))
                if (auto* viewed = viewport->getViewedComponent())
                {
                    const auto bounds = viewed->getLocalArea(&target, target.getLocalBounds());
                    auto position = viewport->getViewPosition();
                    if (bounds.getX() < position.x) position.x = bounds.getX();
                    else if (bounds.getRight() > position.x + viewport->getViewWidth())
                        position.x = bounds.getRight() - viewport->getViewWidth();
                    if (bounds.getY() < position.y || bounds.getBottom() > position.y + viewport->getViewHeight())
                        position.y = juce::jmax(0, bounds.getCentreY() - viewport->getViewHeight() / 2);
                    viewport->setViewPosition(position);
                }
    }

private:
    static constexpr int rowStride = controlHeight + square::spacing;

    static juce::String alternateKeyboard(const juce::String& query)
    {
        const auto cyrillic = juce::String::fromUTF8("ЁЙЦУКЕНГШЩЗХЪФЫВАПРОЛДЖЭЯЧСМИТЬБЮ");
        const juce::String latin = "`QWERTYUIOP[]ASDFGHJKL;'ZXCVBNM,.";
        juce::String result;
        for (const auto character : query)
        {
            const auto cyrillicIndex = cyrillic.indexOfChar(character);
            const auto latinIndex = latin.indexOfChar(character);
            result += juce::String::charToString(cyrillicIndex >= 0 ? latin[cyrillicIndex]
                : latinIndex >= 0 ? cyrillic[latinIndex] : character);
        }
        return result;
    }

    void beginEdit()
    {
        if (editing) return;
        editing = true;
        input.setWantsKeyboardFocus(true);
        listenerRoot = getTopLevelComponent();
        if (listenerRoot != nullptr) listenerRoot->addMouseListener(&outsideClick, true);
        ++editSession;
        input.repaint();
        if (onEditingChanged) onEditingChanged(true);
        refreshMatches();
    }

    void refreshMatches()
    {
        results.clear();
        selected = -1;
        resultsCanvas.setHovered(-1);
        const auto query = uppercaseText(input.getText().trim());
        if (editing && query.isNotEmpty() && getCandidates)
        {
            const auto alternate = alternateKeyboard(query);
            for (auto candidate : getCandidates())
                if (candidate.title.contains(query) || candidate.title.contains(alternate))
                    results.push_back(std::move(candidate));
            std::stable_sort(results.begin(), results.end(), [](const auto& a, const auto& b)
            { return a.path.compareIgnoreCase(b.path) < 0; });
            if (juce::String("UP").startsWith(query) || juce::String("TOP").startsWith(query)
                || juce::String("UP").startsWith(alternate) || juce::String("TOP").startsWith(alternate))
                results.insert(results.begin(), {"UP", "ACTION / SCROLL TO TOP", {}, Page::main, true});
        }
        resized();
        list.setViewPosition(0, 0);
        if (onLayoutChanged) onLayoutChanged();
        repaint();
    }

    bool handleKey(const juce::KeyPress& key)
    {
        if (key.isKeyCode(juce::KeyPress::escapeKey)) return true;
        if (key == juce::KeyPress::returnKey)
        {
            if (!results.empty()) choose(selected < 0 ? 0 : selected);
            return true;
        }
        if (key != juce::KeyPress::upKey && key != juce::KeyPress::downKey) return false;
        if (results.empty()) return true;
        const auto last = static_cast<int>(results.size()) - 1;
        selected = key == juce::KeyPress::upKey ? (selected < 0 ? last : juce::jmax(0, selected - 1))
                                               : juce::jmin(last, selected + 1);
        const auto top = selected * rowStride;
        const auto scroll = list.getViewPositionY();
        if (top < scroll) list.setViewPosition(0, top);
        else if (top + controlHeight > scroll + list.getViewHeight())
            list.setViewPosition(0, top + controlHeight - list.getViewHeight());
        resultsCanvas.repaint();
        return true;
    }

    void choose(int index)
    {
        if (!juce::isPositiveAndBelow(index, static_cast<int>(results.size()))) return;
        auto result = results[static_cast<size_t>(index)];
        finishEdit();
        if (onChoose) onChoose(std::move(result));
    }

    void outsideMouseDown(const juce::MouseEvent& event)
    {
        auto* hit = event.originalComponent;
        if (!editing || !event.mods.isLeftButtonDown() || event.mods.isPopupMenu()
            || hit == this || isParentOf(hit) || !isEmptyEditorBackground(hit)) return;

        const auto session = editSession;
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<SettingsSearch>(this), session]
        {
            if (safe != nullptr && safe->editing && safe->editSession == session) safe->finishEdit();
        });
    }

    class Input final : public CopyPasteTextEditor
    {
    public:
        explicit Input(SettingsSearch& parent) : owner(parent) {}
        bool keyPressed(const juce::KeyPress& key) override
        { return owner.handleKey(key) || CopyPasteTextEditor::keyPressed(key); }
        void mouseDown(const juce::MouseEvent& event) override
        {
            const auto entering = !hasKeyboardFocus(false) && !event.mods.isPopupMenu();
            if (entering) owner.beginEdit();
            CopyPasteTextEditor::mouseDown(event);
            if (entering) grabKeyboardFocus();
            selectOnRelease = entering;
        }
        void mouseUp(const juce::MouseEvent& event) override
        {
            CopyPasteTextEditor::mouseUp(event);
            if (std::exchange(selectOnRelease, false) && !event.mouseWasDraggedSinceMouseDown()) selectAll();
        }
        void focusGained(FocusChangeType cause) override
        {
            CopyPasteTextEditor::focusGained(cause);
            if (!owner.editing) return;
            setColour(juce::TextEditor::highlightColourId, square::panelBackground);
            selectAll();
        }
        void focusLost(FocusChangeType cause) override
        {
            CopyPasteTextEditor::focusLost(cause);
            setColour(juce::TextEditor::highlightColourId, juce::Colour(0xffdddddd));
        }

        void paintOverChildren(juce::Graphics& g) override
        {
            CopyPasteTextEditor::paintOverChildren(g);
            if (!owner.editing)
            {
                g.fillAll(white);
                g.setColour(background);
                g.setFont(getFont());
                g.drawFittedText(uppercaseText(owner.emptyLabel), getLocalBounds().reduced(gap.pixels(), 0),
                                 juce::Justification::centred, 1, 0.8f);
                return;
            }

            const auto value = getText();
            if (value.isEmpty()) return;

            // Centre the ink vertically while using JUCE's caret and selection geometry.
            juce::Rectangle<float> nativeTextArea;
            for (const auto& area : getTextBounds({0, value.length()}))
                nativeTextArea = nativeTextArea.getUnion(area.toFloat());
            if (nativeTextArea.isEmpty()) return;

            juce::GlyphArrangement glyphs;
            glyphs.addLineOfText(getFont(), value, 0.0f, 0.0f);
            juce::Path ink;
            glyphs.createPath(ink);
            const auto inkBounds = ink.getBounds();
            if (inkBounds.isEmpty()) return;

            const auto shift = juce::AffineTransform::translation(
                nativeTextArea.getCentreX() - inkBounds.getCentreX(),
                getLocalBounds().toFloat().getCentreY() - inkBounds.getCentreY());
            const juce::Graphics::ScopedSaveState saved(g);
            g.reduceClipRegion(getLocalBounds());
            g.setColour(background);
            g.fillPath(ink, shift);

            if (hasKeyboardFocus(false))
                for (const auto& area : getTextBounds(getHighlightedRegion()))
                {
                    const juce::Graphics::ScopedSaveState clip(g);
                    g.reduceClipRegion(area);
                    g.setColour(white);
                    g.fillPath(ink, shift);
                }
        }

    private:
        SettingsSearch& owner;
        bool selectOnRelease = false;
    };

    class Canvas final : public juce::Component, private juce::Timer
    {
    public:
        explicit Canvas(SettingsSearch& parent) : owner(parent) { setMouseClickGrabsKeyboardFocus(false); }
        void paint(juce::Graphics& g) override
        {
            g.setFont(makeFont());
            for (int index = 0; index < static_cast<int>(owner.results.size()); ++index)
            {
                const juce::Rectangle<int> bounds(0, index * rowStride, getWidth(), controlHeight);
                if (!g.getClipBounds().intersects(bounds)) continue;
                const auto highlighted = index == shownHovered || index == owner.selected;
                g.setColour(highlighted ? background : white);
                g.fillRect(bounds);
                g.setColour(highlighted ? white : background);
                g.drawFittedText(owner.results[static_cast<size_t>(index)].path, bounds.reduced(gap.pixels(), 0),
                                 juce::Justification::centred, 1, 0.55f);
            }
        }
        void setHovered(int index)
        {
            if (hovered == index) return;
            hovered = index;
            stopTimer();
            if (std::exchange(shownHovered, -1) >= 0) repaint();
            if (index >= 0) startTimer(50);
        }
        void mouseEnter(const juce::MouseEvent& event) override { mouseMove(event); }
        void mouseMove(const juce::MouseEvent& event) override { setHovered(rowAt(event.getPosition())); }
        void mouseExit(const juce::MouseEvent&) override { setHovered(-1); }
        void mouseUp(const juce::MouseEvent& event) override
        { if (!event.mods.isPopupMenu() && !event.mouseWasDraggedSinceMouseDown()) owner.choose(rowAt(event.getPosition())); }

    private:
        void timerCallback() override
        {
            stopTimer();
            shownHovered = hovered;
            repaint();
        }

        int rowAt(juce::Point<int> point) const
        { return getLocalBounds().contains(point) && point.y % rowStride < controlHeight ? point.y / rowStride : -1; }
        SettingsSearch& owner;
        int hovered = -1;
        int shownHovered = -1;
    };

    class OutsideClick final : public juce::MouseListener
    {
    public:
        explicit OutsideClick(SettingsSearch& search) : owner(search) {}
        void mouseDown(const juce::MouseEvent& event) override { owner.outsideMouseDown(event); }
    private:
        SettingsSearch& owner;
    } outsideClick { *this };

    Input input { *this };
    Canvas resultsCanvas { *this };
    juce::Viewport list;
    juce::Component::SafePointer<juce::Component> listenerRoot;
    juce::String emptyLabel;
    std::vector<Result> results;
    int selected = -1;
    unsigned int editSession = 0;
    bool editing = false;
};
}
