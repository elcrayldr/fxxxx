#include "TestFramework.h"
#include "TestHelpers.h"

#include <iostream>

using cray::CircularAudioBuffer;
using Status = CircularAudioBuffer::ReadStatus;

namespace
{
    constexpr int page = CircularAudioBuffer::framesPerPage;

    /** Writes numFrames of the test signal, continuing from what is already in the buffer. */
    void writeSignal (CircularAudioBuffer& buffer, std::int64_t numFrames, int blockSize)
    {
        std::vector<float> left (static_cast<std::size_t> (blockSize)), right (left.size());
        const float* pointers[] { left.data(), right.data() };
        auto frame = buffer.getWrittenFrames();

        while (numFrames > 0)
        {
            const auto count = static_cast<int> (std::min<std::int64_t> (blockSize, numFrames));

            for (int i = 0; i < count; ++i)
            {
                left[static_cast<std::size_t> (i)]  = test::signalAt (frame + i, 0);
                right[static_cast<std::size_t> (i)] = test::signalAt (frame + i, 1);
            }

            buffer.write (pointers, count);
            frame += count;
            numFrames -= count;
        }
    }

    Status readAndCheck (const CircularAudioBuffer& buffer, std::int64_t start, int numFrames, bool& correct)
    {
        std::vector<float> left (static_cast<std::size_t> (numFrames)), right (left.size());
        float* pointers[] { left.data(), right.data() };
        const auto status = buffer.read (start, numFrames, pointers);
        correct = status == Status::ok;

        for (int i = 0; correct && i < numFrames; ++i)
            correct = left[static_cast<std::size_t> (i)] == test::signalAt (start + i, 0)
                   && (buffer.getNumChannels() == 1 || right[static_cast<std::size_t> (i)] == test::signalAt (start + i, 1));

        return status;
    }
}

TEST_CASE ("buffer", "what is written can be read back")
{
    CircularAudioBuffer buffer (2, 48000);
    writeSignal (buffer, 10000, 512);

    bool correct = false;
    CHECK (readAndCheck (buffer, 0, 10000, correct) == Status::ok);
    CHECK (correct);
    CHECK (readAndCheck (buffer, 4095, 2, correct) == Status::ok);   // Across a page edge.
    CHECK (correct);
}

TEST_CASE ("buffer", "mono")
{
    CircularAudioBuffer buffer (1, 48000);
    writeSignal (buffer, 60000, 480);

    bool correct = false;
    CHECK (readAndCheck (buffer, 20000, 40000, correct) == Status::ok);
    CHECK (correct);
}

TEST_CASE ("buffer", "audio that does not exist yet is reported, never returned as silence")
{
    CircularAudioBuffer buffer (2, 48000);
    bool correct = false;

    CHECK (readAndCheck (buffer, 0, 1, correct) == Status::notYetWritten);
    writeSignal (buffer, 1000, 100);
    CHECK (readAndCheck (buffer, 999, 1, correct) == Status::ok);
    CHECK (readAndCheck (buffer, 999, 2, correct) == Status::notYetWritten);
    CHECK (readAndCheck (buffer, 1000000, 1, correct) == Status::notYetWritten);
}

TEST_CASE ("buffer", "invalid requests are rejected")
{
    CircularAudioBuffer buffer (2, 48000);
    writeSignal (buffer, 1000, 100);

    float sample = 0.0f;
    float* pointers[] { &sample, &sample };
    CHECK (buffer.read (-1, 1, pointers) == Status::invalidRequest);
    CHECK (buffer.read (0, 0, pointers) == Status::invalidRequest);
    CHECK (buffer.read (0, 1, nullptr) == Status::invalidRequest);
}

TEST_CASE ("buffer", "the whole capacity is available at any moment after wrapping")
{
    // Not a multiple of the page size on purpose.
    constexpr int capacity = 3 * page + 123;
    CircularAudioBuffer buffer (2, capacity);
    CHECK_EQ (buffer.getCapacityFrames(), capacity);

    writeSignal (buffer, capacity, 777);
    CHECK_EQ (buffer.getOldestFrame(), 0);

    for (int i = 0; i < 400; ++i)
    {
        writeSignal (buffer, 61, 61);
        const auto oldest = buffer.getOldestFrame();
        CHECK_EQ (oldest, buffer.getWrittenFrames() - capacity);

        bool correct = false;
        REQUIRE (readAndCheck (buffer, oldest, capacity, correct) == Status::ok);
        REQUIRE (correct);
    }
}

TEST_CASE ("buffer", "overwritten audio is reported as overwritten")
{
    CircularAudioBuffer buffer (2, 2 * page);
    writeSignal (buffer, 20 * page, 512);

    bool correct = false;
    CHECK (readAndCheck (buffer, 0, 100, correct) == Status::overwritten);
    CHECK (readAndCheck (buffer, 10 * page, 100, correct) == Status::overwritten);

    // It starts in lost audio and ends in available audio: the whole request fails.
    CHECK (readAndCheck (buffer, 16 * page, 4 * page, correct) == Status::overwritten);
}

TEST_CASE ("buffer", "a block larger than the whole memory keeps the newest audio")
{
    CircularAudioBuffer buffer (2, page);
    writeSignal (buffer, 10 * page + 5, 10 * page + 5);

    bool correct = false;
    CHECK (readAndCheck (buffer, buffer.getOldestFrame(), page, correct) == Status::ok);
    CHECK (correct);
}

TEST_CASE ("buffer", "concurrent readers never receive wrong audio")
{
    // A tiny memory and a writer at full speed: readers are overtaken constantly.
    CircularAudioBuffer buffer (2, 4 * page);
    std::atomic<bool> running { true };
    std::atomic<int> wrong { 0 }, good { 0 }, overtaken { 0 };

    const auto readContinuously = [&] (int numFrames, std::int64_t distanceFromOldest)
    {
        while (running)
        {
            const auto start = buffer.getOldestFrame() + distanceFromOldest;
            bool correct = false;
            const auto status = readAndCheck (buffer, start, numFrames, correct);

            if (status == Status::ok)
                ++(correct ? good : wrong);
            else if (status == Status::overwritten)
                ++overtaken;
        }
    };

    std::thread first (readContinuously, 3 * page, 0);
    std::thread second (readContinuously, 700, 10);
    std::thread third (readContinuously, page, 2 * page);

    // Keep going until the readers have had a real chance to run, also on a busy machine.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds (60);

    for (int round = 0; (round < 300 || good < 200) && std::chrono::steady_clock::now() < deadline; ++round)
    {
        writeSignal (buffer, 8 * page, 1 + round % 1500);

        if (round % 3 == 0)
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
    }

    running = false;
    first.join();
    second.join();
    third.join();

    std::cout << "    good reads: " << good << ", overtaken: " << overtaken << std::endl;
    CHECK_EQ (wrong.load(), 0);
    CHECK (good > 0);
}

TEST_CASE ("buffer_full_size", "ten minutes of stereo audio at 48 kHz")
{
    constexpr std::int64_t tenMinutes = 48000 * 600;
    CircularAudioBuffer buffer (2, tenMinutes);

    const auto megabytes = static_cast<double> (buffer.getMemoryBytes()) / (1024.0 * 1024.0);
    std::cout << "    memory: " << megabytes << " MiB" << std::endl;
    CHECK (megabytes > 219.0 && megabytes < 221.0);

    writeSignal (buffer, tenMinutes + 48000 * 75, 512);   // 11 minutes and 15 seconds.

    constexpr int chunk = 48000;
    const auto oldest = buffer.getOldestFrame();
    CHECK_EQ (oldest, static_cast<std::int64_t> (48000 * 75));

    for (std::int64_t offset = 0; offset < tenMinutes; offset += chunk)
    {
        bool correct = false;
        REQUIRE (readAndCheck (buffer, oldest + offset, chunk, correct) == Status::ok);
        REQUIRE (correct);
    }
}
