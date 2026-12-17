#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>

namespace cray
{

/** Preallocated circular memory for the last N frames of audio.

    One writer (the audio thread), any number of readers (worker threads).

    The memory is split into fixed pages. Each page has ONE 64-bit atomic tag that packs both the
    identity of the page it currently holds and how many frames of it are ready:

        tag = (logicalPage + 1) << 16 | committedFrames

    Because identity and fill level travel in the same atomic, a reader can never pair the identity
    of one page with the fill level of another. The samples themselves are relaxed atomics, so an
    overlapping read is well defined C++ and is then rejected by the tag check, never returned.

    See docs/CAPTURE_ENGINE.md for the full protocol and its proof sketch.
*/
class CircularAudioBuffer
{
public:
    static constexpr int framesPerPage = 4096;

    enum class ReadStatus
    {
        ok,
        overwritten,     ///< Some requested frame has already been replaced by newer audio.
        notYetWritten,   ///< Some requested frame has not been captured yet.
        invalidRequest
    };

    /** Allocates and touches all the memory. Never call this from the audio thread.
        Throws std::bad_alloc if the memory is not available. */
    CircularAudioBuffer (int numChannels, std::int64_t capacityFrames);

    CircularAudioBuffer (const CircularAudioBuffer&) = delete;
    CircularAudioBuffer& operator= (const CircularAudioBuffer&) = delete;

    /** Writer thread only. Wait-free: no allocation, no locks, no system calls. */
    void write (const float* const* input, int numFrames) noexcept;

    /** Any thread. Copies frames or reports why it could not.
        If the result is not `ok`, the contents of dest are meaningless and must be discarded. */
    ReadStatus read (std::int64_t startFrame, int numFrames, float* const* dest) const noexcept;

    /** Total frames ever written. Everything below this value has been published. */
    std::int64_t getWrittenFrames() const noexcept    { return publishedFrames.load (std::memory_order_acquire); }

    /** Oldest frame that is guaranteed to be readable right now. */
    std::int64_t getOldestFrame() const noexcept;

    std::int64_t getCapacityFrames() const noexcept   { return capacity; }
    int getNumChannels() const noexcept               { return channels; }
    std::size_t getMemoryBytes() const noexcept;

private:
    static constexpr int committedBits = 16;
    static constexpr std::uint64_t committedMask = (std::uint64_t { 1 } << committedBits) - 1;

    static_assert (framesPerPage <= static_cast<int> (committedMask), "The fill level must fit in the tag");
    static_assert (std::atomic<float>::is_always_lock_free, "The audio thread requires lock-free samples");
    static_assert (std::atomic<std::uint64_t>::is_always_lock_free, "The audio thread requires lock-free tags");

    static std::uint64_t makeTag (std::int64_t page, int committed) noexcept
    {
        return (static_cast<std::uint64_t> (page + 1) << committedBits) | static_cast<std::uint64_t> (committed);
    }

    std::atomic<float>* pageData (int channel, std::int64_t slot) const noexcept
    {
        return samples.get() + (static_cast<std::int64_t> (channel) * numPages + slot) * framesPerPage;
    }

    const int channels;
    const std::int64_t capacity;
    const std::int64_t numPages;   // One more than needed, so the page being rewritten never eats into capacity.

    std::unique_ptr<std::atomic<float>[]> samples;
    std::unique_ptr<std::atomic<std::uint64_t>[]> tags;

    std::int64_t writePosition = 0;                  // Writer thread only.
    std::atomic<std::int64_t> publishedFrames { 0 };
};

} // namespace cray
