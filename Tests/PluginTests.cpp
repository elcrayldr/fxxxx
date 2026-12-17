#include "TestFramework.h"
#include "TestHelpers.h"
#include "WindowsFileLock.h"

#include "Plugin/PluginEditor.h"
#include "Plugin/PluginProcessor.h"

#include <cstring>
#include <iostream>

using cray::ManualCommand;
using cray::RegionState;
using cray::VocalFxProcessor;

namespace
{
    constexpr int blockSize = 512;

    struct TestPlayHead : public juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setIsPlaying (playing);
            info.setTimeInSamples (position);
            info.setTimeInSeconds ((double) position / test::sampleRate);
            info.setPpqPosition ((double) position / 24000.0);
            info.setBpm (120.0);
            info.setTimeSignature (TimeSignature { 4, 4 });
            return info;
        }

        bool playing = false;
        std::int64_t position = 0;
    };

    struct TemporaryFolder
    {
        TemporaryFolder()
            : folder (juce::File::getSpecialLocation (juce::File::tempDirectory)
                          .getChildFile ("cray-vocal-fx-tests-" + juce::Uuid().toString()))
        {
        }

        ~TemporaryFolder() { folder.deleteRecursively(); }

        const juce::File folder;
    };

    /** A processor driven like a DAW would, which checks that every block comes out untouched. */
    struct ProcessorRig
    {
        ProcessorRig()
        {
            processor.setMemorySeconds (60.0);
            processor.setPlayHead (&playHead);
            prepare();
        }

        ~ProcessorRig() { processor.setPlayHead (nullptr); }

        void prepare()
        {
            processor.setRateAndBufferSizeDetails (test::sampleRate, blockSize);
            processor.prepareToPlay (test::sampleRate, blockSize);
        }

        bool block (bool bypassed = false)
        {
            juce::AudioBuffer<float> buffer (processor.getTotalNumInputChannels(), blockSize);

            for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
                for (int i = 0; i < blockSize; ++i)
                    buffer.setSample (channel, i, random.nextFloat() * 4.0f - 2.0f);   // Beyond 0 dBFS too.

            buffer.setSample (0, 0, -0.0f);
            buffer.setSample (0, 1, 1.0e-42f);      // A denormal number.

            juce::AudioBuffer<float> original;
            original.makeCopyOf (buffer);
            juce::MidiBuffer midi;

            if (bypassed)
                processor.processBlockBypassed (buffer, midi);
            else
                processor.processBlock (buffer, midi);

            if (playHead.playing)
                playHead.position += blockSize;

            for (int channel = 0; channel < buffer.getNumChannels(); ++channel)
            {
                if (std::memcmp (buffer.getReadPointer (channel), original.getReadPointer (channel),
                                 sizeof (float) * (size_t) blockSize) != 0)
                    return false;

                auto& history = sent[(size_t) channel];
                history.insert (history.end(), original.getReadPointer (channel),
                                original.getReadPointer (channel) + blockSize);
            }

            return true;
        }

        bool blocks (int count)
        {
            bool identical = true;

            for (int i = 0; i < count; ++i)
                identical = block() && identical;

            return identical;
        }

        TemporaryFolder temporary;
        TestPlayHead playHead;
        VocalFxProcessor processor { temporary.folder };
        juce::Random random { 1234 };
        std::array<std::vector<float>, 2> sent;
    };

    std::unique_ptr<juce::AudioFormatReader> openWav (const juce::File& file)
    {
        juce::WavAudioFormat format;
        auto stream = file.createInputStream();

        if (stream == nullptr)
            return nullptr;

        return std::unique_ptr<juce::AudioFormatReader> (format.createReaderFor (stream.release(), true));
    }

    cray::RegionDescription describeTestRegion (const juce::AudioBuffer<float>& audio)
    {
        cray::AudioHash hash;
        hash.update (audio.getArrayOfReadPointers(), audio.getNumChannels(), audio.getNumSamples());

        cray::RegionDescription region;
        region.id = "0123456789abcdef";
        region.name = "Palabra: \xC3\xB1 / prueba";      // Accents and characters not allowed in file names.
        region.sampleRate = 44100.0;
        region.numChannels = audio.getNumChannels();
        region.numFrames = audio.getNumSamples();
        region.contentHash = hash.get();
        region.metadataComplete = true;
        return region;
    }

    cray::FinaliseStatus finaliseCompletely (cray::RegionSink& sink, const cray::RegionDescription& region,
                                             std::string& location, std::string& error)
    {
        for (;;)
            if (const auto status = sink.finalise (region, location, error); status != cray::FinaliseStatus::inProgress)
                return status;
    }

    juce::AudioBuffer<float> makeNoise (int numChannels, int numFrames)
    {
        juce::Random random (99);
        juce::AudioBuffer<float> audio (numChannels, numFrames);

        for (int channel = 0; channel < numChannels; ++channel)
            for (int i = 0; i < numFrames; ++i)
                audio.setSample (channel, i, random.nextFloat() * 6.0f - 3.0f);

        return audio;
    }
}

//==============================================================================
TEST_CASE ("processor", "the output is bit-identical to the input in every state")
{
    ProcessorRig rig;
    CHECK (rig.blocks (20));

    rig.playHead.playing = true;
    CHECK (rig.blocks (100));

    CHECK (rig.processor.sendManualCommand (ManualCommand::record));
    CHECK (rig.blocks (20));
    CHECK (rig.processor.sendManualCommand (ManualCommand::pause));
    CHECK (rig.blocks (20));
    CHECK (rig.processor.sendManualCommand (ManualCommand::stop));
    CHECK (rig.blocks (20));

    CHECK (rig.block (true));      // Bypass.
    CHECK_EQ (rig.processor.getLatencySamples(), 0);
    CHECK (rig.processor.getTailLengthSeconds() <= 0.0);
}

TEST_CASE ("processor", "bus layouts")
{
    TemporaryFolder temporary;
    VocalFxProcessor processor (temporary.folder);
    const auto mono = juce::AudioChannelSet::mono();
    const auto stereo = juce::AudioChannelSet::stereo();

    const auto isSupported = [&] (const juce::AudioChannelSet& input, const juce::AudioChannelSet& output)
    {
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (input);
        layout.outputBuses.add (output);
        return processor.checkBusesLayoutSupported (layout);
    };

    CHECK (isSupported (mono, mono));
    CHECK (isSupported (stereo, stereo));
    CHECK (! isSupported (mono, stereo));
    CHECK (! isSupported (stereo, mono));
    CHECK (! isSupported (juce::AudioChannelSet::create5point1(), juce::AudioChannelSet::create5point1()));
}

TEST_CASE ("processor", "preparing again without changes keeps the memory")
{
    ProcessorRig rig;
    rig.playHead.playing = true;
    rig.blocks (50);
    rig.processor.releaseResources();
    rig.prepare();
    rig.blocks (50);

    auto view = rig.processor.getCaptureManager().getView();
    CHECK_EQ (view.writtenFrames, 100 * blockSize);
    CHECK (view.passes.size() == 2);      // Audio may be missing in between, so they are not joined.

    // A different sample rate does need a new memory.
    rig.processor.setRateAndBufferSizeDetails (96000.0, blockSize);
    rig.processor.prepareToPlay (96000.0, blockSize);
    view = rig.processor.getCaptureManager().getView();
    CHECK_EQ (view.writtenFrames, 0);
    CHECK_EQ (view.capacityFrames, 96000 * 60);
}

TEST_CASE ("processor", "the default memory lasts ten minutes")
{
    TemporaryFolder temporary;
    VocalFxProcessor processor (temporary.folder);
    processor.setRateAndBufferSizeDetails (test::sampleRate, blockSize);
    processor.prepareToPlay (test::sampleRate, blockSize);
    CHECK (! processor.isCaptureMemoryUnavailable());
    CHECK_EQ (processor.getCaptureManager().getView().capacityFrames, 48000 * 600);
}

TEST_CASE ("processor", "an offline render does not fill the memory")
{
    ProcessorRig rig;
    rig.playHead.playing = true;
    rig.blocks (10);
    rig.processor.setNonRealtime (true);
    CHECK (rig.blocks (10));
    rig.processor.setNonRealtime (false);
    CHECK_EQ (rig.processor.getCaptureManager().getView().writtenFrames, 10 * blockSize);
}

TEST_CASE ("processor", "an offline render at another sample rate keeps the memory")
{
    ProcessorRig rig;
    rig.playHead.playing = true;
    rig.blocks (10);

    rig.processor.setNonRealtime (true);
    rig.processor.setRateAndBufferSizeDetails (96000.0, blockSize);
    rig.processor.prepareToPlay (96000.0, blockSize);
    CHECK (rig.blocks (10));

    rig.processor.setNonRealtime (false);
    rig.prepare();
    CHECK (rig.blocks (10));

    const auto view = rig.processor.getCaptureManager().getView();
    CHECK_EQ (view.writtenFrames, 20 * blockSize);
    CHECK (std::abs (view.sampleRate - test::sampleRate) < 1.0e-9);
    CHECK (view.passes.size() == 2);
}

TEST_CASE ("processor", "the settings are saved with the project")
{
    TemporaryFolder temporary;
    juce::MemoryBlock state;

    {
        VocalFxProcessor processor (temporary.folder);
        processor.setMemorySeconds (300.0);
        processor.getParameters().getParameter (VocalFxProcessor::autoCaptureId)->setValueNotifyingHost (0.0f);
        processor.getStateInformation (state);
    }

    VocalFxProcessor processor (temporary.folder);
    CHECK (processor.getParameters().getRawParameterValue (VocalFxProcessor::autoCaptureId)->load() > 0.5f);
    processor.setStateInformation (state.getData(), (int) state.getSize());
    CHECK (processor.getParameters().getRawParameterValue (VocalFxProcessor::autoCaptureId)->load() < 0.5f);
    CHECK (std::abs (processor.getMemorySeconds() - 300.0) < 1.0e-9);

    // Damaged data must not change anything.
    const char garbage[] = "this is not a saved state";
    processor.setStateInformation (garbage, (int) sizeof (garbage));
    CHECK (std::abs (processor.getMemorySeconds() - 300.0) < 1.0e-9);
}

TEST_CASE ("processor", "a manual take ends up as an identical WAV file")
{
    ProcessorRig rig;
    rig.playHead.playing = true;
    rig.blocks (7);
    rig.processor.sendManualCommand (ManualCommand::record);
    rig.blocks (200);
    rig.processor.sendManualCommand (ManualCommand::stop);
    rig.blocks (1);

    auto& manager = rig.processor.getCaptureManager();
    REQUIRE (test::waitUntil ([&]
    {
        const auto regions = manager.getView().regions;
        return regions.size() == 1 && regions[0].state == RegionState::isProtected;
    }));

    const juce::File file (juce::String::fromUTF8 (manager.getView().regions[0].location.c_str()));
    const auto reader = openWav (file);
    REQUIRE (reader != nullptr);

    constexpr int total = 200 * blockSize;
    CHECK_EQ (reader->lengthInSamples, total);
    CHECK_EQ ((int) reader->numChannels, 2);
    CHECK_EQ ((int) reader->bitsPerSample, 32);
    CHECK (reader->usesFloatingPointData);
    CHECK (std::abs (reader->sampleRate - test::sampleRate) < 1.0e-9);

    juce::AudioBuffer<float> audio (2, total);
    REQUIRE (reader->read (audio.getArrayOfWritePointers(), 2, 0, total));

    for (int channel = 0; channel < 2; ++channel)
        CHECK (std::memcmp (audio.getReadPointer (channel), rig.sent[(size_t) channel].data() + 7 * blockSize,
                            sizeof (float) * (size_t) total) == 0);

    const auto metadata = juce::JSON::parse (file.withFileExtension ("json"));
    CHECK_EQ ((int) metadata["formatVersion"], cray::WavRegionStorage::metadataFormatVersion);
    CHECK_EQ ((int) metadata["numFrames"], total);
    REQUIRE (metadata["slices"].size() == 1);
    CHECK_EQ ((int) metadata["slices"][0]["transport"]["projectFrame"], 7 * blockSize);
}

//==============================================================================
TEST_CASE ("storage", "a stored region can be read back exactly")
{
    for (const auto numChannels : { 1, 2 })
    {
        TemporaryFolder temporary;
        cray::WavRegionStorage storage (temporary.folder);
        const auto audio = makeNoise (numChannels, 50000);
        const auto region = describeTestRegion (audio);

        std::string error, location;
        auto sink = storage.open (region, error);
        REQUIRE (sink != nullptr);
        REQUIRE (sink->append (audio.getArrayOfReadPointers(), audio.getNumSamples(), error));
        REQUIRE (finaliseCompletely (*sink, region, location, error) == cray::FinaliseStatus::succeeded);
        sink.reset();

        const juce::File file (juce::String::fromUTF8 (location.c_str()));
        CHECK (file.existsAsFile());
        CHECK (file.withFileExtension ("json").existsAsFile());
        CHECK_EQ (temporary.folder.getNumberOfChildFiles (juce::File::findFiles, "*.part"), 0);
    }
}

TEST_CASE ("storage", "an incomplete or altered copy is never accepted")
{
    TemporaryFolder temporary;
    cray::WavRegionStorage storage (temporary.folder);
    const auto audio = makeNoise (2, 10000);
    std::string error, location;

    auto missingFrames = describeTestRegion (audio);
    missingFrames.numFrames += 1;
    auto wrongContent = describeTestRegion (audio);
    wrongContent.contentHash ^= 1;

    for (const auto& region : { missingFrames, wrongContent })
    {
        error.clear();
        auto sink = storage.open (region, error);
        REQUIRE (sink != nullptr);
        REQUIRE (sink->append (audio.getArrayOfReadPointers(), audio.getNumSamples(), error));
        CHECK (finaliseCompletely (*sink, region, location, error) == cray::FinaliseStatus::failed);
        CHECK (! error.empty());
        sink.reset();
        CHECK_EQ (temporary.folder.getNumberOfChildFiles (juce::File::findFiles, "*.wav"), 0);

        // It may be the only copy of a recording, so it is left there and its place is reported.
        const juce::File leftover (juce::String::fromUTF8 (location.c_str()));
        CHECK (leftover.hasFileExtension ("part") && leftover.existsAsFile());
    }
}

TEST_CASE ("storage", "a copy abandoned before it ends leaves nothing behind")
{
    TemporaryFolder temporary;
    cray::WavRegionStorage storage (temporary.folder);
    const auto audio = makeNoise (2, 1000);
    std::string error;
    auto sink = storage.open (describeTestRegion (audio), error);
    REQUIRE (sink != nullptr);
    REQUIRE (sink->append (audio.getArrayOfReadPointers(), audio.getNumSamples(), error));
    sink.reset();
    CHECK_EQ (temporary.folder.getNumberOfChildFiles (juce::File::findFiles), 0);
}

TEST_CASE ("storage", "what was written before the disk failed can be saved")
{
    TemporaryFolder temporary;
    cray::WavRegionStorage storage (temporary.folder);
    const auto audio = makeNoise (2, 3000);
    const auto* const* const channels = audio.getArrayOfReadPointers();

    auto region = describeTestRegion (audio);
    std::string error, location;
    auto sink = storage.open (region, error);
    REQUIRE (sink != nullptr);

    // Small pieces, as in a live take: none of them may be waiting in a buffer when the disk fails.
    for (int start = 0; start < 2000; start += 100)
    {
        const float* const piece[] { channels[0] + start, channels[1] + start };
        REQUIRE (sink->append (piece, 100, error));
    }

    const auto partFiles = temporary.folder.findChildFiles (juce::File::findFiles, false, "*.part");
    REQUIRE (partFiles.size() == 1);
    CHECK (partFiles[0].getSize() > 2000 * 2 * 4);

    {
        const test::WindowsFileLock fullDisk (partFiles[0].getFullPathName().toWideCharPointer(),
                                              (unsigned long long) partFiles[0].getSize());
        REQUIRE (fullDisk.isLocked());

        const float* const piece[] { channels[0] + 2000, channels[1] + 2000 };
        CHECK (! sink->append (piece, 1000, error));
        CHECK (! error.empty());
    }

    cray::AudioHash hash;
    hash.update (channels, 2, 2000);
    region.numFrames = 2000;
    region.contentHash = hash.get();
    region.incompleteReason = error;
    error.clear();
    REQUIRE (finaliseCompletely (*sink, region, location, error) == cray::FinaliseStatus::succeeded);
    sink.reset();

    const auto reader = openWav (juce::File (juce::String::fromUTF8 (location.c_str())));
    REQUIRE (reader != nullptr);
    CHECK_EQ (reader->lengthInSamples, 2000);
}

TEST_CASE ("storage", "two captures never share a file")
{
    TemporaryFolder temporary;
    cray::WavRegionStorage storage (temporary.folder);
    const auto audio = makeNoise (1, 1000);
    auto region = describeTestRegion (audio);
    region.incompleteReason = "disk full";
    std::string error, firstLocation, secondLocation;

    auto first = storage.open (region, error);
    auto second = storage.open (region, error);      // Same name, same second, same identifier.
    REQUIRE (first != nullptr && second != nullptr);
    REQUIRE (first->append (audio.getArrayOfReadPointers(), audio.getNumSamples(), error));
    REQUIRE (second->append (audio.getArrayOfReadPointers(), audio.getNumSamples(), error));
    REQUIRE (finaliseCompletely (*first, region, firstLocation, error) == cray::FinaliseStatus::succeeded);
    REQUIRE (finaliseCompletely (*second, region, secondLocation, error) == cray::FinaliseStatus::succeeded);
    CHECK (firstLocation != secondLocation);
    CHECK_EQ (temporary.folder.getNumberOfChildFiles (juce::File::findFiles, "*.wav"), 2);

    const juce::File file (juce::String::fromUTF8 (firstLocation.c_str()));
    const auto metadata = juce::JSON::parse (file.withFileExtension ("json"));
    CHECK (metadata["incompleteReason"].toString() == "disk full");
}

TEST_CASE ("storage", "a folder that cannot be created is an explicit error")
{
    TemporaryFolder temporary;
    REQUIRE (temporary.folder.createDirectory().wasOk());
    const auto blocker = temporary.folder.getChildFile ("file");
    REQUIRE (blocker.replaceWithText ("not a folder"));

    cray::WavRegionStorage storage (blocker.getChildFile ("captures"));
    std::string error;
    CHECK (storage.open (describeTestRegion (makeNoise (2, 10)), error) == nullptr);
    CHECK (! error.empty());
}

//==============================================================================
TEST_CASE ("editor", "opens, resizes and shows the real state")
{
    ProcessorRig rig;
    rig.playHead.playing = true;
    rig.blocks (200);
    rig.playHead.position += 480000;
    rig.blocks (100);
    rig.processor.sendManualCommand (ManualCommand::record);
    rig.blocks (50);
    rig.processor.sendManualCommand (ManualCommand::stop);
    rig.blocks (1);

    auto& manager = rig.processor.getCaptureManager();
    REQUIRE (test::waitUntil ([&]
    {
        const auto regions = manager.getView().regions;
        return regions.size() == 1 && regions[0].state == RegionState::isProtected;
    }));

    rig.processor.sendManualCommand (ManualCommand::record);
    rig.blocks (30);

    const std::unique_ptr<juce::AudioProcessorEditor> editor (rig.processor.createEditor());
    auto* const view = dynamic_cast<cray::VocalFxEditor*> (editor.get());
    REQUIRE (view != nullptr);

    // The images are kept as a build artifact so that a person can look at them.
    const auto folderName = juce::SystemStats::getEnvironmentVariable ("CRAY_SNAPSHOT_DIR", {});

    for (const auto size : { juce::Point<int> (820, 520), juce::Point<int> (980, 620), juce::Point<int> (1600, 1000) })
    {
        view->setSize (size.x, size.y);
        rig.blocks (1);
        view->getCapturePanel().refresh();
        const auto image = view->createComponentSnapshot (view->getLocalBounds());
        CHECK_EQ (image.getWidth(), size.x);
        CHECK_EQ (image.getHeight(), size.y);

        if (folderName.isEmpty())
            continue;

        const auto folder = juce::File::getCurrentWorkingDirectory().getChildFile (folderName);
        CHECK (folder.createDirectory().wasOk());

        const auto file = folder.getChildFile ("editor-" + juce::String (size.x) + "x" + juce::String (size.y) + ".png");
        file.deleteFile();
        juce::FileOutputStream stream (file);
        CHECK (stream.openedOk() && juce::PNGImageFormat().writeImageToStream (image, stream));
    }
}

int main (int argc, char* argv[])
{
    const juce::ScopedJuceInitialiser_GUI initialiser;
    return test::run (argc > 1 ? argv[1] : "");
}
