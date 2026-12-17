#include "TestFramework.h"
#include "TestHelpers.h"

#include <cstdlib>
#include <iostream>
#include <new>

// Replaces the global allocator of the test program to prove that the audio thread does not use it.
namespace
{
    thread_local bool isAudioThread = false;
    thread_local int memoryOperations = 0;

    void noteMemoryOperation() noexcept
    {
        if (isAudioThread)
            ++memoryOperations;
    }
}

void* operator new (std::size_t size)
{
    noteMemoryOperation();

    if (auto* const memory = std::malloc (size > 0 ? size : 1))
        return memory;

    throw std::bad_alloc();
}

void operator delete (void* memory) noexcept
{
    noteMemoryOperation();
    std::free (memory);
}

void operator delete (void* memory, std::size_t) noexcept
{
    noteMemoryOperation();
    std::free (memory);
}

TEST_CASE ("realtime", "the detector works")
{
    isAudioThread = true;
    memoryOperations = 0;
    ::operator delete (::operator new (16));      // Direct calls, which the compiler may not remove.
    const auto detected = memoryOperations;
    isAudioThread = false;
    CHECK_EQ (detected, 2);
}

TEST_CASE ("realtime", "process() never allocates or frees memory")
{
    test::Rig rig (2.0);
    constexpr int blockSize = 256;
    std::vector<float> samples (blockSize, 0.25f);
    const float* pointers[] { samples.data(), samples.data() };
    int operations = 0;

    for (int i = 0; i < 6000; ++i)
    {
        // Everything that can happen: start, stop, loop, jumps, tempo, commands and bypass.
        if (i % 500 == 0)    rig.host.playing = ! rig.host.playing;
        if (i % 700 == 0)    rig.host.position += 12345;
        if (i % 90 == 0)     rig.host.bpm = 80.0 + i % 70;
        if (i % 1100 == 0)   rig.engine.pushCommand (cray::ManualCommand::record);
        if (i % 1100 == 300) rig.engine.pushCommand (cray::ManualCommand::pause);
        if (i % 1100 == 400) rig.engine.pushCommand (cray::ManualCommand::record);
        if (i % 1100 == 900) rig.engine.pushCommand (cray::ManualCommand::stop);

        rig.host.looping = (i / 1000) % 2 == 1;
        rig.host.loopEnd = rig.host.loopStart + 48000;

        const auto info = rig.host.info();

        isAudioThread = true;
        memoryOperations = 0;
        rig.engine.process (pointers, 2, blockSize, info, i % 400 > 10);
        operations += memoryOperations;
        isAudioThread = false;

        rig.host.advance (blockSize);
    }

    CHECK_EQ (operations, 0);
    CHECK (rig.manager->getView().regions.size() >= 5);
}

TEST_CASE ("realtime", "processing cost")
{
    test::Rig rig (10.0);
    rig.host.playing = true;
    constexpr int blockSize = 64, count = 50000;
    std::vector<float> samples (blockSize, 0.25f);
    const float* pointers[] { samples.data(), samples.data() };
    std::chrono::nanoseconds worst {}, total {};

    for (int i = 0; i < count; ++i)
    {
        const auto info = rig.host.info();
        const auto start = std::chrono::steady_clock::now();
        rig.engine.process (pointers, 2, blockSize, info, true);
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds> (std::chrono::steady_clock::now() - start);
        worst = std::max (worst, elapsed);
        total += elapsed;
        rig.host.advance (blockSize);
    }

    const auto average = static_cast<double> (total.count()) / count;
    const auto available = blockSize / test::sampleRate * 1.0e9;
    std::cout << "    average " << average << " ns, worst " << worst.count() << " ns, of "
              << available << " ns available per block" << std::endl;

    // The worst case depends on the operating system of the machine, so only the average is checked.
    CHECK (average < available * 0.05);
}

TEST_CASE ("realtime", "a full event queue does not allocate either")
{
    test::Rig rig (20.0);
    rig.host.playing = true;
    rig.manager->setStream (nullptr);      // Nobody empties the queue.
    constexpr int blockSize = 64;
    std::vector<float> samples (blockSize, 0.25f);
    const float* pointers[] { samples.data(), samples.data() };
    int operations = 0;

    const auto processBlocks = [&] (int count)
    {
        for (int i = 0; i < count; ++i)
        {
            rig.host.bpm = 100.0 + i % 50;
            const auto info = rig.host.info();

            isAudioThread = true;
            memoryOperations = 0;
            rig.engine.process (pointers, 2, blockSize, info, true);
            operations += memoryOperations;
            isAudioThread = false;

            rig.host.advance (blockSize);
        }
    };

    processBlocks (5000);
    rig.manager->setStream (rig.stream);
    CHECK (rig.manager->getView().engine.droppedEvents > 0);
    processBlocks (100);                   // The metadata recovers.
    CHECK_EQ (operations, 0);
    CHECK (rig.manager->getSegments().back().transport.bpm.has_value());
}
