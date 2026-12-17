#include "Capture/TransportTracker.h"

#include <algorithm>
#include <cmath>

namespace cray
{

namespace
{
    std::int64_t distance (std::int64_t a, std::int64_t b) noexcept
    {
        return a > b ? a - b : b - a;
    }

    bool tempoDiffers (const std::optional<double>& a, const std::optional<double>& b) noexcept
    {
        if (a.has_value() != b.has_value())
            return true;

        return a.has_value() && std::abs (*a - *b) > 0.001;
    }
}

void TransportTracker::reset (double newSampleRate) noexcept
{
    *this = TransportTracker();
    sampleRate = newSampleRate;
}

TransportInfo TransportTracker::sanitise (TransportInfo info, double sampleRate) noexcept
{
    if (! info.available)
        return {};

    const auto dropIfNotFinite = [] (std::optional<double>& value)
    {
        if (value && ! std::isfinite (*value))
            value.reset();
    };

    dropIfNotFinite (info.projectSeconds);
    dropIfNotFinite (info.ppqPosition);
    dropIfNotFinite (info.ppqBarStart);
    dropIfNotFinite (info.bpm);
    dropIfNotFinite (info.loopStartPpq);
    dropIfNotFinite (info.loopEndPpq);

    if (info.bpm && *info.bpm <= 0.0)
        info.bpm.reset();

    if (! info.timeSigNumerator || ! info.timeSigDenominator
        || *info.timeSigNumerator <= 0 || *info.timeSigDenominator <= 0)
    {
        info.timeSigNumerator.reset();
        info.timeSigDenominator.reset();
    }

    // The same position in other units, not a guess.
    if (! info.projectFrame && info.projectSeconds && sampleRate > 0.0)
        info.projectFrame = static_cast<std::int64_t> (std::llround (*info.projectSeconds * sampleRate));

    return info;
}

void TransportTracker::setAnchor (const TransportInfo& info) noexcept
{
    anchorFrame = info.projectFrame.value_or (0);
    framesSinceAnchor = 0;
    anchorBpm = info.bpm;
    anchorNumerator = info.timeSigNumerator;
    anchorDenominator = info.timeSigDenominator;
}

void TransportTracker::startPass (bool continuesLoop) noexcept
{
    ++passId;
    loopIteration = continuesLoop ? loopIteration + 1 : 0;
}

void TransportTracker::classifyJump (const TransportInfo& info, std::int64_t delta, Result& result) const noexcept
{
    if (delta > 0)
    {
        result.reason = BoundaryReason::jumpForward;
        return;
    }

    if (info.isLooping && info.loopStartPpq && info.loopEndPpq && info.ppqPosition && info.bpm)
    {
        const auto framesPerQuarter = sampleRate * 60.0 / *info.bpm;
        const auto loopLength = (*info.loopEndPpq - *info.loopStartPpq) * framesPerQuarter;
        const auto overshoot  = (*info.ppqPosition - *info.loopStartPpq) * framesPerQuarter;
        const auto tolerance  = static_cast<double> (positionTolerance);

        // We are just after the loop start, no further than one block: this is a new repetition.
        if (loopLength > 0.0 && overshoot >= -tolerance && overshoot <= previousBlockFrames + tolerance)
        {
            result.reason = BoundaryReason::loopWrap;

            // Only move the boundary back if the size of the jump confirms that the host wrapped
            // inside the previous block. Otherwise the block edge is the only thing we know.
            if (std::abs (static_cast<double> (-delta) - loopLength) <= tolerance)
                result.framesSinceBoundary = std::clamp<std::int64_t> (std::llround (overshoot), 0, previousBlockFrames);

            return;
        }
    }

    result.reason = *info.projectFrame <= positionTolerance ? BoundaryReason::rewind
                                                            : BoundaryReason::jumpBackward;
}

void TransportTracker::checkPosition (TransportInfo& info, Result& result) noexcept
{
    const auto rawFrame = info.projectFrame;

    // JUCE's VST3 wrapper clamps negative project positions to zero, so during a pre-roll the
    // position is stuck while the transport runs. That position is not real: report it unknown.
    const auto frozen = rawFrame && previousFrame && *rawFrame == *previousFrame;
    const auto usable = rawFrame && ! frozen;
    const auto isSecondBlock = framesSinceAnchor == previousBlockFrames;

    if (! usable)
    {
        info.projectFrame.reset();
        info.projectSeconds.reset();
    }

    if (usable != positionKnown)
    {
        result.reason = usable ? BoundaryReason::positionRecovered : BoundaryReason::positionLost;

        // If the stretch was a single block, its position was already the frozen one.
        if (frozen && isSecondBlock)
            result.framesSinceBoundary = framesSinceAnchor;

        positionKnown = usable;
        setAnchor (info);
        return;
    }

    if (! usable || distance (*rawFrame, anchorFrame + framesSinceAnchor) <= positionTolerance)
        return;

    // A pre-roll shorter than one block: the project started inside the previous block.
    if (isSecondBlock && previousFrame && *previousFrame == 0 && *rawFrame > 0 && *rawFrame < previousBlockFrames)
    {
        result.reason = BoundaryReason::positionRecovered;
        result.framesSinceBoundary = *rawFrame;
        result.previousPositionWasClamped = true;
        setAnchor (info);
        return;
    }

    classifyJump (info, *rawFrame - (anchorFrame + framesSinceAnchor), result);
    startPass (result.reason == BoundaryReason::loopWrap);
    setAnchor (info);
}

TransportTracker::Result TransportTracker::advance (const TransportInfo& hostInfo, int numFrames) noexcept
{
    Result result;
    auto info = sanitise (hostInfo, sampleRate);

    const auto playing = info.isPlaying;
    const auto rawFrame = info.projectFrame;
    const auto changedPlayState = ! hasPrevious || playing != wasPlaying;

    if (changedPlayState)
    {
        if (playing)
            result.reason = BoundaryReason::transportStarted;
        else if (hasPrevious)
            result.reason = BoundaryReason::transportStopped;

        positionKnown = rawFrame.has_value();
        startPass (false);
        setAnchor (info);
    }
    else
    {
        if (playing)
            checkPosition (info, result);

        if (result.reason == BoundaryReason::none)
        {
            if (tempoDiffers (info.bpm, anchorBpm))
                result.reason = BoundaryReason::tempoChanged;
            else if (info.timeSigNumerator != anchorNumerator || info.timeSigDenominator != anchorDenominator)
                result.reason = BoundaryReason::timeSignatureChanged;

            if (result.reason != BoundaryReason::none)
                setAnchor (info);
        }
    }

    hasPrevious = true;
    wasPlaying = playing;
    previousFrame = rawFrame;
    previousBlockFrames = numFrames;
    framesSinceAnchor += numFrames;

    result.passId = passId;
    result.loopIteration = loopIteration;
    result.transport = info;
    return result;
}

} // namespace cray
