#include <cesium_bgfx/ThreadPoolTaskProcessor.h>

#include <algorithm>

namespace cesium_bgfx {

ThreadPoolTaskProcessor::ThreadPoolTaskProcessor(uint32_t numThreads) {
    if (numThreads == 0) {
        const uint32_t hw = std::thread::hardware_concurrency();
        numThreads = std::max(2u, hw > 1 ? hw - 1 : 2u);
    }

    _workers.reserve(numThreads);
    for (uint32_t i = 0; i < numThreads; ++i) {
        _workers.emplace_back([this]() { workerLoop(); });
    }
}

ThreadPoolTaskProcessor::~ThreadPoolTaskProcessor() {
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _stop = true;
    }
    _cv.notify_all();

    for (auto& worker : _workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

void ThreadPoolTaskProcessor::startTask(std::function<void()> f) {
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (_stop) {
            return;
        }
        _tasks.push(std::move(f));
    }
    _cv.notify_one();
}

void ThreadPoolTaskProcessor::workerLoop() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock<std::mutex> lock(_mutex);
            _cv.wait(lock, [this]() { return _stop || !_tasks.empty(); });
            if (_stop && _tasks.empty()) {
                return;
            }
            task = std::move(_tasks.front());
            _tasks.pop();
        }

        if (task) {
            task();
        }
    }
}

} // namespace cesium_bgfx
