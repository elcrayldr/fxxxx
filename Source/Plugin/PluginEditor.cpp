#include "Plugin/PluginEditor.h"

namespace cray
{

VocalFxEditor::VocalFxEditor (VocalFxProcessor& processorToUse)
    : AudioProcessorEditor (processorToUse), capturePanel (processorToUse)
{
    setLookAndFeel (&lookAndFeel);
    addAndMakeVisible (capturePanel);
    setResizable (true, true);
    setResizeLimits (820, 520, 1800, 1200);
    setSize (980, 620);
}

VocalFxEditor::~VocalFxEditor()
{
    setLookAndFeel (nullptr);
}

void VocalFxEditor::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
}

void VocalFxEditor::resized()
{
    capturePanel.setBounds (getLocalBounds());
}

} // namespace cray
