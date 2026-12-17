#include "TestFramework.h"
#include "TestHelpers.h"

using cray::ManualCommand;
using cray::RegionState;
using test::Rig;

TEST_CASE ("regions", "a protected region survives the memory being overwritten")
{
    Rig rig (1.0);
    rig.host.playing = true;
    rig.blocks (50);

    const auto result = rig.manager->protectRange (5000, 20000, "word");
    REQUIRE (result.accepted);
    CHECK_EQ (result.numFrames, 15000);
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));

    rig.blocks (500);      // More than five times the whole memory.
    CHECK (rig.region (result.regionId)->state == RegionState::isProtected);

    const auto saved = rig.saved (result.regionId);
    CHECK_EQ (saved.description.numFrames, 15000);
    CHECK (Rig::matches (saved, 0, 5000, 15000));
    CHECK (! rig.region (result.regionId)->location.empty());

    REQUIRE (saved.description.slices.size() == 1);
    CHECK_EQ (saved.description.slices[0].transport.projectFrame.value_or (-1), 5000);
}

TEST_CASE ("regions", "impossible requests are rejected with a reason")
{
    Rig rig (1.0);
    rig.host.playing = true;
    rig.blocks (200);      // 102400 frames in a memory of 48000.

    const auto overwritten = rig.manager->protectRange (0, 1000, "lost");
    CHECK (! overwritten.accepted);
    CHECK (! overwritten.error.empty());

    const auto partlyOverwritten = rig.manager->protectRange (50000, 60000, "partly lost");
    CHECK (! partlyOverwritten.accepted);

    CHECK (! rig.manager->protectRange (102000, 102401, "future").accepted);
    CHECK (! rig.manager->protectRange (102000, 102000, "empty").accepted);
    CHECK (! rig.manager->protectRange (-5, 10, "negative").accepted);
    CHECK (! rig.manager->protectPass (9999).accepted);
    CHECK (rig.manager->getView().regions.empty());

    rig.manager->setStream (nullptr);
    CHECK (! rig.manager->protectRange (0, 10, "no memory").accepted);
    CHECK (! rig.manager->protectLatest (10).accepted);
}

TEST_CASE ("regions", "audio overwritten during the copy is an explicit error, not silence")
{
    Rig rig (1.0);
    rig.host.playing = true;
    rig.blocks (200);
    rig.storage->blocked = true;

    const auto oldest = rig.stream->audio.getOldestFrame();
    const auto result = rig.manager->protectRange (oldest, oldest + 20000, "slow disk");
    REQUIRE (result.accepted);

    rig.blocks (200);
    rig.storage->blocked = false;
    REQUIRE (rig.waitForState (result.regionId, RegionState::failed));

    const auto info = rig.region (result.regionId);
    CHECK (! info->error.empty());
    CHECK (! info->canRetry);
    CHECK (rig.storage->saved.empty());
    CHECK (rig.storage->discarded == 1);
}

TEST_CASE ("regions", "a storage failure can be retried while the audio is still in memory")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (100);
    rig.storage->failOnAppend = true;

    const auto result = rig.manager->protectRange (1000, 40000, "retry");
    REQUIRE (result.accepted);
    REQUIRE (rig.waitForState (result.regionId, RegionState::failed));
    CHECK (rig.region (result.regionId)->error == "disk full");
    CHECK (rig.region (result.regionId)->canRetry);

    rig.storage->failOnAppend = false;
    CHECK (rig.manager->retryRegion (result.regionId));
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));
    CHECK (Rig::matches (rig.saved (result.regionId), 0, 1000, 39000));

    CHECK (! rig.manager->retryRegion (result.regionId));
    CHECK (! rig.manager->retryRegion ("unknown"));
}

TEST_CASE ("regions", "storage that cannot be opened")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (10);
    rig.storage->failOnOpen = true;

    const auto result = rig.manager->protectRange (0, 1000, "no folder");
    REQUIRE (result.accepted);
    REQUIRE (rig.waitForState (result.regionId, RegionState::failed));
    CHECK (rig.region (result.regionId)->error == "cannot open");
}

TEST_CASE ("regions", "a manual take can be longer than the circular memory")
{
    Rig rig (1.0);
    rig.host.playing = true;
    rig.engine.pushCommand (ManualCommand::record);
    constexpr int rounds = 24;      // More than five seconds in a memory of one.

    for (int round = 0; round < rounds; ++round)
    {
        if (round > 0)
            rig.host.position += 100000;

        rig.blocks (20);

        REQUIRE (test::waitUntil ([&]
        {
            const auto regions = rig.manager->getView().regions;
            return regions.size() == 1 && regions[0].copiedFrames == rig.received;
        }));
    }

    const auto total = rig.received;
    rig.engine.pushCommand (ManualCommand::stop);
    rig.block();

    const auto id = rig.manager->getView().regions[0].id;
    REQUIRE (rig.waitForState (id, RegionState::isProtected));

    const auto saved = rig.saved (id);
    CHECK_EQ (saved.description.numFrames, total);
    CHECK (Rig::matches (saved, 0, 0, total));

    // The metadata of the beginning is still there, although its audio left the memory long ago.
    CHECK (saved.description.metadataComplete);
    CHECK_EQ ((int) saved.description.slices.size(), rounds);
}

TEST_CASE ("regions", "regions may overlap and are independent")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (60);

    const auto first = rig.manager->protectRange (0, 10000, "first");
    const auto second = rig.manager->protectRange (5000, 15000, "second");
    REQUIRE (first.accepted && second.accepted);
    CHECK (first.regionId != second.regionId);
    REQUIRE (rig.waitForState (first.regionId, RegionState::isProtected));
    REQUIRE (rig.waitForState (second.regionId, RegionState::isProtected));
    CHECK (Rig::matches (rig.saved (first.regionId), 0, 0, 10000));
    CHECK (Rig::matches (rig.saved (second.regionId), 0, 5000, 10000));
}

TEST_CASE ("regions", "saving the latest seconds does not cross into another pass")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (100);
    rig.host.position += 200000;
    rig.blocks (20);

    const auto clipped = rig.manager->protectLatest (48000);
    REQUIRE (clipped.accepted);
    CHECK_EQ (clipped.numFrames, 20 * 512);

    const auto exact = rig.manager->protectLatest (1000);
    REQUIRE (exact.accepted);
    REQUIRE (rig.waitForState (exact.regionId, RegionState::isProtected));
    CHECK (Rig::matches (rig.saved (exact.regionId), 0, rig.received - 1000, 1000));
}

TEST_CASE ("regions", "what is left of a partly overwritten pass can be saved")
{
    Rig rig (2.0);
    rig.host.playing = true;
    rig.blocks (400);      // 204800 frames in a memory of 96000.

    const auto passes = rig.manager->getView().passes;
    REQUIRE (passes.size() == 1);
    CHECK (passes[0].isPartiallyOverwritten());

    const auto result = rig.manager->protectPass (passes[0].firstSegmentId);
    REQUIRE (result.accepted);
    CHECK_EQ (result.numFrames, 96000 - 24000);      // Half a second is left as a safety margin.
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));
    CHECK (Rig::matches (rig.saved (result.regionId), 0, rig.received - 72000, 72000));
}

TEST_CASE ("regions", "closing the plugin finishes the take in progress")
{
    Rig rig;
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (50);
    rig.engine.finishStream();
    rig.manager.reset();

    REQUIRE (rig.storage->saved.size() == 1);
    const auto& saved = rig.storage->saved.begin()->second;
    CHECK_EQ (saved.description.numFrames, 50 * 512);
    CHECK (Rig::matches (saved, 0, 0, 50 * 512));
}

TEST_CASE ("regions", "an empty take is reported as an error")
{
    Rig rig;
    rig.engine.pushCommand (ManualCommand::record);
    rig.engine.pushCommand (ManualCommand::stop);
    rig.block();

    const auto regions = rig.manager->getView().regions;
    REQUIRE (regions.size() == 1);
    REQUIRE (rig.waitForState (regions[0].id, RegionState::failed));
    CHECK (! rig.region (regions[0].id)->error.empty());
    CHECK (! rig.region (regions[0].id)->canRetry);
}

TEST_CASE ("regions", "the audio fingerprint does not depend on the chunk size")
{
    std::vector<float> left, right;

    for (int i = 0; i < 1000; ++i)
    {
        left.push_back (test::signalAt (i, 0));
        right.push_back (test::signalAt (i, 1));
    }

    const float* all[] { left.data(), right.data() };
    cray::AudioHash whole, split, different;
    whole.update (all, 2, 1000);

    for (int start = 0; start < 1000; start += 125)
    {
        const float* part[] { left.data() + start, right.data() + start };
        split.update (part, 2, 125);
    }

    CHECK (whole.get() == split.get());

    right[500] = 0.0f;
    different.update (all, 2, 1000);
    CHECK (whole.get() != different.get());
}

TEST_CASE ("regions", "a late storage failure keeps what was already saved")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (100);
    rig.storage->diskFrames = 20000;      // Room for the first chunk of 16384 frames only.

    const auto result = rig.manager->protectRange (1000, 50000, "disk full halfway");
    REQUIRE (result.accepted);
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));

    const auto partial = rig.region (result.regionId);
    CHECK (partial->isIncomplete);
    CHECK (partial->error == "disk full");
    CHECK_EQ (partial->totalFrames, 16384);
    CHECK (partial->canRetry);

    auto saved = rig.saved (result.regionId);
    CHECK_EQ (saved.description.numFrames, 16384);
    CHECK (saved.description.incompleteReason == "disk full");
    CHECK (saved.description.metadataComplete);
    REQUIRE (saved.description.slices.size() == 1);
    CHECK_EQ (saved.description.slices[0].numFrames, 16384);
    CHECK (Rig::matches (saved, 0, 1000, 16384));

    // A second attempt that also fails must not make the first copy look lost.
    rig.storage->failOnOpen = true;
    CHECK (rig.manager->retryRegion (result.regionId));
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));
    CHECK (rig.region (result.regionId)->isIncomplete);
    CHECK (rig.region (result.regionId)->error == "cannot open");

    // With space again, the whole region is saved.
    rig.storage->failOnOpen = false;
    rig.storage->diskFrames = -1;
    CHECK (rig.manager->retryRegion (result.regionId));
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));
    CHECK (! rig.region (result.regionId)->isIncomplete);
    CHECK (rig.region (result.regionId)->error.empty());

    saved = rig.saved (result.regionId);
    CHECK_EQ (saved.description.numFrames, 49000);
    CHECK (saved.description.incompleteReason.empty());
    CHECK (Rig::matches (saved, 0, 1000, 49000));
}

TEST_CASE ("regions", "a take that stops being saved is reported while it is still recording")
{
    Rig rig;
    rig.storage->failOnAppend = true;
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (40);
    REQUIRE (test::waitUntil ([&] { return rig.manager->getView().takeFailed; }));
    CHECK (rig.manager->getView().engine.manualState == cray::ManualState::recording);

    rig.engine.pushCommand (ManualCommand::stop);
    rig.block();
    const auto view = rig.manager->getView();
    CHECK (! view.takeFailed);
    REQUIRE (view.regions.size() == 1);
    CHECK (view.regions[0].state == RegionState::failed);

    // The take is still in the circular memory, so nothing is lost.
    rig.storage->failOnAppend = false;
    REQUIRE (rig.manager->retryRegion (view.regions[0].id));
    REQUIRE (rig.waitForState (view.regions[0].id, RegionState::isProtected));
    CHECK (Rig::matches (rig.saved (view.regions[0].id), 0, 0, 40 * 512));
}

TEST_CASE ("regions", "a slow verification does not hold up the other copies")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (200);
    rig.storage->slowFinalise = true;

    const auto first = rig.manager->protectRange (0, 20000, "first");
    REQUIRE (first.accepted);
    REQUIRE (rig.waitForState (first.regionId, RegionState::verifying));

    const auto second = rig.manager->protectRange (20000, 100000, "second");
    REQUIRE (second.accepted);
    REQUIRE (test::waitUntil ([&] { return rig.region (second.regionId)->copiedFrames == 80000; }));
    CHECK (rig.region (first.regionId)->state == RegionState::verifying);

    rig.storage->slowFinalise = false;
    REQUIRE (rig.waitForState (first.regionId, RegionState::isProtected));
    REQUIRE (rig.waitForState (second.regionId, RegionState::isProtected));
    CHECK (Rig::matches (rig.saved (second.regionId), 0, 20000, 80000));
}

TEST_CASE ("regions", "a copy that fails its verification is not protected")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (50);
    rig.storage->failOnFinalise = true;

    const auto result = rig.manager->protectRange (0, 20000, "bad copy");
    REQUIRE (result.accepted);
    REQUIRE (rig.waitForState (result.regionId, RegionState::failed));
    CHECK (rig.region (result.regionId)->error == "cannot finalise");
    CHECK (rig.region (result.regionId)->location.empty());
    CHECK (rig.region (result.regionId)->unverifiedLocation == "memory:unverified");

    // Once its beginning has been overwritten, offering to try again would be a lie.
    CHECK (rig.region (result.regionId)->canRetry);
    rig.blocks (1000);
    CHECK (! rig.region (result.regionId)->canRetry);
    CHECK (! rig.manager->retryRegion (result.regionId));
}

TEST_CASE ("regions", "finished regions release the old memory when the configuration changes")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (50);
    rig.storage->failOnAppend = true;

    const auto result = rig.manager->protectRange (0, 20000, "failed");
    REQUIRE (result.accepted);
    REQUIRE (rig.waitForState (result.regionId, RegionState::failed));

    const std::weak_ptr<cray::CaptureStream> oldStream = rig.stream;
    rig.setStream (5.0, 2);
    CHECK (test::waitUntil ([&] { return oldStream.expired(); }));
    CHECK (! rig.region (result.regionId)->canRetry);
}

TEST_CASE ("regions", "a second attempt that gets less far does not hide the first")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (100);
    rig.storage->diskFrames = 40000;

    const auto result = rig.manager->protectRange (1000, 50000, "twice");
    REQUIRE (result.accepted);
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));
    CHECK_EQ (rig.region (result.regionId)->totalFrames, 32768);

    rig.storage->diskFrames = 20000;
    REQUIRE (rig.manager->retryRegion (result.regionId));
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));
    CHECK_EQ (rig.region (result.regionId)->totalFrames, 32768);
    CHECK (rig.region (result.regionId)->isIncomplete);
    CHECK (rig.region (result.regionId)->error == "disk full");
}

TEST_CASE ("regions", "running out of memory during a copy keeps what was already saved")
{
    Rig rig;
    rig.host.playing = true;
    rig.blocks (100);
    rig.storage->throwOnAppend = true;      // From the second chunk on.

    const auto result = rig.manager->protectRange (0, 50000, "no memory");
    REQUIRE (result.accepted);
    REQUIRE (rig.waitForState (result.regionId, RegionState::isProtected));
    CHECK (rig.region (result.regionId)->isIncomplete);
    CHECK_EQ (rig.saved (result.regionId).description.numFrames, 16384);
    CHECK (Rig::matches (rig.saved (result.regionId), 0, 0, 16384));
}

TEST_CASE ("regions", "a failed take can be retried while it is still recording")
{
    Rig rig;
    rig.storage->failOnAppend = true;
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (20);
    REQUIRE (test::waitUntil ([&] { return rig.manager->getView().takeFailed; }));

    const auto id = rig.manager->getView().regions[0].id;
    rig.storage->failOnAppend = false;
    REQUIRE (rig.manager->retryRegion (id));
    CHECK (! rig.manager->getView().takeFailed);

    rig.blocks (20);
    rig.engine.pushCommand (ManualCommand::stop);
    rig.block();
    REQUIRE (rig.waitForState (id, RegionState::isProtected));
    CHECK_EQ (rig.saved (id).description.numFrames, 40 * 512);
    CHECK (Rig::matches (rig.saved (id), 0, 0, 40 * 512));
}

TEST_CASE ("regions", "a take paused and resumed after its copy failed can be recovered whole")
{
    Rig rig;
    rig.storage->failOnAppend = true;
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (10);
    REQUIRE (test::waitUntil ([&] { return rig.manager->getView().takeFailed; }));

    rig.engine.pushCommand (ManualCommand::pause);
    rig.blocks (3);
    rig.engine.pushCommand (ManualCommand::record);
    rig.blocks (5);
    rig.engine.pushCommand (ManualCommand::stop);
    rig.block();

    const auto id = rig.manager->getView().regions[0].id;
    rig.storage->failOnAppend = false;
    REQUIRE (rig.manager->retryRegion (id));
    REQUIRE (rig.waitForState (id, RegionState::isProtected));

    const auto saved = rig.saved (id);
    CHECK_EQ (saved.description.numFrames, 15 * 512);
    CHECK (saved.description.metadataComplete);
    CHECK (Rig::matches (saved, 0, 0, 10 * 512));
    CHECK (Rig::matches (saved, 10 * 512, 13 * 512, 5 * 512));
}
