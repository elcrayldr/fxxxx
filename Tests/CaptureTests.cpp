#include "TestFramework.h"
#include "TestHelpers.h"

using cray::BoundaryReason;
using cray::ManualCommand;
using cray::RegionState;
using test::Rig;

TEST_CASE ("capture", "automatic capture follows the transport")
{
    Rig rig;
    rig.blocks (10);
    CHECK_EQ (rig.manager->getView().writtenFrames, 0);

    rig.host.playing = true;
    rig.blocks (100);
    CHECK_EQ (rig.manager->getView().writtenFrames, 100 * 512);

    rig.host.playing = false;
    rig.blocks (10);
    CHECK_EQ (rig.manager->getView().writtenFrames, 100 * 512);

    const auto segments = rig.manager->getSegments();
    REQUIRE (segments.size() == 1);
    CHECK_EQ (segments[0].ringStart, 0);
    CHECK_EQ (segments[0].ringEnd, 100 * 512);
    CHECK_EQ (segments[0].captureStart, 10 * 512);      // The two time references are independent.
    CHECK (segments[0].startReason == BoundaryReason::transportStarted);
    CHECK (segments[0].endReason == BoundaryReason::transportStopped);
}

TEST_CASE ("capture", "automatic capture can be turned off and on")
{
    Rig rig;
    rig.host.playing = true;
    rig.engine.setAutoCaptureEnabled (false);
    rig.blocks (10);
    CHECK_EQ (rig.manager->getView().writtenFrames, 0);

    rig.engine.setAutoCaptureEnabled (true);
    rig.blocks (10);
    rig.engine.setAutoCaptureEnabled (false);
    rig.blocks (10);
    CHECK_EQ (rig.manager->getView().writtenFrames, 10 * 512);

    // The same playback, but with a hole in between: it must not be shown as a single pass.
    rig.engine.setAutoCaptureEnabled (true);
    rig.blocks (10);
    const auto passes = rig.manager->getView().passes;
    REQUIRE (passes.size() == 2);
    CHECK (passes[0].passId == passes[1].passId);
    CHECK_EQ (passes[1].transport.projectFrame.value_or (-1), 30 * 512);
}

TEST_CASE ("capture", "manual capture works with the transport stopped")
{
    Rig rig;
    rig.blocks (3);
    CHECK (rig.engine.pushCommand (ManualCommand::record));
    rig.blocks (20);
    CHECK (rig.manager->getView().engine.manualState == cray::ManualState::recording);
    CHECK (rig.engine.pushCommand (ManualCommand::stop));
    rig.block();

    const auto regions = rig.manager->getView().regions;
    REQUIRE (regions.size() == 1);
    REQUIRE (rig.waitForState (regions[0].id, RegionState::isProtected));

    const auto saved = rig.saved (regions[0].id);
    CHECK_EQ (saved.description.numFrames, 20 * 512);
    CHECK (saved.description.metadataComplete);
    CHECK (saved.description.origin == cray::RegionOrigin::manualTake);
    CHECK (Rig::matches (saved, 0, 3 * 512, 20 * 512));
}

TEST_CASE ("capture", "pausing leaves out what was received during the pause")
{
    // With and without giving the worker time to catch up before resuming.
    for (const auto waitForWorker : { false, true })
    {
        Rig rig;
        rig.engine.pushCommand (ManualCommand::record);
        rig.blocks (4);
        rig.engine.pushCommand (ManualCommand::pause);
        rig.blocks (2);

        const auto regions = rig.manager->getView().regions;
        REQUIRE (regions.size() == 1);
        const auto id = regions[0].id;

        if (waitForWorker)
        {
            REQUIRE (test::waitUntil ([&] { return rig.region (id)->copiedFrames == 4 * 512; }));
            std::this_thread::sleep_for (std::chrono::milliseconds (60));
        }

        rig.engine.pushCommand (ManualCommand::record);
        rig.blocks (3);
        rig.engine.pushCommand (ManualCommand::stop);
        rig.block();

        REQUIRE (rig.waitForState (id, RegionState::isProtected));
        const auto saved = rig.saved (id);
        CHECK_EQ (saved.description.numFrames, 7 * 512);
        CHECK (Rig::matches (saved, 0, 0, 4 * 512));
        CHECK (Rig::matches (saved, 4 * 512, 6 * 512, 3 * 512));

        REQUIRE (saved.description.slices.size() == 2);
        CHECK_EQ (saved.description.slices[1].regionOffset, 4 * 512);
        CHECK_EQ (saved.description.slices[1].captureStart, 6 * 512);
    }
}

TEST_CASE ("capture", "pausing a take does not interrupt the automatic capture")
{
    Rig rig;
    rig.host.playing = true;
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (4);
    rig.engine.pushCommand (ManualCommand::pause);
    rig.blocks (5);
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (6);
    rig.engine.pushCommand (ManualCommand::stop);
    rig.blocks (7);

    const auto view = rig.manager->getView();
    CHECK_EQ (view.writtenFrames, 22 * 512);
    CHECK (view.passes.size() == 1);
    REQUIRE (view.regions.size() == 1);
    REQUIRE (rig.waitForState (view.regions[0].id, RegionState::isProtected));

    const auto saved = rig.saved (view.regions[0].id);
    CHECK_EQ (saved.description.numFrames, 10 * 512);
    CHECK (Rig::matches (saved, 0, 0, 4 * 512));
    CHECK (Rig::matches (saved, 4 * 512, 9 * 512, 6 * 512));
}

TEST_CASE ("capture", "both modes at once store the audio only once")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (10);
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (10);
    rig.engine.pushCommand (ManualCommand::stop);
    rig.blocks (10);

    CHECK_EQ (rig.manager->getView().writtenFrames, 30 * 512);

    const auto segments = rig.manager->getSegments();
    REQUIRE (segments.size() == 3);
    CHECK_EQ ((int) segments[0].sources, (int) cray::sourceAuto);
    CHECK_EQ ((int) segments[1].sources, cray::sourceAuto + cray::sourceManual);
    CHECK_EQ ((int) segments[2].sources, (int) cray::sourceAuto);
    CHECK_EQ (segments[1].ringStart, 10 * 512);
    CHECK_EQ (segments[1].ringEnd, 20 * 512);
    CHECK (rig.manager->getView().passes.size() == 1);
}

TEST_CASE ("capture", "four repetitions of a loop are four separate passes")
{
    Rig rig;
    rig.host.playing = true;
    rig.host.looping = true;
    rig.host.loopEnd = 96000;
    rig.blocks (750);      // Exactly four repetitions; two of them wrap in the middle of a block.

    const auto passes = rig.manager->getView().passes;
    REQUIRE (passes.size() == 4);

    for (std::size_t i = 0; i < passes.size(); ++i)
    {
        const auto index = static_cast<std::int64_t> (i);
        CHECK_EQ (passes[i].ringStart, index * 96000);
        CHECK_EQ (passes[i].availableFrames(), 96000);
        CHECK_EQ (passes[i].loopIteration, index);
        CHECK_EQ (passes[i].transport.projectFrame.value_or (-1), 0);
        CHECK (passes[i].passId == passes[0].passId + i);
    }

    const auto result = rig.manager->protectPass (passes[1].firstSegmentId);
    REQUIRE (result.accepted);
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));

    const auto saved = rig.saved (result.regionId);
    CHECK_EQ (saved.description.numFrames, 96000);
    CHECK (Rig::matches (saved, 0, 96000, 96000));
    REQUIRE (saved.description.slices.size() == 1);
    CHECK_EQ (saved.description.slices[0].loopIteration, 1);
}

TEST_CASE ("capture", "audio before and after a jump is not joined")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (10);
    rig.host.position += 48000;
    rig.blocks (10);

    const auto passes = rig.manager->getView().passes;
    REQUIRE (passes.size() == 2);
    CHECK_EQ (passes[0].ringEnd, 10 * 512);
    CHECK_EQ (passes[1].ringStart, 10 * 512);
    CHECK_EQ (passes[1].transport.projectFrame.value_or (-1), 10 * 512 + 48000);
    CHECK (passes[1].startReason == BoundaryReason::jumpForward);
}

TEST_CASE ("capture", "a tempo change keeps the pass but records both tempos")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (10);
    rig.host.bpm = 90.0;
    rig.blocks (10);

    CHECK (rig.manager->getView().passes.size() == 1);
    const auto segments = rig.manager->getSegments();
    REQUIRE (segments.size() == 2);
    CHECK (segments[0].endReason == BoundaryReason::tempoChanged);
    CHECK (std::abs (segments[0].transport.bpm.value_or (0.0) - 120.0) < 1.0e-9);
    CHECK (std::abs (segments[1].transport.bpm.value_or (0.0) - 90.0) < 1.0e-9);
}

TEST_CASE ("capture", "a pre-roll is stored without an invented project position")
{
    Rig rig;
    rig.host.playing = true;
    rig.host.position = -1124;
    rig.blocks (10);

    const auto segments = rig.manager->getSegments();
    REQUIRE (segments.size() == 2);
    CHECK_EQ (segments[0].ringStart, 0);
    CHECK_EQ (segments[0].ringEnd, 3 * 512);
    CHECK (! segments[0].transport.projectFrame.has_value());
    CHECK_EQ (segments[1].transport.projectFrame.value_or (-1), 412);
}

TEST_CASE ("capture", "a pre-roll shorter than a block is divided at the start of the project")
{
    Rig rig;
    rig.host.playing = true;
    rig.host.position = -112;
    rig.blocks (10);

    const auto segments = rig.manager->getSegments();
    REQUIRE (segments.size() == 2);
    CHECK_EQ (segments[0].ringStart, 0);
    CHECK_EQ (segments[0].ringEnd, 112);
    CHECK (! segments[0].transport.projectFrame.has_value());
    CHECK_EQ (segments[1].ringStart, 112);
    CHECK_EQ (segments[1].transport.projectFrame.value_or (-1), 0);
    CHECK (rig.manager->getView().passes.size() == 1);
}

TEST_CASE ("capture", "REC in the same block in which a loop wrap is discovered")
{
    Rig rig;
    rig.host.playing = true;
    rig.host.looping = true;
    rig.host.loopEnd = 96000;
    rig.blocks (188);                  // The loop wrapped 256 frames before the end of the last one.
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (2);

    const auto segments = rig.manager->getSegments();
    REQUIRE (segments.size() == 3);
    CHECK_EQ (segments[1].ringStart, 96000);
    CHECK (segments[1].startReason == BoundaryReason::loopWrap);
    CHECK_EQ ((int) segments[1].sources, (int) cray::sourceAuto);
    CHECK_EQ (segments[2].ringStart, 96256);
    CHECK (segments[2].startReason == BoundaryReason::sourceChanged);
    CHECK_EQ ((int) segments[2].sources, cray::sourceAuto + cray::sourceManual);
    CHECK (rig.manager->getView().passes.size() == 2);
}

TEST_CASE ("capture", "a pass keeps its identity after its first segment has expired")
{
    Rig rig (1.0);
    rig.host.playing = true;
    rig.host.position = 4800;
    rig.blocks (20);
    rig.host.bpm = 90.0;
    rig.blocks (10);

    const auto before = rig.manager->getView().passes;
    REQUIRE (before.size() == 1);
    rig.blocks (200);

    const auto after = rig.manager->getView().passes;
    REQUIRE (after.size() == 1);
    REQUIRE (! rig.manager->getSegments().empty());
    CHECK (rig.manager->getSegments().front().id != before[0].firstSegmentId);
    CHECK (after[0].firstSegmentId == before[0].firstSegmentId);
    CHECK_EQ (after[0].ringStart, 0);
    CHECK_EQ (after[0].transport.projectFrame.value_or (-1), 4800);
    CHECK (after[0].startReason == BoundaryReason::transportStarted);
    CHECK (after[0].isPartiallyOverwritten());
    CHECK (rig.manager->protectPass (before[0].firstSegmentId).accepted);
}

TEST_CASE ("capture", "bypass and offline rendering suspend the capture")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (5);

    for (int i = 0; i < 3; ++i)
        rig.block (512, false);

    CHECK (! rig.manager->getView().engine.captureAllowed);
    rig.blocks (5);

    const auto view = rig.manager->getView();
    CHECK (view.engine.captureAllowed);
    CHECK_EQ (view.writtenFrames, 10 * 512);
    REQUIRE (view.passes.size() == 2);
    CHECK_EQ (view.passes[1].captureStart, 8 * 512);
    CHECK_EQ (view.passes[1].transport.projectFrame.value_or (-1), 8 * 512);
}

TEST_CASE ("capture", "a host without transport information")
{
    Rig rig;
    rig.host.available = false;
    rig.blocks (10);
    CHECK_EQ (rig.manager->getView().writtenFrames, 0);      // Automatic: playing is not known.

    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (10);
    rig.engine.pushCommand (ManualCommand::stop);
    rig.block();

    const auto regions = rig.manager->getView().regions;
    REQUIRE (regions.size() == 1);
    REQUIRE (rig.waitForState (regions[0].id, RegionState::isProtected));
    const auto saved = rig.saved (regions[0].id);
    CHECK_EQ (saved.description.numFrames, 10 * 512);
    REQUIRE (saved.description.slices.size() == 1);
    CHECK (! saved.description.slices[0].transport.available);
    CHECK (! saved.description.slices[0].transport.projectFrame.has_value());
}

TEST_CASE ("capture", "mono")
{
    Rig rig (10.0, 1);
    rig.host.playing = true;
    rig.blocks (50);

    const auto result = rig.manager->protectLatest (10000);
    REQUIRE (result.accepted);
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));
    const auto saved = rig.saved (result.regionId);
    CHECK (saved.audio.size() == 1);
    CHECK (Rig::matches (saved, 0, 50 * 512 - 10000, 10000));
}

TEST_CASE ("capture", "variable block sizes")
{
    Rig rig;
    rig.host.playing = true;

    for (int i = 0; i < 400; ++i)
        rig.block (1 + (i * 37) % 900);

    CHECK_EQ (rig.manager->getView().writtenFrames, rig.received);
    CHECK (rig.manager->getView().passes.size() == 1);

    const auto result = rig.manager->protectRange (0, rig.received, "all");
    REQUIRE (result.accepted);
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));
    CHECK (Rig::matches (rig.saved (result.regionId), 0, 0, rig.received));
}

TEST_CASE ("capture", "changing the audio configuration saves the take in progress")
{
    Rig rig;
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (10);
    rig.setStream (5.0, 1);

    const auto view = rig.manager->getView();
    CHECK_EQ (view.writtenFrames, 0);
    CHECK_EQ (view.numChannels, 1);
    CHECK (view.passes.empty());
    REQUIRE (view.regions.size() == 1);
    REQUIRE (rig.waitForState (view.regions[0].id, RegionState::isProtected));

    const auto saved = rig.saved (view.regions[0].id);
    CHECK_EQ (saved.description.numChannels, 2);
    CHECK (saved.description.metadataComplete);
    CHECK (Rig::matches (saved, 0, 0, 10 * 512));

    rig.host.playing = true;
    rig.blocks (10);
    CHECK_EQ (rig.manager->getView().writtenFrames, 10 * 512);
}

TEST_CASE ("capture", "a flood of events loses metadata but never audio or takes")
{
    Rig rig (20.0);
    rig.host.playing = true;
    rig.manager->setStream (nullptr);      // Nobody empties the queue.

    for (int i = 0; i < 10000; ++i)
    {
        rig.host.bpm = 100.0 + i % 50;
        rig.block (64);
    }

    const auto takeStart = rig.received;
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (10, 64);
    rig.engine.pushCommand (ManualCommand::stop);
    rig.block (64);

    rig.manager->setStream (rig.stream);
    auto view = rig.manager->getView();
    CHECK (view.engine.droppedEvents > 0);
    REQUIRE (view.regions.size() == 1);
    REQUIRE (rig.waitForState (view.regions[0].id, RegionState::isProtected));

    const auto saved = rig.saved (view.regions[0].id);
    CHECK_EQ (saved.description.numFrames, 640);
    CHECK (Rig::matches (saved, 0, takeStart, 640));
    CHECK (! saved.description.metadataComplete);      // It says so instead of inventing it.

    // Once there is room again, the metadata recovers on its own.
    rig.blocks (10, 64);
    const auto segments = rig.manager->getSegments();
    REQUIRE (! segments.empty());
    CHECK (segments.back().startReason == BoundaryReason::eventOverflow);
    CHECK (segments.back().isOpen());
}

TEST_CASE ("capture", "segments before lost metadata keep their exact end")
{
    // Each block queues an end and a beginning. The extra event decides which of them is lost first.
    for (const auto extraEvent : { false, true })
    {
        Rig rig (20.0);
        rig.host.playing = true;
        rig.manager->setStream (nullptr);      // Nobody empties the queue.

        if (extraEvent)
        {
            cray::CaptureEvent harmless;
            harmless.type = cray::CaptureEvent::Type::takeStopped;
            REQUIRE (rig.stream->events.push (harmless));
        }

        for (int i = 0; i < 5000; ++i)
        {
            rig.host.bpm = 100.0 + i % 50;
            rig.block (64);
        }

        rig.manager->setStream (rig.stream);

        // The pass ends where the metadata does, although there is more audio after it.
        auto passes = rig.manager->getView().passes;
        REQUIRE (passes.size() == 1);
        CHECK_EQ (passes[0].ringStart, 0);
        CHECK_EQ (passes[0].ringEnd % 64, 0);
        CHECK (passes[0].ringEnd > 4000 * 64 && passes[0].ringEnd < rig.received);

        rig.blocks (10, 64);
        const auto segments = rig.manager->getSegments();
        REQUIRE (segments.size() > 4000);
        bool exact = true;

        for (std::size_t i = 0; i + 1 < segments.size(); ++i)
            exact = exact && segments[i].ringEnd - segments[i].ringStart == 64;

        CHECK (exact);
        CHECK (segments.back().startReason == BoundaryReason::eventOverflow);
        CHECK_EQ (segments.back().ringStart, 5000 * 64);

        passes = rig.manager->getView().passes;
        CHECK (passes.size() == 2);      // What is in between has audio but no metadata.
    }
}
