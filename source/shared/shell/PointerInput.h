#pragma once

#include <JuceHeader.h>
#include <typeinfo>

namespace ana::ui
{
inline int hiddenValueDrags = 0;
#if JUCE_MAC
inline const juce::Identifier auxiliaryPointerInside { "ana.auxiliaryPointerInside" };
#endif

inline bool isMouseHovering(const juce::Component& component, juce::Rectangle<int> region)
{
    if (hiddenValueDrags > 0 || !component.isShowing()) return false;
   #if JUCE_MAC
    auto* top = component.getTopLevelComponent();
    const auto& properties = top->getProperties();
    if (properties.contains(auxiliaryPointerInside))
    {
        if (!bool(properties[auxiliaryPointerInside])) return false;
        const auto screen = juce::Desktop::getMousePosition();
        if (!region.contains(component.getLocalPoint(nullptr, screen))) return false;
        const auto* hit = top->getComponentAt(top->getLocalPoint(nullptr, screen));
        return hit == &component || component.isParentOf(hit);
    }
   #endif
    for (const auto& source : juce::Desktop::getInstance().getMouseSources())
    {
        if (!source.isMouse()) continue;
        const auto* captured = source.getComponentUnderMouse();
        if (source.isDragging() && juce::ModifierKeys::getCurrentModifiersRealtime().isAnyMouseButtonDown()
            && source.hasMovedSignificantlySincePressed()
            && captured != &component && !component.isParentOf(captured))
            continue;

        const auto screenPoint = source.getScreenPosition();
        const auto point = component.getLocalPoint(nullptr, screenPoint);
        if (!region.toFloat().contains(point)) continue;

        auto* root = component.getTopLevelComponent();
        if (captured != nullptr && captured->getTopLevelComponent() == root)
        {
            const auto* hit = root->getComponentAt(root->getLocalPoint(nullptr, screenPoint));
            if (hit == &component || component.isParentOf(hit)) return true;
        }
        else if (const_cast<juce::Component&>(component).reallyContains(point, true))
            return true;
    }
    return false;
}

inline bool isMouseHovering(const juce::Component& component)
{
    return isMouseHovering(component, component.getLocalBounds());
}

inline bool isEmptyEditorBackground(const juce::Component* component)
{
    return component!=nullptr && (component==component->getTopLevelComponent()
        || typeid(*component)==typeid(juce::Component)
        || dynamic_cast<const juce::Viewport*>(component)!=nullptr
        || bool(component->getProperties()["emptyEditorBackground"]));
}

inline juce::Component* componentAtPointer(juce::Component& component)
{
    auto* root=component.getTopLevelComponent();
    return root->getComponentAt(root->getLocalPoint(nullptr,juce::Desktop::getMousePosition()));
}
}
