#include <cesium_bgfx/ThreadPoolTaskProcessor.h>

#include <algorithm>

namespace cesium_bgfx {

uint32_t ThreadPoolTaskProcessor::resolveCount(uint32_t requested) {
    if (requested != 0) {
        return requested;
    }
    const uint32_t hw = std::thread::hardware_concurrency();
    return std::max(2u, hw > 1 ? hw - 1 : 2u);
}

ThreadPoolTaskProcessor::ThreadPoolTaskProcessor(uint32_t numThreads) {
    numThreads = resolveCount(numThreads);
    _target = numThreads;
    _live = numThreads;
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

void ThreadPoolTaskProcessor::setThreadCount(uint32_t numThreads) {
    numThreads = resolveCount(numThreads);
    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (_stop) {
            return;
        }
        _target = numThreads;
        // Grow now; shrinking happens as idle workers notice _live > _target.
        while (_live < _target) {
            _workers.emplace_back([this]() { workerLoop(); });
            ++_live;
        }
    }
    _cv.notify_all();
}

uint32_t ThreadPoolTaskProcessor::getThreadCount() const {
    std::lock_guard<std::mutex> lock(_mutex);
    return _target;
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
            _cv.wait(lock, [this]() { return _stop || !_tasks.empty() || _live > _target; });
            if (_stop && _tasks.empty()) {
                return;
            }
            if (_live > _target) {
                // Retire this worker. Its std::thread object stays in _workers
                // until the destructor joins it; the thread itself ends here.
                --_live;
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
