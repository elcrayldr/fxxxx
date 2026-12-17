#pragma once

#include "Capture/CaptureEngine.h"
#include "Capture/CaptureManager.h"
#include "Storage/WavRegionStorage.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace cray
{

/** Connects the host with the capture system. The output is always identical to the input. */
class VocalFxProcessor : public juce::AudioProcessor
{
public:
    static constexpr double defaultMemorySeconds = 600.0;
    static constexpr double minMemorySeconds = 60.0;
    static constexpr double maxMemorySeconds = 1800.0;

    static constexpr auto autoCaptureId = "autoCapture";

    explicit VocalFxProcessor (const juce::File& captureFolder = WavRegionStorage::getDefaultFolder());
    ~VocalFxProcessor() override;

    //==============================================================================
    void prepareToPlay (double sampleRate, int maximumBlockSize) override;
    void releaseResources() override;
    bool isBusesLayoutSupported (const BusesLayout&) const override;

    using juce::AudioProcessor::processBlock;
    using juce::AudioProcessor::processBlockBypassed;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    void processBlockBypassed (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    //==============================================================================
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override                             { return true; }
    const juce::String getName() const override                 { return "CRAY LDR - VOCAL FX STUDIO"; }
    bool acceptsMidi() const override                           { return false; }
    bool producesMidi() const override                          { return false; }
    bool isMidiEffect() const override                          { return false; }
    double getTailLengthSeconds() const override                { return 0.0; }
    int getNumPrograms() override                               { return 1; }
    int getCurrentProgram() override                            { return 0; }
    void setCurrentProgram (int) override                       {}
    const juce::String getProgramName (int) override            { return {}; }
    void changeProgramName (int, const juce::String&) override  {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    //==============================================================================
    // Message thread.

    bool sendManualCommand (ManualCommand command)              { return captureEngine.pushCommand (command); }
    CaptureManager& getCaptureManager()                         { return captureManager; }
    juce::AudioProcessorValueTreeState& getParameters()         { return parameters; }
    juce::File getCaptureFolder() const                         { return captureFolder; }

    /** True if the computer did not have enough memory for the capture buffer. */
    bool isCaptureMemoryUnavailable() const noexcept            { return memoryUnavailable.load(); }

    /** Takes effect the next time the host prepares the plugin, and empties the memory then. */
    void setMemorySeconds (double seconds);
    double getMemorySeconds() const noexcept                    { return memorySeconds.load(); }

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();

    void capture (const juce::AudioBuffer<float>&, bool captureAllowed) noexcept;
    TransportInfo readTransport() const noexcept;

    const juce::File captureFolder;
    juce::AudioProcessorValueTreeState parameters;
    std::atomic<float>* const autoCaptureParameter;

    std::atomic<double> memorySeconds { defaultMemorySeconds };
    std::atomic<bool> memoryUnavailable { false };

    CaptureEngine captureEngine;
    CaptureManager captureManager;
    std::shared_ptr<CaptureStream> stream;   // Only replaced while the audio is not running.
    bool streamMatchesHost = false;          // Likewise. False during a render at another sample rate.

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (VocalFxProcessor)
};

} // namespace cray
