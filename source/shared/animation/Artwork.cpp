#include "Artwork.h"
#include "shared/shell/Theme.h"

#include "FrameRendering.h"
#include "ColourFilter.h"
#include <juce_opengl/juce_opengl.h>

namespace { constexpr int initialEditorWidth = 340; }

struct AnimationArtwork::Animation
{
    std::shared_ptr<AnimationSettings> settings = std::make_shared<AnimationSettings>();
    juce::OpenGLGraphicsContextCustomShader shader { burningFilmFragmentShader };
    double lastTick = juce::Time::getMillisecondCounterHiRes();
    std::atomic<double> time { juce::Random::getSystemRandom().nextDouble() * 80.0 };


    void update()
    {
        const auto now = juce::Time::getMillisecondCounterHiRes();
        const auto elapsed = juce::jlimit(0.0, 0.05, (now - lastTick) / 1000.0);
        time.store(time.load() + elapsed);
        lastTick = now;
    }
};

AnimationArtwork::AnimationArtwork() : animation(std::make_unique<Animation>())
{
    setInterceptsMouseClicks(true, false);
    startTimerHz(30);
}

AnimationArtwork::~AnimationArtwork() { stopTimer(); }
void AnimationArtwork::resized() { repaint(); }

void AnimationArtwork::timerCallback()
{
    if (! isShowing())
    {
        animation->lastTick = juce::Time::getMillisecondCounterHiRes();
        return;
    }
    animation->update();
    repaint();
}

void AnimationArtwork::paint(juce::Graphics& g)
{
    if (getWidth() <= 0 || getHeight() <= 0)
        return;
    const auto& modeSettings = animation->settings->burningFilm;
    g.fillAll(ana::ui::background);
    const auto editorWidth = getParentComponent() != nullptr ? getParentComponent()->getWidth() : initialEditorWidth;
    const auto widthFactor = static_cast<float>(juce::jmax(1, editorWidth))
        / static_cast<float>(initialEditorWidth);
    const auto effectiveScale = 2.5f * widthFactor * modeSettings.scaleFactor.load();
    // The strip is a crop of a complete canvas, rather than a vertically squeezed scene.
    const auto canvasSide = juce::jmax(320, getWidth());
    const auto canvasHeight = juce::jmax(canvasSide, juce::roundToInt(
        static_cast<float>(getHeight()) * static_cast<float>(canvasSide)
        / static_cast<float>(juce::jmax(1, getWidth()))));
    const auto coordinateScale = static_cast<float>(canvasSide) / static_cast<float>(getWidth());
    const auto cropHeight = juce::jmin(static_cast<float>(canvasHeight),
        static_cast<float>(getHeight()) * static_cast<float>(canvasSide)
            / static_cast<float>(juce::jmax(1, getWidth())));
    const auto cropOffset = (static_cast<float>(canvasHeight) - cropHeight) * modeSettings.cropY.load();
    if (auto* context = juce::OpenGLContext::getCurrentContext())
    {
        const auto timeSnapshot = animation->time.load();
        const auto renderingScale = static_cast<float>(context->getRenderingScale());
        const auto origin = context->getTargetComponent()->getLocalPoint(this, juce::Point<int>());
        const AnimationColourFilter filter(modeSettings.colour.load());
        const auto time = static_cast<float>(timeSnapshot);
        const auto burnSpeed = juce::jmax(.001f, modeSettings.speed.load() * 2.0f);
        const auto glow = modeSettings.glow.load(), patternScale = effectiveScale;
        paintBurningFilmFrame(g, animation->shader,
            { getLocalBounds(), renderingScale, origin, canvasSide, canvasHeight, coordinateScale, cropOffset,
              filter, time, burnSpeed, glow, patternScale });
    }
}

void AnimationArtwork::setAnimationSettings(std::shared_ptr<AnimationSettings> settings)
{
    animation->settings = std::move(settings);
    repaint();
}
void AnimationArtwork::mouseDown(const juce::MouseEvent& event)
{
    if (event.mods.isPopupMenu() && onSettingsRequested)
        onSettingsRequested();
}
