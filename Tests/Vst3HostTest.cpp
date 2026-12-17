#include <juce_audio_utils/juce_audio_utils.h>

#include <cstring>
#include <iostream>

/** Loads the finished .vst3 in a minimal VST3 host, as a DAW would, and checks that audio passes
    through it without a single bit changing. It does not replace testing in FL Studio and Cubase. */

namespace
{
    struct HostPlayHead : public juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (true);
            info.setTimeInSamples (position);
            info.setPpqPosition ((double) position / 24000.0);
            info.setBpm (120.0);
            return info;
        }

        std::int64_t position = 0;
    };

    int fail (const juce::String& reason)
    {
        std::cout << "FAILED: " << reason << std::endl;
        return 1;
    }

    int runTest (const juce::File& pluginFile)
    {
        std::cout << "Plugin: " << pluginFile.getFullPathName() << std::endl;

        if (! pluginFile.exists())
            return fail ("the plugin does not exist");

        juce::VST3PluginFormat format;
        juce::OwnedArray<juce::PluginDescription> types;
        format.findAllTypesForFile (types, pluginFile.getFullPathName());

        if (types.size() != 1)
            return fail ("expected one plugin in the file, found " + juce::String (types.size()));

        std::cout << "Name: " << types[0]->name << ", manufacturer: " << types[0]->manufacturerName
                  << ", version: " << types[0]->version << std::endl;

        constexpr int maximumBlockSize = 1024;
        juce::String error;
        const auto plugin = format.createInstanceFromDescription (*types[0], 48000.0, maximumBlockSize, error);

        if (plugin == nullptr)
            return fail ("it could not be loaded: " + error);

        HostPlayHead playHead;
        plugin->setPlayHead (&playHead);
        juce::Random random (7);

        for (const auto sampleRate : { 44100.0, 48000.0, 96000.0 })
        {
            plugin->setRateAndBufferSizeDetails (sampleRate, maximumBlockSize);
            plugin->prepareToPlay (sampleRate, maximumBlockSize);

            const auto numChannels = juce::jmax (plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels());

            if (numChannels != 2)
                return fail ("expected a stereo plugin, found " + juce::String (numChannels) + " channels");

            for (int i = 0; i < 500; ++i)
            {
                const auto numFrames = 1 + random.nextInt (maximumBlockSize);
                juce::AudioBuffer<float> buffer (numChannels, numFrames);

                for (int channel = 0; channel < numChannels; ++channel)
                    for (int frame = 0; frame < numFrames; ++frame)
                        buffer.setSample (channel, frame, random.nextFloat() * 4.0f - 2.0f);

                juce::AudioBuffer<float> original;
                original.makeCopyOf (buffer);
                juce::MidiBuffer midi;
                plugin->processBlock (buffer, midi);
                playHead.position += numFrames;

                for (int channel = 0; channel < numChannels; ++channel)
                    if (std::memcmp (buffer.getReadPointer (channel), original.getReadPointer (channel),
                                     sizeof (float) * (size_t) numFrames) != 0)
                        return fail ("the output differs from the input");
            }

            plugin->releaseResources();
        }

        if (plugin->getLatencySamples() != 0)
            return fail ("it reports latency");

        juce::MemoryBlock state;
        plugin->getStateInformation (state);

        if (state.isEmpty())
            return fail ("it does not save its state");

        plugin->setStateInformation (state.getData(), (int) state.getSize());
        plugin->setPlayHead (nullptr);

        std::cout << "OK: loaded, bit-identical output, no latency, state saved and restored" << std::endl;
        return 0;
    }
}

int main (int argc, char* argv[])
{
    const juce::ScopedJuceInitialiser_GUI initialiser;

    if (argc < 2)
        return fail ("usage: cray_vst3_host_test <plugin.vst3>");

    return runTest (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String (argv[1])));
}
