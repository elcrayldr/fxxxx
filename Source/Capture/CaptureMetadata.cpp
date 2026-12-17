#include "Capture/CaptureMetadata.h"

#include <cmath>

namespace cray
{

TransportInfo shiftTransport (const TransportInfo& info, std::int64_t frames, double sampleRate) noexcept
{
    auto result = info;

    if (frames == 0 || ! info.isPlaying || sampleRate <= 0.0)
        return result;

    const auto seconds = static_cast<double> (frames) / sampleRate;

    if (info.projectFrame)
        result.projectFrame = *info.projectFrame + frames;

    if (info.projectSeconds)
        result.projectSeconds = *info.projectSeconds + seconds;

    // Without a tempo there is no honest way to move a musical position.
    if (! info.ppqPosition || ! info.bpm)
    {
        result.ppqPosition.reset();
        result.ppqBarStart.reset();
        return result;
    }

    result.ppqPosition = *info.ppqPosition + seconds * *info.bpm / 60.0;

    if (info.ppqBarStart && info.timeSigNumerator && info.timeSigDenominator)
    {
        const auto barLength = 4.0 * *info.timeSigNumerator / *info.timeSigDenominator;
        const auto bars = std::floor ((*result.ppqPosition - *info.ppqBarStart) / barLength);
        result.ppqBarStart = *info.ppqBarStart + bars * barLength;
    }
    else
    {
        result.ppqBarStart.reset();
    }

    return result;
}

const char* toString (BoundaryReason reason) noexcept
{
    switch (reason)
    {
        case BoundaryReason::none:                 return "none";
        case BoundaryReason::captureStarted:       return "captureStarted";
        case BoundaryReason::captureSuspended:     return "captureSuspended";
        case BoundaryReason::transportStarted:     return "transportStarted";
        case BoundaryReason::transportStopped:     return "transportStopped";
        case BoundaryReason::loopWrap:             return "loopWrap";
        case BoundaryReason::jumpForward:          return "jumpForward";
        case BoundaryReason::jumpBackward:         return "jumpBackward";
        case BoundaryReason::rewind:               return "rewind";
        case BoundaryReason::tempoChanged:         return "tempoChanged";
        case BoundaryReason::timeSignatureChanged: return "timeSignatureChanged";
        case BoundaryReason::positionLost:         return "positionLost";
        case BoundaryReason::positionRecovered:    return "positionRecovered";
        case BoundaryReason::sourceChanged:        return "sourceChanged";
        case BoundaryReason::processingGap:        return "processingGap";
        case BoundaryReason::eventOverflow:        return "eventOverflow";
        case BoundaryReason::streamEnded:          return "streamEnded";
    }

    return "unknown";
}

} // namespace cray
