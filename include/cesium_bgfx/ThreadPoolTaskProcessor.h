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

private:
    void workerLoop();

    std::vector<std::thread> _workers;
    std::queue<std::function<void()>> _tasks;
    std::mutex _mutex;
    std::condition_variable _cv;
    bool _stop = false;
};

} // namespace cesium_bgfx
