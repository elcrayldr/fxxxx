#include "TestFramework.h"
#include "TestHelpers.h"

using cray::BoundaryReason;
using cray::TransportTracker;

namespace
{
    struct TrackerRig
    {
        TrackerRig() { tracker.reset (test::sampleRate); }

        TransportTracker::Result block (int numFrames = 512)
        {
            const auto result = tracker.advance (host.info(), numFrames);
            host.advance (numFrames);
            return result;
        }

        /** Runs several blocks that must not contain any discontinuity. */
        void steady (int count, int numFrames = 512)
        {
            for (int i = 0; i < count; ++i)
                CHECK (block (numFrames).reason == BoundaryReason::none);
        }

        test::FakeHost host;
        TransportTracker tracker;
    };
}

TEST_CASE ("transport", "start, steady playback and stop")
{
    TrackerRig rig;
    CHECK (rig.block().reason == BoundaryReason::none);

    rig.host.playing = true;
    const auto start = rig.block();
    CHECK (start.reason == BoundaryReason::transportStarted);
    rig.steady (100);
    rig.steady (50, 64);       // Hosts may change the block size at any time.
    rig.steady (50, 1023);

    rig.host.playing = false;
    const auto stop = rig.block();
    CHECK (stop.reason == BoundaryReason::transportStopped);
    CHECK (stop.passId != start.passId);
    rig.steady (10);
}

TEST_CASE ("transport", "jumps in both directions start a new pass")
{
    TrackerRig rig;
    rig.host.playing = true;
    const auto first = rig.block();
    rig.steady (10);

    rig.host.position += 100000;
    const auto forward = rig.block();
    CHECK (forward.reason == BoundaryReason::jumpForward);
    CHECK (forward.passId == first.passId + 1);
    CHECK_EQ (forward.framesSinceBoundary, 0);
    rig.steady (10);

    rig.host.position -= 50000;
    const auto backward = rig.block();
    CHECK (backward.reason == BoundaryReason::jumpBackward);
    CHECK (backward.passId == first.passId + 2);
    rig.steady (10);

    rig.host.position = 0;
    CHECK (rig.block().reason == BoundaryReason::rewind);
    rig.steady (10);
}

TEST_CASE ("transport", "rounding by the host is not a jump, but steady drift is corrected")
{
    TrackerRig rig;
    rig.host.playing = true;
    rig.block();

    for (int i = 0; i < 200; ++i)
    {
        auto info = rig.host.info();
        info.projectFrame = *info.projectFrame + (i % 2 == 0 ? 3 : -3);
        CHECK (rig.tracker.advance (info, 512).reason == BoundaryReason::none);
        rig.host.advance (512);
    }

    // One extra frame per block adds up until the recorded position would be wrong.
    int corrections = 0;

    for (int i = 0; i < 100; ++i)
    {
        rig.host.position += 1;
        corrections += rig.block().reason == BoundaryReason::jumpForward ? 1 : 0;
    }

    CHECK (corrections >= 2 && corrections <= 4);
}

TEST_CASE ("transport", "a loop that wraps in the middle of a block is located exactly")
{
    TrackerRig rig;
    rig.host.playing = true;
    rig.host.looping = true;
    rig.host.loopEnd = 96000;      // Four quarter notes: 187.5 blocks of 512 frames.

    const auto first = rig.block();
    rig.steady (187);

    const auto second = rig.block();
    CHECK (second.reason == BoundaryReason::loopWrap);
    CHECK_EQ (second.framesSinceBoundary, 256);
    CHECK (second.passId == first.passId + 1);
    CHECK_EQ (second.loopIteration, 1);
    CHECK_EQ (second.transport.projectFrame.value_or (-1), 256);
    rig.steady (186);

    // The second repetition ends exactly at the edge of a block.
    const auto third = rig.block();
    CHECK (third.reason == BoundaryReason::loopWrap);
    CHECK_EQ (third.framesSinceBoundary, 0);
    CHECK_EQ (third.loopIteration, 2);
}

TEST_CASE ("transport", "a jump to the loop start from elsewhere is not corrected by guesswork")
{
    TrackerRig rig;
    rig.host.playing = true;
    rig.host.looping = true;
    rig.host.loopStart = 48000;
    rig.host.loopEnd = 96000;
    rig.host.position = 48000;

    rig.block();
    rig.steady (20);
    rig.host.position = 48000 + 100;     // The user clicked near the start of the loop.

    const auto jump = rig.block();
    CHECK (jump.reason == BoundaryReason::loopWrap);
    CHECK_EQ (jump.framesSinceBoundary, 0);
}

TEST_CASE ("transport", "tempo and time signature changes keep the same pass")
{
    TrackerRig rig;
    rig.host.playing = true;
    const auto first = rig.block();
    rig.steady (5);

    rig.host.bpm = 140.0;
    const auto tempo = rig.block();
    CHECK (tempo.reason == BoundaryReason::tempoChanged);
    CHECK (tempo.passId == first.passId);
    CHECK (std::abs (tempo.transport.bpm.value_or (0.0) - 140.0) < 1.0e-9);
    rig.steady (5);

    auto info = rig.host.info();
    info.timeSigNumerator = 3;
    const auto signature = rig.tracker.advance (info, 512);
    CHECK (signature.reason == BoundaryReason::timeSignatureChanged);
    CHECK (signature.passId == first.passId);
}

TEST_CASE ("transport", "missing information stays unknown")
{
    TrackerRig rig;
    rig.host.playing = true;
    rig.host.providesPosition = false;
    rig.host.bpm = 0.0;

    const auto start = rig.block();
    CHECK (start.reason == BoundaryReason::transportStarted);
    CHECK (! start.transport.projectFrame.has_value());
    CHECK (! start.transport.bpm.has_value());
    rig.steady (20);

    rig.host.providesPosition = true;
    const auto recovered = rig.block();
    CHECK (recovered.reason == BoundaryReason::positionRecovered);
    CHECK (recovered.transport.projectFrame.has_value());
    CHECK (recovered.passId == start.passId);

    rig.host.available = false;
    const auto gone = rig.block();
    CHECK (! gone.transport.available);
    CHECK (! gone.transport.isPlaying);
}

TEST_CASE ("transport", "absurd values from the host are treated as missing")
{
    TransportTracker tracker;
    tracker.reset (test::sampleRate);

    cray::TransportInfo info;
    info.available = true;
    info.isPlaying = true;
    info.bpm = std::nan ("");
    info.ppqPosition = INFINITY;
    info.timeSigNumerator = 0;
    info.timeSigDenominator = 4;
    info.projectSeconds = 2.0;      // Only seconds: the same position in other units.

    const auto result = tracker.advance (info, 512);
    CHECK (! result.transport.bpm.has_value());
    CHECK (! result.transport.ppqPosition.has_value());
    CHECK (! result.transport.timeSigNumerator.has_value());
    CHECK_EQ (result.transport.projectFrame.value_or (-1), 96000);
}

TEST_CASE ("transport", "the clamped position of a pre-roll is reported as unknown")
{
    TrackerRig rig;
    rig.host.playing = true;
    rig.host.position = -1124;      // The host shows 0, 0, 0 and then 412.

    const auto first = rig.block();
    CHECK_EQ (first.transport.projectFrame.value_or (-1), 0);

    const auto second = rig.block();
    CHECK (second.reason == BoundaryReason::positionLost);
    CHECK_EQ (second.framesSinceBoundary, 512);      // It also corrects the first block.
    CHECK (! second.transport.projectFrame.has_value());

    CHECK (rig.block().reason == BoundaryReason::none);

    const auto real = rig.block();
    CHECK (real.reason == BoundaryReason::positionRecovered);
    CHECK_EQ (real.transport.projectFrame.value_or (-1), 412);
    CHECK (real.passId == first.passId);
    rig.steady (10);
}

TEST_CASE ("transport", "a pre-roll shorter than a block is not a jump")
{
    TrackerRig rig;
    rig.host.playing = true;
    rig.host.position = -112;           // The host shows 0 and then 400.

    const auto first = rig.block();
    const auto second = rig.block();
    CHECK (second.reason == BoundaryReason::positionRecovered);
    CHECK_EQ (second.framesSinceBoundary, 400);
    CHECK (second.previousPositionWasClamped);
    CHECK (second.passId == first.passId);
    rig.steady (10);
}

TEST_CASE ("transport", "a tempo change is noticed while the transport is stopped")
{
    TrackerRig rig;
    const auto first = rig.block();
    rig.steady (3);
    rig.host.bpm = 90.0;

    const auto changed = rig.block();
    CHECK (changed.reason == BoundaryReason::tempoChanged);
    CHECK (changed.passId == first.passId);
    rig.steady (3);
}

TEST_CASE ("transport", "moving a transport position through time")
{
    test::FakeHost host;
    host.playing = true;
    host.position = 96000;        // 2 seconds, 4 quarter notes, start of bar 2.
    auto info = host.info();
    info.ppqBarStart = 4.0;

    const auto later = cray::shiftTransport (info, 120000, test::sampleRate);
    CHECK_EQ (later.projectFrame.value_or (-1), 216000);
    CHECK (std::abs (later.ppqPosition.value_or (0.0) - 9.0) < 1.0e-9);
    CHECK (std::abs (later.ppqBarStart.value_or (0.0) - 8.0) < 1.0e-9);

    info.bpm.reset();
    CHECK (! cray::shiftTransport (info, 100, test::sampleRate).ppqPosition.has_value());

    info.isPlaying = false;
    CHECK_EQ (cray::shiftTransport (info, 100, test::sampleRate).projectFrame.value_or (-1), 96000);
}
