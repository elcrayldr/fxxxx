#include "Capture/CaptureEngine.h"

#include <algorithm>
#include <cmath>

namespace cray
{

void CaptureEngine::setStream (CaptureStream* newStream) noexcept
{
    stream = newStream;
    status = {};
    segmentOpen = false;
    metadataLost = false;
    pendingGap = false;
    firstLostFrame = -1;
    tracker.reset (stream != nullptr ? stream->sampleRate : 0.0);
}

void CaptureEngine::finishStream() noexcept
{
    if (stream == nullptr)
        return;

    if (status.manualState != ManualState::idle)
    {
        status.manualState = ManualState::idle;
        emitTakeEvent (CaptureEvent::Type::takeStopped);
    }

    if (segmentOpen)
        closeSegment (ringPosition(), BoundaryReason::streamEnded);

    stream->status.publish (status);
}

void CaptureEngine::process (const float* const* input, int numInputChannels, int numFrames,
                             const TransportInfo& hostInfo, bool captureAllowed) noexcept
{
    if (stream == nullptr || numFrames <= 0)
        return;

    handleCommands();

    const auto position = tracker.advance (hostInfo, numFrames);
    const auto hasInput = input != nullptr && numInputChannels >= stream->audio.getNumChannels();
    std::uint8_t sources = sourceNone;

    if (captureAllowed && hasInput)
    {
        if (isAutoCaptureEnabled() && position.transport.isPlaying)
            sources = static_cast<std::uint8_t> (sources | sourceAuto);

        if (status.manualState == ManualState::recording)
            sources = static_cast<std::uint8_t> (sources | sourceManual);
    }

    const auto ringFrame = ringPosition();
    auto boundaryHandled = false;

    // The discontinuity happened inside audio that is already stored: move the boundary back to the
    // exact frame. Whatever changes in this block is a different boundary, dealt with below.
    if (segmentOpen && ! pendingGap && position.framesSinceBoundary > 0)
    {
        if (position.previousPositionWasClamped)
        {
            // The open segment began in the previous block, before the project did. Describe it again
            // without the position that the host gave for it.
            const auto length = ringFrame - segmentRingStart;
            auto preRoll = position;
            preRoll.transport = shiftTransport (position.transport, -length, stream->sampleRate);
            preRoll.transport.projectFrame.reset();
            preRoll.transport.projectSeconds.reset();
            startSegment (segmentRingStart, status.receivedFrames - length, BoundaryReason::positionLost,
                          segmentSources, preRoll);
        }

        const auto shift = std::min (position.framesSinceBoundary, ringFrame - segmentRingStart);
        auto start = position;
        start.transport = shiftTransport (position.transport, -shift, stream->sampleRate);
        startSegment (ringFrame - shift, status.receivedFrames - shift, position.reason, segmentSources, start);
        boundaryHandled = true;
    }

    if (sources == sourceNone)
    {
        pendingGap = false;

        if (segmentOpen)
            closeSegment (ringFrame, position.reason == BoundaryReason::transportStopped
                                         ? BoundaryReason::transportStopped
                                         : BoundaryReason::captureSuspended);
    }
    else
    {
        auto reason = BoundaryReason::none;

        if (! segmentOpen)
            reason = position.reason != BoundaryReason::none ? position.reason
                   : pendingGap                              ? BoundaryReason::processingGap
                                                             : BoundaryReason::captureStarted;
        else if (pendingGap)
            reason = BoundaryReason::processingGap;
        else if (metadataLost)
            reason = BoundaryReason::eventOverflow;
        else if (position.reason != BoundaryReason::none && ! boundaryHandled)
            reason = position.reason;
        else if (sources != segmentSources)
            reason = BoundaryReason::sourceChanged;

        if (reason != BoundaryReason::none)
            startSegment (ringFrame, status.receivedFrames, reason, sources, position);

        stream->audio.write (input, numFrames);

        if ((sources & sourceManual) != 0)
            status.takeFrames += numFrames;
    }

    updatePeaks (input, numInputChannels, numFrames);

    ++status.blocksProcessed;
    status.receivedFrames += numFrames;
    status.passId = position.passId;
    status.loopIteration = position.loopIteration;
    status.activeSources = sources;
    status.captureAllowed = captureAllowed;
    status.transport = position.transport;
    stream->status.publish (status);
}

void CaptureEngine::handleCommands() noexcept
{
    auto command = ManualCommand::stop;

    while (commands.pop (command))
    {
        switch (command)
        {
            case ManualCommand::record:
                if (status.manualState == ManualState::idle)
                {
                    ++takeId;
                    status.takeFrames = 0;
                    status.manualState = ManualState::recording;
                    emitTakeEvent (CaptureEvent::Type::takeStarted);
                }
                else if (status.manualState == ManualState::paused)
                {
                    status.manualState = ManualState::recording;
                    emitTakeEvent (CaptureEvent::Type::takeResumed);
                }
                break;

            case ManualCommand::pause:
                if (status.manualState == ManualState::recording)
                {
                    status.manualState = ManualState::paused;
                    emitTakeEvent (CaptureEvent::Type::takePaused);
                }
                break;

            case ManualCommand::stop:
                if (status.manualState != ManualState::idle)
                {
                    status.manualState = ManualState::idle;
                    emitTakeEvent (CaptureEvent::Type::takeStopped);
                }
                break;
        }
    }
}

void CaptureEngine::startSegment (std::int64_t ringFrame, std::int64_t captureFrame, BoundaryReason reason,
                                  std::uint8_t sources, const TransportTracker::Result& position) noexcept
{
    metadataLost = false;
    pendingGap = false;

    if (segmentOpen)
        closeSegment (ringFrame, reason);

    segmentOpen = true;
    segmentRingStart = ringFrame;
    segmentSources = sources;

    CaptureEvent event;
    event.type = CaptureEvent::Type::segmentBegin;
    event.ringFrame = ringFrame;
    event.reason = reason;
    event.segment.id = ++segmentId;
    event.segment.passId = position.passId;
    event.segment.loopIteration = position.loopIteration;
    event.segment.sources = sources;
    event.segment.ringStart = ringFrame;
    event.segment.captureStart = captureFrame;
    event.segment.startReason = reason;
    event.segment.transport = position.transport;
    emit (event, slotsReservedForTakes);
}

void CaptureEngine::closeSegment (std::int64_t ringFrame, BoundaryReason reason) noexcept
{
    segmentOpen = false;

    CaptureEvent event;
    event.type = CaptureEvent::Type::segmentEnd;
    event.ringFrame = ringFrame;
    event.reason = reason;
    event.segment.id = segmentId;
    emit (event, slotsReservedForTakes);
}

void CaptureEngine::emitTakeEvent (CaptureEvent::Type type) noexcept
{
    CaptureEvent event;
    event.type = type;
    event.ringFrame = ringPosition();
    event.takeId = takeId;
    emit (event, 0);
}

void CaptureEngine::emit (CaptureEvent& event, std::size_t reserve) noexcept
{
    event.lostSince = firstLostFrame;

    if (stream->events.push (event, reserve))
    {
        // Cleared after the push, so a consumer that no longer sees the mark does see the event.
        if (firstLostFrame >= 0)
            stream->metadataLostSince.store (-1, std::memory_order_release);

        firstLostFrame = -1;
        return;
    }

    // The audio is safe. The next block starts a new segment so that the metadata recovers.
    ++status.droppedEvents;
    metadataLost = true;

    if (firstLostFrame < 0)
    {
        firstLostFrame = event.ringFrame;
        stream->metadataLostSince.store (firstLostFrame, std::memory_order_release);
    }
}

void CaptureEngine::updatePeaks (const float* const* input, int numInputChannels, int numFrames) noexcept
{
    if (input == nullptr)
        return;

    const auto count = std::min (numInputChannels, static_cast<int> (stream->inputPeaks.size()));

    for (int channel = 0; channel < count; ++channel)
    {
        float peak = 0.0f;

        for (int i = 0; i < numFrames; ++i)
            peak = std::max (peak, std::abs (input[channel][i]));

        // The GUI may reset the value between these two lines. The worst case is that one meter
        // reading repeats, which does not justify a retry loop here.
        auto& shared = stream->inputPeaks[static_cast<std::size_t> (channel)];

        if (peak > shared.load (std::memory_order_relaxed))
            shared.store (peak, std::memory_order_relaxed);
    }
}

} // namespace cray
