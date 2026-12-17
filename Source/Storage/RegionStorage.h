#pragma once

#include "Capture/CaptureMetadata.h"

#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace cray
{

/** Fingerprint of a sequence of samples. The result does not depend on how the audio was split into
    chunks, so what was captured can be compared with what is read back from the disk. */
class AudioHash
{
public:
    void update (const float* const* audio, int numChannels, int numFrames) noexcept
    {
        for (int i = 0; i < numFrames; ++i)
        {
            for (int channel = 0; channel < numChannels; ++channel)
            {
                std::uint32_t bits = 0;
                std::memcpy (&bits, &audio[channel][i], sizeof (bits));
                value = (value ^ bits) * 1099511628211ull;
                value ^= value >> 32;
            }
        }
    }

    std::uint64_t get() const noexcept { return value; }

private:
    std::uint64_t value = 14695981039346656037ull;
};

enum class RegionOrigin
{
    manualTake,
    automaticCapture
};

/** Metadata for a part of a region that has no discontinuity inside. */
struct RegionSlice
{
    std::int64_t regionOffset = 0;
    std::int64_t numFrames = 0;
    std::int64_t captureStart = 0;
    std::uint64_t passId = 0;
    std::int64_t loopIteration = 0;
    BoundaryReason startReason = BoundaryReason::none;
    TransportInfo transport;      ///< Transport at regionOffset.
};

struct RegionDescription
{
    std::string id;
    std::string name;
    RegionOrigin origin = RegionOrigin::automaticCapture;
    double sampleRate = 0.0;
    int numChannels = 0;

    // Only valid when finalising.
    std::int64_t numFrames = 0;
    std::uint64_t contentHash = 0;
    bool metadataComplete = false;
    std::string incompleteReason;       ///< Not empty if the audio ends before it should.
    std::vector<RegionSlice> slices;
};

enum class FinaliseStatus
{
    inProgress,   ///< There is more to do: call finalise() again.
    succeeded,
    failed
};

/** Destination of one region's audio. Used from a single worker thread. */
class RegionSink
{
public:
    /** Must discard the audio written, unless finalise() was called: from then on it may be the only
        copy, so it is never deleted. */
    virtual ~RegionSink() = default;

    virtual bool append (const float* const* audio, int numFrames, std::string& error) = 0;

    /** Must check that the stored audio is complete and identical to the original before it succeeds.
        Only then is the region considered protected.

        It is called repeatedly with the same region until it stops returning inProgress. Each call
        must be short, because other regions are waiting to be copied before they are overwritten.

        If it fails, location is where the unverified audio was left, if anywhere. If it succeeds,
        error may still describe a lesser problem. */
    virtual FinaliseStatus finalise (const RegionDescription& region, std::string& location, std::string& error) = 0;
};

/** Where protected regions live. The capture core does not know about files. */
class RegionStorage
{
public:
    virtual ~RegionStorage() = default;

    /** Returns nullptr and fills in `error` if it is not possible. */
    virtual std::unique_ptr<RegionSink> open (const RegionDescription& region, std::string& error) = 0;
};

} // namespace cray
