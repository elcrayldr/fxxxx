#pragma once

#include "Capture/CaptureStream.h"
#include "Capture/TransportTracker.h"

namespace cray
{

enum class ManualCommand : std::uint8_t
{
    record,   ///< Starts a take, or resumes the paused one.
    pause,
    stop
};

/** Real-time half of the capture system.

    process() runs on the audio thread: it decides whether the block must be stored, writes it to
    the circular memory and announces segment and take boundaries. It only reads the input. */
class CaptureEngine
{
public:
    CaptureEngine() = default;
    CaptureEngine (const CaptureEngine&) = delete;
    CaptureEngine& operator= (const CaptureEngine&) = delete;

    //==============================================================================
    // Host thread, only while process() cannot run (prepareToPlay or the destructor).

    /** The stream must outlive its use here. Pass nullptr to stop capturing. */
    void setStream (CaptureStream* newStream) noexcept;

    /** Closes the open segment and take of the current stream. */
    void finishStream() noexcept;

    /** The host stopped and restarted the processing without changing the configuration. */
    void notifyProcessingRestarted() noexcept   { pendingGap = true; }

    //==============================================================================
    // Message thread.

    /** Returns false if the queue is full, which means the host is not processing audio. */
    bool pushCommand (ManualCommand command) noexcept   { return commands.push (command); }

    //==============================================================================
    // Any thread.

    void setAutoCaptureEnabled (bool enabled) noexcept  { autoEnabled.store (enabled, std::memory_order_relaxed); }
    bool isAutoCaptureEnabled() const noexcept          { return autoEnabled.load (std::memory_order_relaxed); }

    //==============================================================================
    // Audio thread.

    /** captureAllowed is false while bypassed or rendering offline: the transport is still
        followed, but nothing is stored. */
    void process (const float* const* input, int numInputChannels, int numFrames,
                  const TransportInfo& hostInfo, bool captureAllowed) noexcept;

private:
    /** Segment events leave this many slots free, so a flood of them can never lose a REC or STOP. */
    static constexpr std::size_t slotsReservedForTakes = 64;

    std::int64_t ringPosition() const noexcept   { return stream->audio.getWrittenFrames(); }

    void handleCommands() noexcept;
    /** Closes the open segment, if there is one, and opens another at the same frame. */
    void startSegment (std::int64_t ringFrame, std::int64_t captureFrame, BoundaryReason reason,
                       std::uint8_t sources, const TransportTracker::Result& position) noexcept;
    void closeSegment (std::int64_t ringFrame, BoundaryReason reason) noexcept;
    void emitTakeEvent (CaptureEvent::Type type) noexcept;
    void emit (CaptureEvent& event, std::size_t reserve) noexcept;
    void updatePeaks (const float* const* input, int numInputChannels, int numFrames) noexcept;

    CaptureStream* stream = nullptr;
    TransportTracker tracker;
    SpscQueue<ManualCommand, 64> commands;
    std::atomic<bool> autoEnabled { true };

    // Audio thread only.
    EngineStatus status;
    std::uint64_t takeId = 0;
    std::uint64_t segmentId = 0;
    std::int64_t firstLostFrame = -1;      // Where the first event that did not fit in the queue happened.
    std::int64_t segmentRingStart = 0;
    std::uint8_t segmentSources = sourceNone;
    bool segmentOpen = false;
    bool metadataLost = false;
    bool pendingGap = false;
};

} // namespace cray
