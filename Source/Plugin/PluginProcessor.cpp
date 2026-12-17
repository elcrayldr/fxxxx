#include "Plugin/PluginProcessor.h"

#include "Plugin/PluginEditor.h"

#include <cmath>
#include <new>

namespace cray
{

namespace
{
    constexpr int stateFormatVersion = 1;
    const juce::Identifier stateType ("CrayVocalFxStudio");
    const juce::Identifier versionProperty ("formatVersion");
    const juce::Identifier memoryProperty ("memorySeconds");

    template <typename Target, typename Source>
    std::optional<Target> convert (const juce::Optional<Source>& value) noexcept
    {
        if (value.hasValue())
            return static_cast<Target> (*value);

        return std::nullopt;
    }
}

VocalFxProcessor::VocalFxProcessor (const juce::File& folder)
    : AudioProcessor (BusesProperties().withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                                       .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      captureFolder (folder),
      parameters (*this, nullptr, stateType, createParameterLayout()),
      autoCaptureParameter (parameters.getRawParameterValue (autoCaptureId)),
      captureManager (std::make_unique<WavRegionStorage> (folder))
{
}

VocalFxProcessor::~VocalFxProcessor()
{
    // The audio has stopped. Close the take in progress; the manager finishes copying it.
    captureEngine.finishStream();
    captureEngine.setStream (nullptr);
}

juce::AudioProcessorValueTreeState::ParameterLayout VocalFxProcessor::createParameterLayout()
{
    juce::AudioProcessorValueTreeState::ParameterLayout layout;

    layout.add (std::make_unique<juce::AudioParameterBool> (
        juce::ParameterID { autoCaptureId, 1 }, "Auto Capture", true,
        juce::AudioParameterBoolAttributes().withAutomatable (false)));

    return layout;
}

//==============================================================================
void VocalFxProcessor::prepareToPlay (double sampleRate, int)
{
    const auto numChannels = getTotalNumInputChannels();
    const auto capacity = static_cast<std::int64_t> (std::llround (sampleRate * getMemorySeconds()));

    // Hosts prepare the plugin many times without changing anything. The memory must survive that.
    if (stream != nullptr
        && juce::approximatelyEqual (stream->sampleRate, sampleRate)
        && stream->audio.getNumChannels() == numChannels
        && stream->audio.getCapacityFrames() == capacity)
    {
        streamMatchesHost = true;
        captureEngine.notifyProcessingRestarted();
        return;
    }

    streamMatchesHost = false;

    // An offline render may use another sample rate. Nothing is captured while it lasts, so there is
    // no reason to throw away what the user captured before. The host prepares us again afterwards.
    if (stream != nullptr && isNonRealtime())
    {
        captureEngine.notifyProcessingRestarted();
        return;
    }

    // Release the old memory before asking for the new one. Regions being copied keep theirs.
    captureEngine.finishStream();
    captureEngine.setStream (nullptr);
    captureManager.setStream (nullptr);
    stream.reset();
    memoryUnavailable = false;

    if (numChannels <= 0 || sampleRate <= 0.0)
        return;

    try
    {
        stream = std::make_shared<CaptureStream> (sampleRate, numChannels, capacity);
    }
    catch (const std::bad_alloc&)
    {
        memoryUnavailable = true;   // The audio still passes through; the GUI shows the error.
        return;
    }

    captureEngine.setStream (stream.get());
    captureManager.setStream (stream);
    streamMatchesHost = true;
}

void VocalFxProcessor::releaseResources()
{
    // The memory is kept on purpose: the user may stop the engine and then save what was captured.
}

bool VocalFxProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto input = layouts.getMainInputChannelSet();

    return input == layouts.getMainOutputChannelSet()
        && (input == juce::AudioChannelSet::mono() || input == juce::AudioChannelSet::stereo());
}

//==============================================================================
void VocalFxProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // An offline render runs much faster than real time and would fill the memory with a second
    // copy of the song, overwriting what the user captured while working.
    capture (buffer, ! isNonRealtime());
}

void VocalFxProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    capture (buffer, false);
}

void VocalFxProcessor::capture (const juce::AudioBuffer<float>& buffer, bool captureAllowed) noexcept
{
    // The buffer is const: nothing in this function can alter what the DAW receives.
    captureEngine.setAutoCaptureEnabled (autoCaptureParameter->load (std::memory_order_relaxed) >= 0.5f);
    captureEngine.process (buffer.getArrayOfReadPointers(),
                           juce::jmin (buffer.getNumChannels(), getTotalNumInputChannels()),
                           buffer.getNumSamples(),
                           readTransport(),
                           captureAllowed && streamMatchesHost);
}

TransportInfo VocalFxProcessor::readTransport() const noexcept
{
    TransportInfo info;
    const auto* const hostPlayHead = getPlayHead();

    if (hostPlayHead == nullptr)
        return info;

    const auto position = hostPlayHead->getPosition();

    if (! position.hasValue())
        return info;

    info.available      = true;
    info.isPlaying      = position->getIsPlaying();
    info.isRecording    = position->getIsRecording();
    info.isLooping      = position->getIsLooping();
    info.projectFrame   = convert<std::int64_t> (position->getTimeInSamples());
    info.projectSeconds = convert<double> (position->getTimeInSeconds());
    info.ppqPosition    = convert<double> (position->getPpqPosition());
    info.ppqBarStart    = convert<double> (position->getPpqPositionOfLastBarStart());
    info.bpm            = convert<double> (position->getBpm());

    if (const auto signature = position->getTimeSignature(); signature.hasValue())
    {
        info.timeSigNumerator = signature->numerator;
        info.timeSigDenominator = signature->denominator;
    }

    if (const auto loop = position->getLoopPoints(); loop.hasValue())
    {
        info.loopStartPpq = loop->ppqStart;
        info.loopEndPpq = loop->ppqEnd;
    }

    return info;
}

//==============================================================================
juce::AudioProcessorEditor* VocalFxProcessor::createEditor()
{
    return new VocalFxEditor (*this);
}

void VocalFxProcessor::setMemorySeconds (double seconds)
{
    memorySeconds = juce::jlimit (minMemorySeconds, maxMemorySeconds, seconds);
}

void VocalFxProcessor::getStateInformation (juce::MemoryBlock& destination)
{
    auto state = parameters.copyState();
    state.setProperty (versionProperty, stateFormatVersion, nullptr);
    state.setProperty (memoryProperty, getMemorySeconds(), nullptr);

    if (const auto xml = state.createXml())
        copyXmlToBinary (*xml, destination);
}

void VocalFxProcessor::setStateInformation (const void* data, int size)
{
    const auto xml = getXmlFromBinary (data, size);

    if (xml == nullptr || ! xml->hasTagName (stateType.toString()))
        return;

    const auto state = juce::ValueTree::fromXml (*xml);
    setMemorySeconds (state.getProperty (memoryProperty, defaultMemorySeconds));
    parameters.replaceState (state);
}

} // namespace cray
