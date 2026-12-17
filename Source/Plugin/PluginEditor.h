#pragma once

#include "Plugin/PluginProcessor.h"
#include "UI/CapturePanel.h"
#include "UI/CrayLookAndFeel.h"

namespace cray
{

class VocalFxEditor : public juce::AudioProcessorEditor
{
public:
    explicit VocalFxEditor (VocalFxProcessor&);
    ~VocalFxEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

    CapturePanel& getCapturePanel() { return capturePanel; }

private:
    CrayLookAndFeel lookAndFeel;
    CapturePanel capturePanel;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalFxEditor)
};

} // namespace cray
