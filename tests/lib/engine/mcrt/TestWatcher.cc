// Copyright 2023-2025 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

#include "TestWatcher.h"

#include <mcrt_computation/engine/mcrt/Watcher.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

namespace mcrt_computation {
namespace unittest {

namespace {

// A lost wakeup between a state change and its notify leaves boot(), resume() or shutDown() waiting
// for good, and the next ones rarely lose it: a run of boots in a row makes one likely, where the
// fixed Watcher never hangs. A hung call cannot be returned from, so the process exits saying where.
constexpr int kBoots = 20000;
constexpr std::chrono::seconds kStuck(10);

enum class Stage : int { BOOT, RESUME, SHUTDOWN };

const char*
stageName(Stage stage)
{
    switch (stage) {
    case Stage::BOOT: return "boot";
    case Stage::RESUME: return "resume";
    default: return "shutDown";
    }
}

} // namespace

void
TestWatcher::bootLoop(bool resume) const
{
    std::atomic<int> done {0};
    std::atomic<Stage> stage {Stage::BOOT};
    std::mutex mutex;
    std::condition_variable finished;
    bool over = false;

    std::thread guard([&]() {
        std::unique_lock<std::mutex> lock(mutex);
        int last = -1;
        while (!finished.wait_for(lock, kStuck, [&]() { return over; })) {
            const int now = done.load();
            if (now == last) {
                std::fprintf(stderr, "Watcher hung in %s after %d of %d boots\n",
                             stageName(stage.load()), now, kBoots);
                std::fflush(stderr);
                std::_Exit(1);
            }
            last = now;
        }
    });

    std::atomic<int> runs {0};
    for (int i = 0; i < kBoots; ++i) {
        Watcher watcher;
        stage = Stage::BOOT;
        watcher.boot(Watcher::RunMode::STOP_AND_GO, &watcher, [&]() { ++runs; });
        if (resume) {
            stage = Stage::RESUME;
            watcher.resume();
        }
        stage = Stage::SHUTDOWN;
        watcher.shutDown();
        done = i + 1;
    }

    {
        std::lock_guard<std::mutex> lock(mutex);
        over = true;
    }
    finished.notify_one();
    guard.join();

    CPPUNIT_ASSERT_EQUAL(kBoots, done.load());
    if (!resume) {
        CPPUNIT_ASSERT_EQUAL(0, runs.load());
    }
}

void
TestWatcher::testBootShutDown()
{
    bootLoop(false);
}

void
TestWatcher::testBootResumeShutDown()
{
    bootLoop(true);
}

} // namespace unittest
} // namespace mcrt_computation
