#pragma once

#include <cstdint>
#include <optional>

namespace cray
{

/** What the host said about its transport at the first frame of a block.
    An empty optional means "the host did not provide it". Values are never invented. */
struct TransportInfo
{
    bool available   = false;   ///< False if the host gave no transport information at all.
    bool isPlaying   = false;
    bool isRecording = false;
    bool isLooping   = false;

    std::optional<std::int64_t> projectFrame;
    std::optional<double> projectSeconds;
    std::optional<double> ppqPosition;
    std::optional<double> ppqBarStart;
    std::optional<double> bpm;
    std::optional<int> timeSigNumerator;
    std::optional<int> timeSigDenominator;
    std::optional<double> loopStartPpq;
    std::optional<double> loopEndPpq;
};

/** Returns the transport position `frames` later (or earlier, if negative), assuming the tempo of
    `info` stays constant. A stopped transport does not move. */
TransportInfo shiftTransport (const TransportInfo& info, std::int64_t frames, double sampleRate) noexcept;

/** Why a segment starts or ends. */
enum class BoundaryReason : std::uint8_t
{
    none,
    captureStarted,
    captureSuspended,       ///< Auto turned off, bypass, or the host is rendering offline.
    transportStarted,
    transportStopped,
    loopWrap,
    jumpForward,
    jumpBackward,
    rewind,
    tempoChanged,
    timeSignatureChanged,
    positionLost,
    positionRecovered,
    sourceChanged,          ///< Manual or automatic capture joined or left.
    processingGap,          ///< The host deactivated and reactivated the plugin.
    eventOverflow,          ///< Metadata was lost; the audio was not.
    streamEnded             ///< Sample rate, channels or capacity changed, or the plugin closed.
};

const char* toString (BoundaryReason reason) noexcept;

enum CaptureSource : std::uint8_t
{
    sourceNone   = 0,
    sourceAuto   = 1,
    sourceManual = 2
};

/** A stretch of audio with no discontinuity inside it.

    It keeps the two time references separate:
      - ring/capture frames only ever grow;
      - the project position (in `transport`) may jump, repeat, or be unknown. */
struct SegmentInfo
{
    std::uint64_t id = 0;
    std::uint64_t passId = 0;         ///< Changes on every start, stop, jump and loop repetition.
    std::int64_t loopIteration = 0;   ///< 0 for the first pass of a cycle, then 1, 2, 3...
    std::uint8_t sources = sourceNone;

    std::int64_t ringStart = 0;       ///< Position in the circular memory (stored frames).
    std::int64_t ringEnd = -1;        ///< -1 while the segment is still growing.
    std::int64_t captureStart = 0;    ///< Frames received by the plugin, stored or not.

    BoundaryReason startReason = BoundaryReason::none;
    BoundaryReason endReason = BoundaryReason::none;

    TransportInfo transport;          ///< Transport at ringStart.

    bool isOpen() const noexcept { return ringEnd < 0; }
};

/** Messages from the audio thread to the CaptureManager. */
struct CaptureEvent
{
    enum class Type : std::uint8_t
    {
        segmentBegin,
        segmentEnd,
        takeStarted,
        takePaused,
        takeResumed,
        takeStopped
    };

    std::int64_t lostSince = -1;      ///< If earlier events were lost, ring frame of the first one.
    Type type = Type::segmentBegin;
    std::int64_t ringFrame = 0;
    std::uint64_t takeId = 0;
    BoundaryReason reason = BoundaryReason::none;
    SegmentInfo segment;
};

enum class ManualState : std::uint8_t
{
    idle,
    recording,
    paused
};

/** State of the capture engine at the end of a block, as published by the audio thread. */
struct EngineStatus
{
    std::uint64_t blocksProcessed = 0;
    std::int64_t receivedFrames = 0;
    std::int64_t takeFrames = 0;
    std::uint64_t droppedEvents = 0;
    std::uint64_t passId = 0;
    std::int64_t loopIteration = 0;
    ManualState manualState = ManualState::idle;
    std::uint8_t activeSources = sourceNone;
    bool captureAllowed = true;       ///< False while bypassed or rendering offline.
    TransportInfo transport;
};

} // namespace cray
