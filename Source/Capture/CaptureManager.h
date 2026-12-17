#pragma once

#include "Capture/CaptureStream.h"
#include "Storage/RegionStorage.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace cray
{

/** Uninterrupted audio from a single pass of the transport that is still in the circular memory. */
struct PassInfo
{
    std::uint64_t firstSegmentId = 0;   ///< Identifies the pass, even after that segment has expired.
    std::uint64_t passId = 0;
    std::int64_t loopIteration = 0;
    std::uint8_t sources = sourceNone;
    BoundaryReason startReason = BoundaryReason::none;
    TransportInfo transport;

    std::int64_t ringStart = 0;
    std::int64_t ringEnd = 0;
    std::int64_t captureStart = 0;
    std::int64_t availableStart = 0;    ///< Later than ringStart if the beginning was overwritten.
    bool isOpen = false;

    bool isPartiallyOverwritten() const noexcept   { return availableStart > ringStart; }
    std::int64_t availableFrames() const noexcept  { return ringEnd > availableStart ? ringEnd - availableStart : 0; }
};

enum class RegionState
{
    recording,     ///< Manual take in progress. It is already being copied.
    copying,
    verifying,
    isProtected,   ///< Copied, checked, and independent from the circular memory. See isIncomplete.
    failed
};

struct RegionInfo
{
    std::string id;
    std::string name;
    RegionOrigin origin = RegionOrigin::automaticCapture;
    RegionState state = RegionState::copying;
    double sampleRate = 0.0;
    int numChannels = 0;
    std::int64_t totalFrames = 0;
    std::int64_t copiedFrames = 0;
    bool metadataComplete = false;
    bool isIncomplete = false;     ///< The copy failed halfway, and only what came before was saved.
    bool canRetry = false;         ///< All its audio is still in the circular memory.
    std::string location;
    std::string unverifiedLocation;   ///< Where the audio was left if the copy could not be verified.
    std::string error;
};

/** Coherent picture of the whole system, taken under a single lock. */
struct CaptureView
{
    bool hasStream = false;
    double sampleRate = 0.0;
    int numChannels = 0;
    std::int64_t capacityFrames = 0;
    std::int64_t availableFrames = 0;
    std::int64_t writtenFrames = 0;
    std::size_t memoryBytes = 0;
    EngineStatus engine;
    bool takeFailed = false;           ///< The take in progress is no longer being saved.
    std::vector<PassInfo> passes;      ///< Oldest first.
    std::vector<RegionInfo> regions;   ///< Oldest first.
};

struct ProtectResult
{
    bool accepted = false;
    std::string regionId;
    std::int64_t numFrames = 0;
    std::string error;
};

/** Non-real-time half of the capture system.

    It owns the worker thread that receives the audio thread's events and copies regions out of the
    circular memory. None of its functions may be called from the audio thread. */
class CaptureManager
{
public:
    explicit CaptureManager (std::unique_ptr<RegionStorage> storageToUse);

    /** Waits until every region already requested has been copied, so closing a project does not
        lose a recording. */
    ~CaptureManager();

    CaptureManager (const CaptureManager&) = delete;
    CaptureManager& operator= (const CaptureManager&) = delete;

    /** The audio thread must have stopped using the previous stream. Regions still being copied
        keep it alive; everything else in its circular memory is lost. */
    void setStream (std::shared_ptr<CaptureStream> newStream);

    /** Copies [ringStart, ringEnd) to independent storage. It rejects the request, with a reason,
        if any of that audio is no longer available. It never fills in with silence. */
    ProtectResult protectRange (std::int64_t ringStart, std::int64_t ringEnd, const std::string& name);

    /** Protects what is still available of a pass. */
    ProtectResult protectPass (std::uint64_t firstSegmentId);

    /** Protects up to numFrames from the end of the latest pass, without crossing into another. */
    ProtectResult protectLatest (std::int64_t numFrames);

    /** Tries a failed or incomplete region again, if its audio is still in memory. */
    bool retryRegion (const std::string& regionId);

    CaptureView getView();
    std::vector<SegmentInfo> getSegments();
    std::vector<RegionSlice> getRegionSlices (const std::string& regionId);

    /** Highest input level since the last call. */
    float takeInputPeak (int channel);

private:
    struct Span
    {
        std::int64_t start = 0;
        std::int64_t end = 0;
        bool open = false;
    };

    /** A segment, and the pass it belongs to. The pass data is kept in each segment because the
        first ones expire while the rest of the pass is still in memory. */
    struct StoredSegment
    {
        SegmentInfo info;
        std::uint64_t passKey = 0;
        std::int64_t passRingStart = 0;
        std::int64_t passCaptureStart = 0;
        BoundaryReason passStartReason = BoundaryReason::none;
        TransportInfo passTransport;
    };

    struct Region
    {
        RegionInfo info;
        std::shared_ptr<CaptureStream> stream;
        std::vector<Span> spans;
        std::vector<RegionSlice> slices;
        bool sourceClosed = false;      ///< No more spans will be added.
        bool slicesReady = false;       ///< The slices were computed before the stream was replaced.
        bool restartRequested = false;

        // Copy progress. Changed by the worker thread, under the lock.
        std::size_t spanIndex = 0;
        std::int64_t cursor = 0;

        // Worker thread only.
        std::unique_ptr<RegionSink> sink;
        AudioHash hash;
        std::unique_ptr<RegionDescription> finalising;   // Set once all the audio has been copied.

        bool isFinished() const noexcept
        {
            return info.state == RegionState::isProtected || info.state == RegionState::failed;
        }
    };

    static constexpr int copyChunkFrames = 16384;
    static constexpr std::int64_t unlimited = std::numeric_limits<std::int64_t>::max();

    void run();
    bool serviceAllRegions (bool& stopping);
    bool serviceRegion (Region&);
    void copyChunk (Region&, CaptureStream&, std::int64_t start, int numFrames);
    void abandonCopy (Region&, const std::string& error);
    void beginFinalising (Region&, const std::string& incompleteReason);
    void continueFinalising (Region&);
    void failRegion (Region&, const std::string& error);

    void drainEventsLocked();
    void handleEventLocked (const CaptureEvent&);
    void handleTakeEventLocked (const CaptureEvent&);
    void closeOpenTakeLocked (std::int64_t ringFrame);
    void addSegmentLocked (const SegmentInfo&);
    void pruneSegmentsLocked();
    void computeSlicesLocked (Region&) const;
    std::int64_t getSegmentEndLocked (const SegmentInfo&) const;
    bool canRetryLocked (const Region&) const;
    void releaseStreamIfUselessLocked (Region&) const;
    std::vector<PassInfo> buildPassesLocked() const;
    ProtectResult protectRangeLocked (std::int64_t ringStart, std::int64_t ringEnd, const std::string& name);
    ProtectResult protectPassLocked (const PassInfo&, std::int64_t maxFrames);

    const std::unique_ptr<RegionStorage> storage;

    std::mutex mutex;
    std::condition_variable wakeUp;
    bool stopRequested = false;
    bool workAvailable = false;

    // Protected by the mutex.
    std::shared_ptr<CaptureStream> stream;
    std::deque<StoredSegment> segments;
    std::vector<std::shared_ptr<Region>> regions;
    std::shared_ptr<Region> openTake;
    std::int64_t drainedFrames = 0;       ///< All events up to this ring position have been handled.
    std::int64_t openSegmentLimit = unlimited;   ///< Where the open segment stops being reliable.
    int takeCounter = 0;

    // Worker thread only.
    std::vector<std::vector<float>> scratch;

    std::thread worker;                   // Last, so that everything else exists when it starts.
};

} // namespace cray
