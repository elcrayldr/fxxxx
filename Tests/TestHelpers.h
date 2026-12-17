#pragma once

#include "Capture/CaptureEngine.h"
#include "Capture/CaptureManager.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <new>
#include <thread>

namespace test
{

constexpr double sampleRate = 48000.0;

/** Test signal: the value identifies the frame, and the second channel is its negative.
    24-bit integers are exact in a float, so a single wrong sample is detected. */
inline float signalAt (std::int64_t frame, int channel)
{
    const auto value = static_cast<float> (frame % 8388607 + 1);
    return channel == 0 ? value : -value;
}

/** Simulated DAW. It behaves like JUCE's VST3 wrapper, including its clamping of negative positions. */
struct FakeHost
{
    bool available = true;
    bool playing = false;
    bool providesPosition = true;
    bool looping = false;
    double bpm = 120.0;                  // 24000 frames per quarter note at 48 kHz.
    std::int64_t position = 0;
    std::int64_t loopStart = 0, loopEnd = 0;

    double toPpq (std::int64_t frame) const
    {
        return static_cast<double> (frame) / sampleRate * bpm / 60.0;
    }

    cray::TransportInfo info() const
    {
        cray::TransportInfo result;

        if (! available)
            return result;

        result.available = true;
        result.isPlaying = playing;
        result.isLooping = looping;
        result.timeSigNumerator = 4;
        result.timeSigDenominator = 4;

        if (bpm > 0.0)
            result.bpm = bpm;

        if (providesPosition)
        {
            result.projectFrame = position > 0 ? position : 0;
            result.projectSeconds = static_cast<double> (*result.projectFrame) / sampleRate;

            if (bpm > 0.0)
                result.ppqPosition = toPpq (position);
        }

        if (looping)
        {
            result.loopStartPpq = toPpq (loopStart);
            result.loopEndPpq = toPpq (loopEnd);
        }

        return result;
    }

    /** Moves on after a block. The loop may wrap in the middle of it, as real hosts do. */
    void advance (int numFrames)
    {
        if (! playing)
            return;

        position += numFrames;

        if (looping && position >= loopEnd)
            position -= loopEnd - loopStart;
    }
};

/** In-memory storage with failures that can be provoked. */
struct MemoryStorage : public cray::RegionStorage
{
    struct Saved
    {
        cray::RegionDescription description;
        std::vector<std::vector<float>> audio;
    };

    struct Shared
    {
        std::mutex mutex;
        std::map<std::string, Saved> saved;
        std::atomic<bool> failOnOpen { false };
        std::atomic<bool> failOnAppend { false };
        std::atomic<std::int64_t> diskFrames { -1 };      // Space left per region, or -1 for no limit.
        std::atomic<bool> throwOnAppend { false };
        std::atomic<bool> failOnFinalise { false };
        std::atomic<bool> slowFinalise { false };         // finalise() never ends while this is set.
        std::atomic<bool> blocked { false };     // Keeps the worker waiting in open().
        std::atomic<int> discarded { 0 };
    };

    explicit MemoryStorage (std::shared_ptr<Shared> sharedToUse) : shared (std::move (sharedToUse)) {}

    struct Sink : public cray::RegionSink
    {
        Sink (std::shared_ptr<Shared> s, int channels)
            : shared (std::move (s)), audio (static_cast<std::size_t> (channels)) {}

        ~Sink() override
        {
            if (! finished)
                ++shared->discarded;
        }

        bool append (const float* const* input, int numFrames, std::string& error) override
        {
            if (shared->throwOnAppend && ! audio[0].empty())
                throw std::bad_alloc();

            const auto space = shared->diskFrames.load();
            const auto isFull = space >= 0 && static_cast<std::int64_t> (audio[0].size()) + numFrames > space;

            if (shared->failOnAppend || isFull)
            {
                error = "disk full";
                return false;
            }

            for (std::size_t channel = 0; channel < audio.size(); ++channel)
                audio[channel].insert (audio[channel].end(), input[channel], input[channel] + numFrames);

            return true;
        }

        cray::FinaliseStatus finalise (const cray::RegionDescription& region, std::string& location,
                                       std::string& error) override
        {
            // Always at least two calls, like the real storage.
            if (! calledBefore || shared->slowFinalise)
            {
                calledBefore = true;
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
                return cray::FinaliseStatus::inProgress;
            }

            if (shared->failOnFinalise)
            {
                error = "cannot finalise";
                location = "memory:unverified";
                return cray::FinaliseStatus::failed;
            }

            const std::lock_guard<std::mutex> lock (shared->mutex);
            shared->saved[region.id] = { region, audio };
            location = "memory:" + region.id;
            finished = true;
            return cray::FinaliseStatus::succeeded;
        }

        std::shared_ptr<Shared> shared;
        std::vector<std::vector<float>> audio;
        bool calledBefore = false;
        bool finished = false;
    };

    std::unique_ptr<cray::RegionSink> open (const cray::RegionDescription& region, std::string& error) override
    {
        while (shared->blocked)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));

        if (shared->failOnOpen)
        {
            error = "cannot open";
            return nullptr;
        }

        return std::make_unique<Sink> (shared, region.numChannels);
    }

    std::shared_ptr<Shared> shared;
};

inline bool waitUntil (const std::function<bool()>& condition, int timeoutMs = 20000)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds (timeoutMs);

    while (! condition())
    {
        if (std::chrono::steady_clock::now() > deadline)
            return false;

        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }

    return true;
}

/** The complete capture system connected to the simulated DAW. */
struct Rig
{
    explicit Rig (double capacitySeconds = 10.0, int numChannels = 2)
        : storage (std::make_shared<MemoryStorage::Shared>()),
          manager (std::make_unique<cray::CaptureManager> (std::make_unique<MemoryStorage> (storage)))
    {
        setStream (capacitySeconds, numChannels);
    }

    void setStream (double capacitySeconds, int numChannels)
    {
        engine.finishStream();
        engine.setStream (nullptr);
        manager->setStream (nullptr);

        channels = numChannels;
        stream = std::make_shared<cray::CaptureStream> (sampleRate, numChannels,
                                                        static_cast<std::int64_t> (capacitySeconds * sampleRate));
        engine.setStream (stream.get());
        manager->setStream (stream);
    }

    /** One block from the DAW. `received` counts every frame, captured or not. */
    void block (int numFrames = 512, bool captureAllowed = true)
    {
        std::vector<std::vector<float>> audio (static_cast<std::size_t> (channels));
        std::vector<const float*> pointers;

        for (int channel = 0; channel < channels; ++channel)
        {
            auto& samples = audio[static_cast<std::size_t> (channel)];

            for (int i = 0; i < numFrames; ++i)
                samples.push_back (signalAt (received + i, channel));

            pointers.push_back (samples.data());
        }

        engine.process (pointers.data(), channels, numFrames, host.info(), captureAllowed);
        received += numFrames;
        host.advance (numFrames);
    }

    void blocks (int count, int numFrames = 512)
    {
        for (int i = 0; i < count; ++i)
            block (numFrames);
    }

    std::optional<cray::RegionInfo> region (const std::string& id)
    {
        for (const auto& candidate : manager->getView().regions)
            if (candidate.id == id)
                return candidate;

        return std::nullopt;
    }

    bool waitForState (const std::string& id, cray::RegionState state)
    {
        return waitUntil ([&]
        {
            const auto info = region (id);
            return info && info->state == state;
        });
    }

    MemoryStorage::Saved saved (const std::string& id)
    {
        const std::lock_guard<std::mutex> lock (storage->mutex);
        return storage->saved[id];
    }

    /** True if the audio saved from `offset` is exactly the signal received from `receivedStart`. */
    static bool matches (const MemoryStorage::Saved& saved, std::int64_t offset,
                         std::int64_t receivedStart, std::int64_t numFrames)
    {
        if (saved.audio.empty())
            return false;

        for (std::size_t channel = 0; channel < saved.audio.size(); ++channel)
        {
            const auto& samples = saved.audio[channel];

            if (static_cast<std::int64_t> (samples.size()) < offset + numFrames)
                return false;

            for (std::int64_t i = 0; i < numFrames; ++i)
                if (samples[static_cast<std::size_t> (offset + i)] != signalAt (receivedStart + i, static_cast<int> (channel)))
                    return false;
        }

        return true;
    }

    FakeHost host;
    std::int64_t received = 0;
    int channels = 2;
    std::shared_ptr<MemoryStorage::Shared> storage;
    std::shared_ptr<cray::CaptureStream> stream;
    cray::CaptureEngine engine;
    std::unique_ptr<cray::CaptureManager> manager;
};

} // namespace test
