#pragma once
#include <JuceHeader.h>
#include "Settings.h"
#include <functional>
#include <memory>

class AnimationArtwork final : public juce::Component, private juce::Timer
{
public:
    AnimationArtwork();
    ~AnimationArtwork() override;
    void paint(juce::Graphics& g) override;
    void resized() override;
    void setAnimationSettings(std::shared_ptr<AnimationSettings> settings);
    void mouseDown(const juce::MouseEvent&) override;
    std::function<void()> onSettingsRequested;

private:
    void timerCallback() override;
    struct Animation;
    std::unique_ptr<Animation> animation;
};
