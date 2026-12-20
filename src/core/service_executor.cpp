#include "core/service_executor.h"
#include "omnibinder/log.h"

#include <new>

#define LOG_TAG "ServiceExecutor"

namespace omnibinder {

static thread_local bool g_in_service_callback_thread = false;

bool isServiceCallbackThread() {
    return g_in_service_callback_thread;
}

ServiceExecutor::ServiceExecutor()
    : started_(false)
    , stopping_(false)
    , max_outstanding_(0)
    , outstanding_(0) {}

ServiceExecutor::~ServiceExecutor() {
    stop();
}

bool ServiceExecutor::start(uint32_t thread_count, uint32_t queue_limit) {
    if (thread_count == 0) return true;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (started_) return false;
        stopping_ = false;
        max_outstanding_ = static_cast<uint64_t>(thread_count)
                         + static_cast<uint64_t>(queue_limit);
        outstanding_ = 0;
        started_ = true;
    }

    try {
        workers_.reserve(thread_count);
        for (uint32_t i = 0; i < thread_count; ++i) {
            workers_.push_back(std::thread(&ServiceExecutor::workerLoop, this));
        }
    } catch (...) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            queue_.clear();
            started_ = false;
        }
        cv_.notify_all();
        for (size_t i = 0; i < workers_.size(); ++i) {
            if (workers_[i].joinable()) workers_[i].join();
        }
        workers_.clear();
        return false;
    }
    return true;
}

void ServiceExecutor::stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!started_ && workers_.empty()) {
            stopping_ = true;
            return;
        }
        stopping_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    for (size_t i = 0; i < workers_.size(); ++i) {
        if (workers_[i].joinable()) workers_[i].join();
    }
    workers_.clear();
    std::lock_guard<std::mutex> lock(mutex_);
    started_ = false;
    outstanding_ = 0;
    queue_.clear();
}

bool ServiceExecutor::submit(const std::function<void()>& job) {
    if (!job) return false;
    try {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!started_ || stopping_) return false;
        if (outstanding_ >= max_outstanding_) return false;
        ++outstanding_;
        queue_.push_back(job);
    } catch (const std::bad_alloc&) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (outstanding_ > 0) --outstanding_;
        return false;
    } catch (...) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (outstanding_ > 0) --outstanding_;
        return false;
    }
    cv_.notify_one();
    return true;
}

bool ServiceExecutor::isRunning() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return started_ && !stopping_;
}

void ServiceExecutor::workerLoop() {
    for (;;) {
        std::function<void()> job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
            if (stopping_) {
                if (queue_.empty()) return;
                // stop 已丢弃等待任务；仅在 stop 前已被读取的任务会执行
                job.swap(queue_.front());
                queue_.pop_front();
            } else {
                job.swap(queue_.front());
                queue_.pop_front();
            }
        }
        if (job) {
            g_in_service_callback_thread = true;
            try {
                job();
            } catch (...) {
                OMNI_LOG_ERROR(LOG_TAG, "worker task threw an exception; ignored");
            }
            g_in_service_callback_thread = false;
            std::lock_guard<std::mutex> lock(mutex_);
            if (outstanding_ > 0) --outstanding_;
        }
    }
}

} // namespace omnibinder
