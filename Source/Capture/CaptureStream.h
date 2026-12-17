#pragma once

#include "Capture/CaptureMetadata.h"
#include "Capture/CircularAudioBuffer.h"
#include "Capture/LockFree.h"

#include <array>
#include <atomic>

namespace cray
{

/** Everything the audio thread shares with the rest of the plugin for one audio configuration.

    The sample rate and channel count never change during the life of a stream. If the host changes
    them, a new stream is created, and regions still being copied keep the old one alive. */
struct CaptureStream
{
    static constexpr std::size_t eventCapacity = 8192;

    /** Allocates all the memory. Never create one on the audio thread. */
    CaptureStream (double rate, int numChannels, std::int64_t capacityFrames)
        : sampleRate (rate), audio (numChannels, capacityFrames)
    {
    }

    const double sampleRate;
    CircularAudioBuffer audio;
    SpscQueue<CaptureEvent, eventCapacity> events;
    TripleBuffer<EngineStatus> status;

    /** Ring frame from which segment boundaries are unknown because the queue is full, or -1.
        The audio thread sets it before it publishes the audio that follows. */
    std::atomic<std::int64_t> metadataLostSince { -1 };

    /** Input peaks since the GUI last took them. */
    std::array<std::atomic<float>, 2> inputPeaks {};
};

} // namespace cray
