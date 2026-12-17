#include "Plugin/PluginProcessor.h"

// The only symbol the VST3 wrapper needs. It is kept apart so the tests can link the processor alone.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter();

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new cray::VocalFxProcessor();
}
