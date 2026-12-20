#include "core/omni_runtime.h"
#include "core/runtime_helpers.h"
#include "omnibinder/log.h"

#include <thread>

#define LOG_TAG "OmniRuntimeConfig"

namespace omnibinder {

// ============================================================
// 配置 — 线程安全的设置/查询
// ============================================================

void OmniRuntime::Impl::setHeartbeatPolicy(uint32_t interval_ms, uint32_t timeout_ms) {
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    if (initialized_) {
        OMNI_LOG_WARN("OmniRuntimeConfig",
                      "setHeartbeatPolicy ignored after init()");
        return;
    }
    // 单次调用同时设置发送间隔与协商请求，避免调用方只配一半。
    // interval=0 使用默认 3000ms；timeout=0 表示由 SM 默认值裁定。
    heartbeat_interval_ms_ = clampHeartbeatInterval(interval_ms);
    control_requested_timeout_ms_ = timeout_ms;
}

void OmniRuntime::Impl::setRegisterHost(const std::string& host) {
    // register_host_ 统一由 api_mutex_ 保护：设置/读取/resolveRegisterHost 同一锁纪律。
    // 不再经 callSerialized（owner 线程执行时不持锁），避免与带锁读取并发产生数据竞争
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    register_host_ = host;
}

std::string OmniRuntime::Impl::getRegisterHost() const {
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    return register_host_;
}

void OmniRuntime::Impl::setRuntimeId(const std::string& runtime_id) {
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    if (initialized_) {
        return;
    }
    runtime_id_override_ = runtime_id;
}

std::string OmniRuntime::Impl::runtimeId() const {
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    return runtime_id_.empty() ? runtime_id_override_ : runtime_id_;
}

void OmniRuntime::Impl::setDefaultTimeout(uint32_t ms) {
    callSerialized([this, ms]() {
        rpc_runtime_.setDefaultTimeout(ms);
    });
}

void OmniRuntime::Impl::setReplySendTimeout(uint32_t ms) {
    callSerialized([this, ms]() {
        reply_send_timeout_ms_ = ms;
    });
}

void OmniRuntime::Impl::setWorkerThreads(uint32_t threads) {
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    if (started_) {
        OMNI_LOG_WARN("OmniRuntimeConfig", "setWorkerThreads ignored after start()");
        return;
    }
    worker_threads_ = threads;
}

void OmniRuntime::Impl::setWorkerQueueLimit(uint32_t waiting_limit) {
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    if (started_) {
        OMNI_LOG_WARN("OmniRuntimeConfig", "setWorkerQueueLimit ignored after start()");
        return;
    }
    worker_queue_limit_ = waiting_limit;
}

std::string OmniRuntime::Impl::hostId() const {
    // 直接加锁拷贝，避免返回内部引用导致跨线程数据竞争
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    return host_id_;
}

void OmniRuntime::Impl::setHostId(const std::string& host_id) {
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    if (initialized_) {
        return;
    }
    host_id_override_ = host_id;
}

// ============================================================
// 统计
// ============================================================

void OmniRuntime::Impl::updateConnectionStats(RuntimeStats& stats) const {
    if (!conn_mgr_) {
        stats.active_connections = 0;
        stats.tcp_connections = 0;
        stats.shm_connections = 0;
        return;
    }
    conn_mgr_->connectionCounts(stats.active_connections, stats.tcp_connections,
                                stats.shm_connections);
}

int OmniRuntime::Impl::getStats(RuntimeStats& stats) {
    return callSerialized([this, &stats]() -> int {
        return getStatsInternal(stats);
    });
}

int OmniRuntime::Impl::getStatsInternal(RuntimeStats& stats) {
    stats = diag_.stats;
    updateConnectionStats(stats);
    return 0;
}

int OmniRuntime::Impl::resetStats() {
    return callSerialized([this]() -> int {
        resetStatsInternal();
        return 0;
    });
}

int OmniRuntime::Impl::resetStatsInternal() {
    diag_.stats = RuntimeStats();
    return 0;
}

void OmniRuntime::Impl::clearServiceCache() {
    callSerialized([this]() {
        for (std::map<std::string, ServiceState>::iterator it = services_.begin();
             it != services_.end();) {
            it->second.info = ServiceInfo();
            it->second.has_info = false;
            if (!it->second.has_reconnect && !it->second.has_heartbeat) {
                it = services_.erase(it);
            } else {
                ++it;
            }
        }
    });
}

void OmniRuntime::Impl::closeAllConnections() {
    callSerialized([this]() {
        if (conn_mgr_) {
            conn_mgr_->closeAll();
        }
    });
}

} // namespace omnibinder
