#pragma once

#include "Capture/CaptureMetadata.h"

namespace cray
{

/** Compares each block's transport with the previous one and reports discontinuities.

    Audio thread only. Pure logic: no allocation, no locks and no JUCE, so it can be tested alone.
    It must see every block the host delivers, whether or not that block is being captured. */
class TransportTracker
{
public:
    /** Hosts may round the project position. Differences up to this many frames from where the
        segment should be are treated as rounding, not as a jump (0.7 ms at 48 kHz). */
    static constexpr std::int64_t positionTolerance = 32;

    struct Result
    {
        BoundaryReason reason = BoundaryReason::none;

        /** How many frames BEFORE this block the discontinuity really happened. Hosts that wrap a
            loop in the middle of a block only reveal it at the start of the next one. */
        std::int64_t framesSinceBoundary = 0;

        /** The project started inside the previous block, so the position given for it was not real. */
        bool previousPositionWasClamped = false;

        std::uint64_t passId = 0;
        std::int64_t loopIteration = 0;

        /** Transport at the first frame of this block. Its project position is empty if unknown. */
        TransportInfo transport;
    };

    void reset (double newSampleRate) noexcept;

    /** numFrames must be greater than zero. */
    Result advance (const TransportInfo& hostInfo, int numFrames) noexcept;

private:
    static TransportInfo sanitise (TransportInfo info, double sampleRate) noexcept;

    void setAnchor (const TransportInfo& info) noexcept;
    void startPass (bool continuesLoop) noexcept;
    void checkPosition (TransportInfo& info, Result& result) noexcept;
    void classifyJump (const TransportInfo& info, std::int64_t delta, Result& result) const noexcept;

    double sampleRate = 0.0;
    bool hasPrevious = false;
    bool wasPlaying = false;
    bool positionKnown = false;
    std::optional<std::int64_t> previousFrame;
    int previousBlockFrames = 0;

    // The project position is checked against the start of the current stretch, not against the
    // previous block, so that tiny per-block errors cannot add up unnoticed.
    std::int64_t anchorFrame = 0;
    std::int64_t framesSinceAnchor = 0;
    std::optional<double> anchorBpm;
    std::optional<int> anchorNumerator, anchorDenominator;

    std::uint64_t passId = 0;
    std::int64_t loopIteration = 0;
};

} // namespace cray
