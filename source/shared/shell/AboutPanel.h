#pragma once

#include <JuceHeader.h>

#include <functional>
#include <memory>
#include <vector>

class AboutPanel final : public juce::Component
{
public:
    AboutPanel();
    int getPreferredHeight(int width) const;

    void resized() override;

private:
    std::unique_ptr<juce::Component> webLink, licensesLink;
    std::vector<std::unique_ptr<juce::Component>> textLabels;
    std::vector<juce::Component*> contentRows;

    struct EmailCopyListener final : juce::MouseListener
    {
        void mouseUp(const juce::MouseEvent&) override
        {
            if (onClick != nullptr)
                onClick();
        }

        std::function<void()> onClick;
    };
    EmailCopyListener emailCopyListener;
};
