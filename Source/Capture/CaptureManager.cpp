#include "Capture/CaptureManager.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <exception>
#include <new>
#include <random>

namespace cray
{

namespace
{
    constexpr auto overwrittenMessage =
        "Parte del audio ya se ha sobrescrito en la memoria circular y no se puede recuperar.";

    std::string makeUniqueId()
    {
        std::random_device device;
        std::string id;

        for (int i = 0; i < 4; ++i)
        {
            char text[9] {};
            std::snprintf (text, sizeof (text), "%08x", static_cast<unsigned int> (device()));
            id += text;
        }

        return id;
    }

    std::string makeNumberedName (const char* prefix, std::uint64_t number)
    {
        char text[64] {};
        std::snprintf (text, sizeof (text), "%s %03llu", prefix, static_cast<unsigned long long> (number));
        return text;
    }

    RegionDescription describe (const RegionInfo& info)
    {
        RegionDescription description;
        description.id = info.id;
        description.name = info.name;
        description.origin = info.origin;
        description.sampleRate = info.sampleRate;
        description.numChannels = info.numChannels;
        return description;
    }

    /** Keeps the part of the metadata that describes the first numFrames. */
    std::vector<RegionSlice> truncateSlices (std::vector<RegionSlice> slices, std::int64_t numFrames)
    {
        while (! slices.empty() && slices.back().regionOffset >= numFrames)
            slices.pop_back();

        if (! slices.empty())
            slices.back().numFrames = std::min (slices.back().numFrames, numFrames - slices.back().regionOffset);

        return slices;
    }
}

CaptureManager::CaptureManager (std::unique_ptr<RegionStorage> storageToUse)
    : storage (std::move (storageToUse))
{
    worker = std::thread ([this] { run(); });
}

CaptureManager::~CaptureManager()
{
    {
        const std::lock_guard<std::mutex> lock (mutex);
        stopRequested = true;
    }

    wakeUp.notify_all();
    worker.join();
}

//==============================================================================
// Worker thread

void CaptureManager::run()
{
    auto remainingErrorsWhileStopping = 50;

    for (;;)
    {
        auto stopping = false;
        auto didWork = false;

        try
        {
            didWork = serviceAllRegions (stopping);
        }
        catch (const std::exception&)
        {
            // Out of memory. An exception that left this thread would close the DAW, so wait for a
            // moment and try again. The limit is there because closing a project must always end.
            if (stopping && --remainingErrorsWhileStopping > 0)
                stopping = false;

            std::this_thread::sleep_for (std::chrono::milliseconds (20));
        }

        if (didWork)
            continue;

        if (stopping)
            return;

        std::unique_lock<std::mutex> lock (mutex);
        wakeUp.wait_for (lock, std::chrono::milliseconds (20), [this] { return stopRequested || workAvailable; });
        workAvailable = false;
    }
}

bool CaptureManager::serviceAllRegions (bool& stopping)
{
    std::vector<std::shared_ptr<Region>> active;

    {
        const std::lock_guard<std::mutex> lock (mutex);
        stopping = stopRequested;
        drainEventsLocked();

        if (stopping)
            closeOpenTakeLocked (drainedFrames);

        for (const auto& region : regions)
            if (! region->isFinished())
                active.push_back (region);
    }

    auto didWork = false;

    // One small step of each, so that a long region does not leave the others waiting until the
    // circular memory overwrites them.
    for (const auto& region : active)
        didWork = serviceRegion (*region) || didWork;

    return didWork;
}

bool CaptureManager::serviceRegion (Region& region)
{
    try
    {
        std::shared_ptr<CaptureStream> source;
        std::int64_t start = 0;
        int numFrames = 0;

        {
            const std::lock_guard<std::mutex> lock (mutex);

            if (region.isFinished())
                return false;

            if (region.restartRequested)
            {
                region.restartRequested = false;
                region.sink.reset();
                region.finalising.reset();
                region.hash = {};
                region.spanIndex = 0;
                region.cursor = region.spans.front().start;
                region.info.copiedFrames = 0;
            }

            if (region.finalising == nullptr)
            {
                // Skip the spans that have already been copied in full.
                while (region.spanIndex < region.spans.size()
                       && ! region.spans[region.spanIndex].open
                       && region.cursor >= region.spans[region.spanIndex].end)
                {
                    if (++region.spanIndex < region.spans.size())
                        region.cursor = region.spans[region.spanIndex].start;
                }

                if (region.spanIndex < region.spans.size())
                {
                    const auto& span = region.spans[region.spanIndex];
                    const auto limit = span.open ? drainedFrames : span.end;
                    numFrames = static_cast<int> (std::clamp<std::int64_t> (limit - region.cursor, 0, copyChunkFrames));
                    start = region.cursor;

                    if (numFrames == 0)
                        return false;
                }
                else if (! region.sourceClosed)
                {
                    return false;   // Paused take: there may be more audio later.
                }

                source = region.stream;
            }
        }

        if (region.finalising != nullptr)
            continueFinalising (region);
        else if (numFrames == 0)
            beginFinalising (region, {});
        else if (source != nullptr)
            copyChunk (region, *source, start, numFrames);
        else
            abandonCopy (region, overwrittenMessage);
    }
    catch (const std::exception& e)
    {
        const auto error = std::string ("Error al copiar el audio: ") + e.what();

        if (region.finalising == nullptr)
            abandonCopy (region, error);
        else
            failRegion (region, error);
    }

    return true;
}

void CaptureManager::copyChunk (Region& region, CaptureStream& source, std::int64_t start, int numFrames)
{
    std::string error;

    if (region.sink == nullptr)
    {
        region.sink = storage->open (describe (region.info), error);

        if (region.sink == nullptr)
        {
            failRegion (region, error.empty() ? "No se pudo abrir el almacenamiento." : error);
            return;
        }
    }

    const auto numChannels = static_cast<std::size_t> (source.audio.getNumChannels());

    while (scratch.size() < numChannels)
        scratch.emplace_back (static_cast<std::size_t> (copyChunkFrames));

    std::vector<float*> pointers;

    for (std::size_t channel = 0; channel < numChannels; ++channel)
        pointers.push_back (scratch[channel].data());

    const auto status = source.audio.read (start, numFrames, pointers.data());

    if (status != CircularAudioBuffer::ReadStatus::ok)
    {
        abandonCopy (region, status == CircularAudioBuffer::ReadStatus::overwritten
                                 ? overwrittenMessage
                                 : "Error interno: se pidió audio que todavía no existe.");
        return;
    }

    if (! region.sink->append (pointers.data(), numFrames, error))
    {
        abandonCopy (region, error.empty() ? "No se pudo escribir el audio." : error);
        return;
    }

    region.hash.update (pointers.data(), static_cast<int> (numChannels), numFrames);

    const std::lock_guard<std::mutex> lock (mutex);
    region.cursor += numFrames;
    region.info.copiedFrames += numFrames;
}

void CaptureManager::abandonCopy (Region& region, const std::string& error)
{
    // What was already copied may be the only copy of a long take. Save it, marked as incomplete.
    if (region.sink != nullptr && region.info.copiedFrames > 0)
        beginFinalising (region, error);
    else
        failRegion (region, error);
}

void CaptureManager::beginFinalising (Region& region, const std::string& incompleteReason)
{
    auto description = std::make_unique<RegionDescription> (describe (region.info));
    description->numFrames = region.info.copiedFrames;
    description->contentHash = region.hash.get();
    description->incompleteReason = incompleteReason;

    if (description->numFrames == 0 || region.sink == nullptr)
    {
        failRegion (region, "La captura está vacía: el DAW no envió audio mientras se grababa.");
        return;
    }

    const std::lock_guard<std::mutex> lock (mutex);

    if (! region.slicesReady)
        computeSlicesLocked (region);

    description->slices = truncateSlices (region.slices, description->numFrames);
    std::int64_t described = 0;

    for (const auto& slice : description->slices)
        described += slice.numFrames;

    description->metadataComplete = described == description->numFrames;
    region.info.state = RegionState::verifying;
    region.finalising = std::move (description);
}

void CaptureManager::continueFinalising (Region& region)
{
    std::string location, error;
    const auto status = region.sink->finalise (*region.finalising, location, error);

    if (status == FinaliseStatus::inProgress)
        return;

    auto& description = *region.finalising;

    if (status == FinaliseStatus::failed)
    {
        if (error.empty())
            error = "La copia no superó la verificación.";

        error = description.incompleteReason.empty() ? error : description.incompleteReason + " " + error;

        {
            const std::lock_guard<std::mutex> lock (mutex);
            region.info.unverifiedLocation = location;
        }

        failRegion (region, error);
        return;
    }

    region.sink.reset();

    const std::lock_guard<std::mutex> lock (mutex);
    const auto isIncomplete = ! description.incompleteReason.empty();

    // A second attempt may get less far than the first. Both files exist; show the longer one.
    if (! isIncomplete || region.info.location.empty() || description.numFrames > region.info.totalFrames)
    {
        region.info.location = location;
        region.info.isIncomplete = isIncomplete;
        region.info.totalFrames = description.numFrames;
        region.info.metadataComplete = description.metadataComplete;
        region.slices = std::move (description.slices);
    }

    region.info.error = isIncomplete ? description.incompleteReason : error;
    region.info.state = RegionState::isProtected;
    region.finalising.reset();
    releaseStreamIfUselessLocked (region);
}

void CaptureManager::failRegion (Region& region, const std::string& error)
{
    region.sink.reset();
    region.finalising.reset();

    const std::lock_guard<std::mutex> lock (mutex);

    // If this was a second attempt, the incomplete copy that the first one saved is still there.
    region.info.state = region.info.location.empty() ? RegionState::failed : RegionState::isProtected;
    releaseStreamIfUselessLocked (region);
    region.info.error = error;
}

//==============================================================================
// Events from the audio thread

void CaptureManager::drainEventsLocked()
{
    if (stream == nullptr)
        return;

    // The order matters. The audio thread pushes an event, or marks it as lost, BEFORE publishing
    // the audio that follows it. So after reading this position, every event up to it is already in
    // the queue or covered by the mark.
    const auto written = stream->audio.getWrittenFrames();
    const auto lostSince = stream->metadataLostSince.load (std::memory_order_acquire);
    openSegmentLimit = lostSince >= 0 ? lostSince : unlimited;

    CaptureEvent event;

    while (stream->events.pop (event))
    {
        handleEventLocked (event);

        if (event.lostSince >= 0 && event.lostSince == lostSince)
            openSegmentLimit = unlimited;   // That gap is already closed.
    }

    drainedFrames = std::max (drainedFrames, written);
    pruneSegmentsLocked();
}

void CaptureManager::handleEventLocked (const CaptureEvent& event)
{
    if (event.lostSince >= 0 && ! segments.empty() && segments.back().info.isOpen())
    {
        // Events were lost before this one, perhaps the end of this segment. Keep only the part
        // that is known to belong to it.
        auto& segment = segments.back().info;
        segment.ringEnd = std::max (segment.ringStart, event.lostSince);
        segment.endReason = BoundaryReason::eventOverflow;

        if (segment.ringEnd == segment.ringStart)
            segments.pop_back();
    }

    switch (event.type)
    {
        case CaptureEvent::Type::segmentBegin:
            addSegmentLocked (event.segment);
            break;

        case CaptureEvent::Type::segmentEnd:
            if (! segments.empty() && segments.back().info.id == event.segment.id && segments.back().info.isOpen())
            {
                auto& segment = segments.back().info;
                segment.ringEnd = event.ringFrame;
                segment.endReason = event.reason;

                if (segment.ringEnd <= segment.ringStart)
                    segments.pop_back();
            }
            break;

        case CaptureEvent::Type::takeStarted:
        case CaptureEvent::Type::takePaused:
        case CaptureEvent::Type::takeResumed:
        case CaptureEvent::Type::takeStopped:
            handleTakeEventLocked (event);
            break;
    }

    drainedFrames = std::max (drainedFrames, event.ringFrame);
}

void CaptureManager::addSegmentLocked (const SegmentInfo& segment)
{
    StoredSegment stored;
    stored.info = segment;
    stored.passKey = segment.id;
    stored.passRingStart = segment.ringStart;
    stored.passCaptureStart = segment.captureStart;
    stored.passStartReason = segment.startReason;
    stored.passTransport = segment.transport;

    if (! segments.empty())
    {
        const auto& previous = segments.back();
        const auto isContinuation = previous.info.passId == segment.passId
                                 && previous.info.ringEnd == segment.ringStart
                                 && previous.info.captureStart + (previous.info.ringEnd - previous.info.ringStart)
                                        == segment.captureStart
                                 && segment.startReason != BoundaryReason::processingGap;

        if (isContinuation)
        {
            stored = previous;
            stored.info = segment;
        }
    }

    segments.push_back (stored);
}

void CaptureManager::handleTakeEventLocked (const CaptureEvent& event)
{
    if (event.type == CaptureEvent::Type::takeStarted)
    {
        closeOpenTakeLocked (event.ringFrame);

        auto region = std::make_shared<Region>();
        region->info.id = makeUniqueId();
        region->info.name = makeNumberedName ("Captura", static_cast<std::uint64_t> (++takeCounter));
        region->info.origin = RegionOrigin::manualTake;
        region->info.state = RegionState::recording;
        region->info.sampleRate = stream->sampleRate;
        region->info.numChannels = stream->audio.getNumChannels();
        region->stream = stream;
        region->spans.push_back ({ event.ringFrame, event.ringFrame, true });
        region->cursor = event.ringFrame;

        regions.push_back (region);
        openTake = region;
        return;
    }

    if (openTake == nullptr)
        return;

    if (event.type == CaptureEvent::Type::takeStopped)
    {
        closeOpenTakeLocked (event.ringFrame);
    }
    else if (event.type == CaptureEvent::Type::takePaused)
    {
        openTake->spans.back().end = event.ringFrame;
        openTake->spans.back().open = false;
    }
    else if (event.type == CaptureEvent::Type::takeResumed)
    {
        // If the worker had finished the earlier spans, its cursor must jump to the new one.
        if (openTake->spanIndex == openTake->spans.size())
            openTake->cursor = event.ringFrame;

        openTake->spans.push_back ({ event.ringFrame, event.ringFrame, true });
    }
}

void CaptureManager::closeOpenTakeLocked (std::int64_t ringFrame)
{
    if (openTake == nullptr)
        return;

    auto& span = openTake->spans.back();

    if (span.open)
    {
        span.end = std::max (span.start, ringFrame);
        span.open = false;
    }

    openTake->sourceClosed = true;

    if (openTake->info.state == RegionState::recording)
        openTake->info.state = RegionState::copying;

    openTake.reset();
}

void CaptureManager::pruneSegmentsLocked()
{
    auto oldestNeeded = drainedFrames - stream->audio.getCapacityFrames();

    for (const auto& region : regions)
        if (! region->isFinished() && region->stream == stream)
            oldestNeeded = std::min (oldestNeeded, region->spans.front().start);

    while (! segments.empty() && ! segments.front().info.isOpen() && segments.front().info.ringEnd <= oldestNeeded)
        segments.pop_front();
}

std::int64_t CaptureManager::getSegmentEndLocked (const SegmentInfo& segment) const
{
    return segment.isOpen() ? std::max (segment.ringStart, std::min (drainedFrames, openSegmentLimit))
                            : segment.ringEnd;
}

void CaptureManager::computeSlicesLocked (Region& region) const
{
    region.slices.clear();

    try
    {
        std::int64_t regionOffset = 0;

        for (const auto& span : region.spans)
        {
            const auto spanEnd = span.open ? drainedFrames : span.end;

            for (const auto& stored : segments)
            {
                const auto& segment = stored.info;
                const auto start = std::max (span.start, segment.ringStart);
                const auto end = std::min (spanEnd, getSegmentEndLocked (segment));

                if (end <= start)
                    continue;

                const auto offsetInSegment = start - segment.ringStart;

                RegionSlice slice;
                slice.regionOffset = regionOffset + (start - span.start);
                slice.numFrames = end - start;
                slice.captureStart = segment.captureStart + offsetInSegment;
                slice.passId = segment.passId;
                slice.loopIteration = segment.loopIteration;
                slice.startReason = segment.startReason;
                slice.transport = shiftTransport (segment.transport, offsetInSegment, region.info.sampleRate);
                region.slices.push_back (slice);
            }

            regionOffset += spanEnd - span.start;
        }
    }
    catch (const std::bad_alloc&)
    {
        region.slices.clear();   // The audio matters more: it is saved without metadata, and says so.
    }
}

bool CaptureManager::canRetryLocked (const Region& region) const
{
    const auto hasProblem = region.info.state == RegionState::failed
                         || (region.info.state == RegionState::isProtected && region.info.isIncomplete);

    if (! hasProblem || region.stream == nullptr || region.stream != stream)
        return false;

    const auto& first = region.spans.front();
    const auto isEmpty = region.spans.size() == 1 && (first.open ? drainedFrames : first.end) <= first.start;
    return ! isEmpty && first.start >= stream->audio.getOldestFrame();
}

void CaptureManager::releaseStreamIfUselessLocked (Region& region) const
{
    if (region.isFinished() && ! canRetryLocked (region))
        region.stream.reset();
}

//==============================================================================
// Requests

void CaptureManager::setStream (std::shared_ptr<CaptureStream> newStream)
{
    {
        const std::lock_guard<std::mutex> lock (mutex);

        if (stream != nullptr)
        {
            drainEventsLocked();
            closeOpenTakeLocked (drainedFrames);

            // The segment list belongs to the old stream, so take what its regions need now.
            for (const auto& region : regions)
            {
                if (region->stream == stream && ! region->isFinished() && ! region->slicesReady)
                {
                    computeSlicesLocked (*region);
                    region->slicesReady = true;
                }
            }
        }

        stream = std::move (newStream);
        segments.clear();
        drainedFrames = 0;
        openSegmentLimit = unlimited;
        workAvailable = true;

        // Nothing that has finished may keep hundreds of megabytes of the old memory alive.
        for (const auto& region : regions)
            releaseStreamIfUselessLocked (*region);
    }

    wakeUp.notify_all();
}

ProtectResult CaptureManager::protectRange (std::int64_t ringStart, std::int64_t ringEnd, const std::string& name)
{
    const std::lock_guard<std::mutex> lock (mutex);
    drainEventsLocked();
    return protectRangeLocked (ringStart, ringEnd, name);
}

ProtectResult CaptureManager::protectPass (std::uint64_t firstSegmentId)
{
    const std::lock_guard<std::mutex> lock (mutex);
    drainEventsLocked();

    for (const auto& pass : buildPassesLocked())
        if (pass.firstSegmentId == firstSegmentId)
            return protectPassLocked (pass, pass.availableFrames());

    ProtectResult result;
    result.error = overwrittenMessage;
    return result;
}

ProtectResult CaptureManager::protectLatest (std::int64_t numFrames)
{
    const std::lock_guard<std::mutex> lock (mutex);
    drainEventsLocked();
    const auto passes = buildPassesLocked();

    if (passes.empty())
    {
        ProtectResult result;
        result.error = "Todavía no hay audio capturado.";
        return result;
    }

    return protectPassLocked (passes.back(), numFrames);
}

ProtectResult CaptureManager::protectPassLocked (const PassInfo& pass, std::int64_t maxFrames)
{
    const auto start = std::max (pass.availableStart, pass.ringEnd - maxFrames);
    return protectRangeLocked (start, pass.ringEnd, makeNumberedName ("Pasada", pass.passId));
}

ProtectResult CaptureManager::protectRangeLocked (std::int64_t ringStart, std::int64_t ringEnd, const std::string& name)
{
    ProtectResult result;

    if (stream == nullptr)
        result.error = "No hay memoria de captura activa.";
    else if (ringStart < 0 || ringEnd <= ringStart)
        result.error = "El fragmento pedido no es válido.";
    else if (ringEnd > drainedFrames)
        result.error = "El fragmento pedido todavía no se ha capturado.";
    else if (ringStart < stream->audio.getOldestFrame())
        result.error = overwrittenMessage;

    if (! result.error.empty())
        return result;

    auto region = std::make_shared<Region>();
    region->info.id = makeUniqueId();
    region->info.name = name;
    region->info.origin = RegionOrigin::automaticCapture;
    region->info.state = RegionState::copying;
    region->info.sampleRate = stream->sampleRate;
    region->info.numChannels = stream->audio.getNumChannels();
    region->stream = stream;
    region->spans.push_back ({ ringStart, ringEnd, false });
    region->cursor = ringStart;
    region->sourceClosed = true;
    regions.push_back (region);

    result.accepted = true;
    result.regionId = region->info.id;
    result.numFrames = ringEnd - ringStart;
    workAvailable = true;
    wakeUp.notify_all();
    return result;
}

bool CaptureManager::retryRegion (const std::string& regionId)
{
    const std::lock_guard<std::mutex> lock (mutex);

    for (const auto& region : regions)
    {
        if (region->info.id != regionId || ! canRetryLocked (*region))
            continue;

        region->info.state = region->sourceClosed ? RegionState::copying : RegionState::recording;
        region->info.error.clear();
        region->slicesReady = false;
        region->restartRequested = true;
        workAvailable = true;
        wakeUp.notify_all();
        return true;
    }

    return false;
}

//==============================================================================
// Views

std::vector<PassInfo> CaptureManager::buildPassesLocked() const
{
    std::vector<PassInfo> passes;

    if (stream == nullptr)
        return passes;

    const auto oldest = stream->audio.getOldestFrame();

    // The oldest audio is about to be overwritten. Leave half a second of room for the copy to start.
    const auto safeOldest = oldest > 0 ? oldest + static_cast<std::int64_t> (stream->sampleRate * 0.5) : 0;

    for (const auto& stored : segments)
    {
        const auto& segment = stored.info;
        const auto end = getSegmentEndLocked (segment);

        if (end <= safeOldest || end <= segment.ringStart)
            continue;

        if (passes.empty() || passes.back().firstSegmentId != stored.passKey)
        {
            PassInfo pass;
            pass.firstSegmentId = stored.passKey;
            pass.passId = segment.passId;
            pass.loopIteration = segment.loopIteration;
            pass.startReason = stored.passStartReason;
            pass.transport = stored.passTransport;
            pass.ringStart = stored.passRingStart;
            pass.captureStart = stored.passCaptureStart;
            pass.availableStart = std::max (stored.passRingStart, safeOldest);
            passes.push_back (pass);
        }

        auto& pass = passes.back();
        pass.sources = static_cast<std::uint8_t> (pass.sources | segment.sources);
        pass.ringEnd = end;
        pass.isOpen = segment.isOpen();
    }

    return passes;
}

CaptureView CaptureManager::getView()
{
    const std::lock_guard<std::mutex> lock (mutex);
    drainEventsLocked();

    CaptureView view;

    if (stream != nullptr)
    {
        view.hasStream = true;
        view.sampleRate = stream->sampleRate;
        view.numChannels = stream->audio.getNumChannels();
        view.capacityFrames = stream->audio.getCapacityFrames();
        view.writtenFrames = drainedFrames;
        view.availableFrames = std::min (drainedFrames, view.capacityFrames);
        view.memoryBytes = stream->audio.getMemoryBytes();
        view.engine = stream->status.read();
        view.passes = buildPassesLocked();
        view.takeFailed = openTake != nullptr && openTake->info.state != RegionState::recording;
    }

    for (const auto& region : regions)
    {
        auto info = region->info;
        info.canRetry = canRetryLocked (*region);

        if (info.state != RegionState::isProtected)
        {
            info.totalFrames = 0;

            for (const auto& span : region->spans)
                info.totalFrames += std::max<std::int64_t> (0, (span.open ? drainedFrames : span.end) - span.start);
        }

        view.regions.push_back (std::move (info));
    }

    return view;
}

std::vector<SegmentInfo> CaptureManager::getSegments()
{
    const std::lock_guard<std::mutex> lock (mutex);
    drainEventsLocked();
    std::vector<SegmentInfo> result;

    for (const auto& segment : segments)
        result.push_back (segment.info);

    return result;
}

std::vector<RegionSlice> CaptureManager::getRegionSlices (const std::string& regionId)
{
    const std::lock_guard<std::mutex> lock (mutex);

    for (const auto& region : regions)
        if (region->info.id == regionId)
            return region->slices;

    return {};
}

float CaptureManager::takeInputPeak (int channel)
{
    const std::lock_guard<std::mutex> lock (mutex);

    if (stream == nullptr || channel < 0 || channel >= static_cast<int> (stream->inputPeaks.size()))
        return 0.0f;

    return stream->inputPeaks[static_cast<std::size_t> (channel)].exchange (0.0f, std::memory_order_relaxed);
}

} // namespace cray
