#include "AboutPanel.h"
#include "Theme.h"

#include <utility>
#include "MarkdownContent.h"

namespace {
class AboutTextRow final : public juce::Component,
                               public juce::SettableTooltipClient
{
public:
    explicit AboutTextRow(juce::String textIn) : text(std::move(textIn))
    {
        setOpaque(false);
        setWantsKeyboardFocus(false);
        setMouseClickGrabsKeyboardFocus(false);
    }

    void setText(const juce::String& newText)
    {
        text = newText;
        cachedWidth = -1;
        repaint();
    }

    int getPreferredHeight(const int width) const
    {
        updateLayout(width);
        return juce::jmax(ana::ui::controlHeight, juce::roundToInt(layout.getHeight()));
    }

    void paint(juce::Graphics& graphics) override
    {
        updateLayout(getWidth());
        graphics.setColour(ana::ui::white);
        layout.draw(graphics, getLocalBounds().toFloat());
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (onClick != nullptr)
            onClick();
    }

    std::function<void()> onClick;

private:
    void updateLayout(const int width) const
    {
        const auto contentWidth = juce::jmax(1, width - ana::ui::gap.pixels() * 2);

        if (cachedWidth == contentWidth)
            return;

        juce::AttributedString attributed(text);
        attributed.setFont(ana::ui::makeFont());
        attributed.setColour(ana::ui::white);
        attributed.setJustification(juce::Justification::centred);
        attributed.setWordWrap(juce::AttributedString::byWord);

        layout.createLayout(attributed, static_cast<float>(contentWidth));
        cachedWidth = contentWidth;
    }

    juce::String text;
    mutable juce::TextLayout layout;
    mutable int cachedWidth = -1;
};

}


AboutPanel::AboutPanel()
{
    setMouseClickGrabsKeyboardFocus(false);

    webLink = std::make_unique<MarkdownLinkRow>("WEB", "https://mixolve.cc/");
    licensesLink = std::make_unique<MarkdownLinkRow>("LICENSES", "ana-licenses://");
    for (auto* link : {webLink.get(), licensesLink.get()}) addAndMakeVisible(*link);

    const auto aboutText = juce::String::fromUTF8(BinaryData::about_md, BinaryData::about_mdSize);
    for (const auto& line : juce::StringArray::fromLines(aboutText))
    {
        const auto trimmed = line.trim();
        if (trimmed.isEmpty())
            continue;
        if (trimmed.startsWith("[WEB]"))
        {
            contentRows.push_back(webLink.get());
            continue;
        }
        if (trimmed.startsWith("[LICENSES]"))
        {
            contentRows.push_back(licensesLink.get());
            continue;
        }

        auto label = std::make_unique<AboutTextRow>(uppercaseText(trimmed));
        addAndMakeVisible(*label);
        if (trimmed.containsChar('@'))
        {
            juce::String address;
            for (const auto& token : juce::StringArray::fromTokens(trimmed, " \t", ""))
            {
                if (! token.containsChar('@'))
                    continue;
                address = token.trimCharactersAtStart("(").trimCharactersAtEnd("),.;:");
                break;
            }
            if (address.isNotEmpty())
            {
                label->setTooltip("CLICK TO COPY");
                label->setMouseCursor(juce::MouseCursor::PointingHandCursor);
                juce::Component::SafePointer<AboutTextRow> safeLabel(label.get());
                emailCopyListener.onClick = [safeLabel, email = address.toLowerCase(),
                                             original = trimmed, token = address]
                {
                    juce::SystemClipboard::copyTextToClipboard(email);
                    if (safeLabel == nullptr)
                        return;
                    // Monospace font: centre COPIED in the address slot so the line stays put.
                    const auto padTotal = juce::jmax(0, token.length() - juce::String("COPIED").length());
                    const auto leftPad = padTotal / 2;
                    const auto copied = juce::String::repeatedString(" ", leftPad) + "COPIED"
                        + juce::String::repeatedString(" ", padTotal - leftPad);
                    safeLabel->setText(original.replace(token, copied));
                    juce::Timer::callAfterDelay(1200, [safeLabel, original]
                    {
                        if (safeLabel != nullptr)
                            safeLabel->setText(original);
                    });
                };
                label->addMouseListener(&emailCopyListener, false);
            }
        }
        contentRows.push_back(label.get());
        textLabels.push_back(std::move(label));
    }
}

namespace
{
int getRowHeight(const juce::Component& row, int width)
{
    if (const auto* textRow = dynamic_cast<const AboutTextRow*>(&row))
        return textRow->getPreferredHeight(width);
    return ana::ui::controlHeight;
}
}

int AboutPanel::getPreferredHeight(int width) const
{
    int height = 0;
    for (const auto* row : contentRows)
        height += getRowHeight(*row, width) + ana::ui::gap.pixels();
    return juce::jmax(0, height - ana::ui::gap.pixels());
}

void AboutPanel::resized()
{
    auto bounds = getLocalBounds();
    for (auto* row : contentRows)
    {
        row->setBounds(bounds.removeFromTop(getRowHeight(*row, getWidth())));
        bounds.removeFromTop(ana::ui::gap.pixels());
    }
}
