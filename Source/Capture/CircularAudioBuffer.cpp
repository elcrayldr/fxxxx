#include "Capture/CircularAudioBuffer.h"

#include <algorithm>

namespace cray
{

CircularAudioBuffer::CircularAudioBuffer (int numChannels, std::int64_t capacityFrames)
    : channels (std::max (1, numChannels)),
      capacity (std::max<std::int64_t> (1, capacityFrames)),
      numPages ((capacity + framesPerPage - 1) / framesPerPage + 1)
{
    const auto totalSamples = static_cast<std::size_t> (channels)
                            * static_cast<std::size_t> (numPages)
                            * static_cast<std::size_t> (framesPerPage);

    samples = std::make_unique<std::atomic<float>[]> (totalSamples);
    tags    = std::make_unique<std::atomic<std::uint64_t>[]> (static_cast<std::size_t> (numPages));

    // Touching every sample here makes the OS commit the memory now instead of page-faulting later
    // inside the audio callback.
    for (std::size_t i = 0; i < totalSamples; ++i)
        samples[i].store (0.0f, std::memory_order_relaxed);

    for (std::size_t i = 0; i < static_cast<std::size_t> (numPages); ++i)
        tags[i].store (0, std::memory_order_relaxed);
}

void CircularAudioBuffer::write (const float* const* input, int numFrames) noexcept
{
    auto frame = writePosition;
    int done = 0;

    while (done < numFrames)
    {
        const auto page   = frame / framesPerPage;
        const auto offset = static_cast<int> (frame % framesPerPage);
        const auto slot   = page % numPages;
        const auto count  = std::min (framesPerPage - offset, numFrames - done);
        auto& tag = tags[static_cast<std::size_t> (slot)];

        if (offset == 0)
        {
            // Revoke the old page before touching any of its samples. The release fence pairs with the
            // acquire fence in read(): a reader that saw even one of the new samples is guaranteed to
            // see this tag too, and discards its copy.
            tag.store (makeTag (page, 0), std::memory_order_relaxed);
            std::atomic_thread_fence (std::memory_order_release);
        }

        for (int channel = 0; channel < channels; ++channel)
        {
            auto* const dest = pageData (channel, slot) + offset;
            const auto* const source = input[channel] + done;

            for (int i = 0; i < count; ++i)
                dest[i].store (source[i], std::memory_order_relaxed);
        }

        tag.store (makeTag (page, offset + count), std::memory_order_release);

        done  += count;
        frame += count;
    }

    writePosition = frame;
    publishedFrames.store (frame, std::memory_order_release);
}

CircularAudioBuffer::ReadStatus CircularAudioBuffer::read (std::int64_t startFrame,
                                                           int numFrames,
                                                           float* const* dest) const noexcept
{
    if (startFrame < 0 || numFrames <= 0 || dest == nullptr)
        return ReadStatus::invalidRequest;

    auto frame = startFrame;
    int done = 0;

    while (done < numFrames)
    {
        const auto page   = frame / framesPerPage;
        const auto offset = static_cast<int> (frame % framesPerPage);
        const auto slot   = page % numPages;
        const auto count  = std::min (framesPerPage - offset, numFrames - done);
        const auto& tag   = tags[static_cast<std::size_t> (slot)];

        const auto wantedIdentity = static_cast<std::uint64_t> (page + 1);
        const auto before = tag.load (std::memory_order_acquire);
        const auto identity = before >> committedBits;

        if (identity > wantedIdentity)
            return ReadStatus::overwritten;

        if (identity < wantedIdentity || static_cast<int> (before & committedMask) < offset + count)
            return ReadStatus::notYetWritten;

        for (int channel = 0; channel < channels; ++channel)
        {
            const auto* const source = pageData (channel, slot) + offset;
            auto* const target = dest[channel] + done;

            for (int i = 0; i < count; ++i)
                target[i] = source[i].load (std::memory_order_relaxed);
        }

        std::atomic_thread_fence (std::memory_order_acquire);

        if ((tag.load (std::memory_order_relaxed) >> committedBits) != wantedIdentity)
            return ReadStatus::overwritten;

        done  += count;
        frame += count;
    }

    return ReadStatus::ok;
}

std::int64_t CircularAudioBuffer::getOldestFrame() const noexcept
{
    return std::max<std::int64_t> (0, getWrittenFrames() - capacity);
}

std::size_t CircularAudioBuffer::getMemoryBytes() const noexcept
{
    return static_cast<std::size_t> (channels) * static_cast<std::size_t> (numPages)
         * static_cast<std::size_t> (framesPerPage) * sizeof (std::atomic<float>);
}

} // namespace cray
