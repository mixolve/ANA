#pragma once

#include <JuceHeader.h>

#if JUCE_MAC
void enableAuxiliaryMouseMoveEvents(juce::Component& window);
bool auxiliaryWindowIsUnderPointer(juce::Component& window);
void* installAuxiliaryReturnShortcut(juce::Component& window, std::function<bool()> onReturn);
void removeAuxiliaryReturnShortcut(void* monitor);
void matchAuxiliaryWindowLevel(juce::Component& window, juce::Component& owner);
void attachAuxiliaryWindowToOwner(juce::Component& window, juce::Component& owner);
void detachAuxiliaryWindowFromOwner(juce::Component& window);
void setAuxiliaryTextInputActive(juce::Component& window, bool active,
                                 void*& previousKeyWindow);
#endif
