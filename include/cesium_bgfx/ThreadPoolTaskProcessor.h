#pragma once

#include <cesium_bgfx/Export.h>
#include <CesiumAsync/ITaskProcessor.h>

#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace cesium_bgfx {

class CESIUM_BGFX_API ThreadPoolTaskProcessor final : public CesiumAsync::ITaskProcessor {
public:
    explicit ThreadPoolTaskProcessor(uint32_t numThreads = 0);
    ~ThreadPoolTaskProcessor() override;

    ThreadPoolTaskProcessor(const ThreadPoolTaskProcessor&) = delete;
    ThreadPoolTaskProcessor& operator=(const ThreadPoolTaskProcessor&) = delete;

    void startTask(std::function<void()> f) override;

    // Grows or shrinks the pool while it runs. Shrinking lets running tasks
    // finish; the surplus workers exit when they next become idle.
    // 0 = automatic (cores - 1, at least 2). Call from one thread at a time.
    void setThreadCount(uint32_t numThreads);
    uint32_t getThreadCount() const;

private:
    void workerLoop();

    std::vector<std::thread> _workers;
    static uint32_t resolveCount(uint32_t requested);
    std::queue<std::function<void()>> _tasks;
    mutable std::mutex _mutex;
    std::condition_variable _cv;
    bool _stop = false;
    uint32_t _target = 0;  // desired number of live workers
    uint32_t _live = 0;    // workers that have not been told to exit
};

} // namespace cesium_bgfx
