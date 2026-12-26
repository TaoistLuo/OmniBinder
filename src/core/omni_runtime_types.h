/**************************************************************************************************
 * @file        omni_runtime_types.h
 * @brief       OmniRuntime::Impl 使用的纯数据类型定义
 * @details     从 omni_runtime.h 抽出的只承载数据的类型：本地服务上下文、每服务状态、
 *              重连/心跳配置、入站请求分派结果、诊断状态聚合等。
 *              本头文件仅包含自身所需的公共头，不反向包含 omni_runtime.h，避免循环依赖。
 *
 * @author      taoist.luo
 * @version     1.0.0
 * @date        2025-05-20
 *
 * Copyright (c) 2025 taoist.luo (https://github.com/TaoistLuo/OmniBinder)
 * MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *************************************************************************************************/
#ifndef OMNIBINDER_CORE_OMNI_RUNTIME_TYPES_H
#define OMNIBINDER_CORE_OMNI_RUNTIME_TYPES_H

#include "omnibinder/runtime.h"
#include "omnibinder/service.h"
#include "omnibinder/message.h"
#include "omnibinder/transport.h"

#include <cstdint>
#include <string>
#include <map>
#include <vector>
#include <set>
#include <memory>

namespace omnibinder {

enum class InvokeDispatchStatus {
    SUCCESS,
    DECODE_FAILED,
    INTERFACE_MISMATCH,
    IDL_MISMATCH,
    INVOKE_FAILED
};

struct InvokeDispatchResult {
    InvokeDispatchStatus status;
    int error_code;
    Buffer response;
};

/*
 * @brief  本地注册服务的上下文
 * @details endpoints 拥有各传输端点（TCP/SHM），clients 为端点接入的客户端
 *          非拥有视图（生命周期由 endpoint 管理）。
 */
enum class ClientSessionPhase {
    NEGOTIATING,
    ACTIVE
};

/*
 * @brief 服务端 per-client 数据面会话
 * @note  与 LocalServiceEntry::clients 一一对应；负责 Session Hello/心跳 deadline。
 *        连接断开/超时必须取消其定时器（约束 3）。
 */
struct ClientSessionState {
    std::string runtime_id;
    std::string host_id;
    std::string session_key;      // (host_id, runtime_id)
    uint32_t    incarnation_id;
    uint32_t    interval_ms;
    uint32_t    timeout_ms;
    int64_t     last_heartbeat_ms;
    uint32_t    deadline_timer_id;
    uint64_t    generation;
    ClientSessionPhase phase;

    ClientSessionState()
        : incarnation_id(0)
        , interval_ms(DEFAULT_HEARTBEAT_INTERVAL)
        , timeout_ms(DEFAULT_HEARTBEAT_TIMEOUT)
        , last_heartbeat_ms(0)
        , deadline_timer_id(0)
        , generation(0)
        , phase(ClientSessionPhase::NEGOTIATING) {}
};

struct LocalServiceEntry {
    Service*            service;
    uint16_t            port;

    std::vector<IServerEndpoint*>    endpoints;
    std::map<int, IMessageConnection*> clients;
    std::map<int, Buffer*>           client_recv_buffers;
    std::map<int, ClientSessionState> client_sessions;
    // (host_id, runtime_id) -> client_id，用于快速重启/重连顶替旧会话
    std::map<std::string, int>       runtime_sessions;
    // 已注册到 EventLoop 的端点级 fd（含 TCP 客户端 fd / SHM liveness fd）
    std::set<int>                    endpoint_fds;
    // worker 池中该服务的在途/排队回调数（owner 线程访问；>0 时拒绝注销防 UAF）
    uint32_t worker_callbacks;

    bool     diag_enabled;
    uint32_t diag_topic_id;

    LocalServiceEntry()
        : service(NULL), port(0)
        , worker_callbacks(0)
        , diag_enabled(false), diag_topic_id(0) {}

    ~LocalServiceEntry() {
        for (std::map<int, Buffer*>::iterator it = client_recv_buffers.begin();
             it != client_recv_buffers.end(); ++it) {
            delete it->second;
        }
        client_recv_buffers.clear();
        clients.clear();
        client_sessions.clear();
        runtime_sessions.clear();
        for (size_t i = 0; i < endpoints.size(); ++i) {
            endpoints[i]->close();
            delete endpoints[i];
        }
        endpoints.clear();
        endpoint_fds.clear();
    }

private:
    LocalServiceEntry(const LocalServiceEntry&);
    LocalServiceEntry& operator=(const LocalServiceEntry&);
};

/*
 * @brief  单次入站 RPC 的 worker 执行任务
 * @details 请求在 owner 侧完成协议/接口/IDL 校验后拷贝到本任务；
 *          worker 只调用 Service::onInvoke，完成后把结果交回 owner 发送响应。
 *          回调完全并发（同一服务/同一方法可同时执行）；实现者负责线程安全。
 */
struct WorkerInvokeJob {
    std::string service_name;
    Service* service;
    LocalServiceEntry* entry;
    uint32_t sequence;
    uint32_t method_id;
    int client_id;
    uint64_t client_generation;
    bool expect_reply;
    std::string transport_label;
    Buffer request;
    InvokeDispatchStatus status;
    int error_code;
    Buffer response;

    WorkerInvokeJob()
        : service(NULL), entry(NULL), sequence(0), method_id(0), client_id(-1),
          client_generation(0), expect_reply(false),
          status(InvokeDispatchStatus::INVOKE_FAILED), error_code(0) {}
};

/*
 * @brief  远端服务自动重连配置与恢复状态
 */
struct ReconnectConfig {
    bool     enabled;
    uint32_t interval_ms;
    uint32_t max_retries;
    uint32_t current_retry;
    uint32_t timer_id;
    // 是否由用户显式 connectService 建立：仅由话题订阅建立的条目在最后一个
    // 订阅移除后可整体回收，避免为无人使用的连接无限重试
    bool     explicit_connect;
    // 话题发布者直连恢复状态：SM 下发的最新端点 + 该连接已发送订阅的话题。
    // SM 重连会 closeAll 清空数据面连接，成功重连后按此重放
    // MSG_SUBSCRIBE_BROADCAST（约束 6：恢复必须覆盖数据面）
    bool       has_topic_endpoint;
    ServiceInfo topic_endpoint;
    std::vector<std::string> topic_subscriptions;
    // 显式逻辑实例绑定：连接键非服务名时登记 (service_name, instance_id)，
    // SM 重连恢复 / 断线重连时据此经 listServiceInstances 重新解析 endpoint。
    // bound_host_id 仅为兼容旧状态保留，逻辑重连不再使用。
    bool        has_instance;
    std::string bound_service;
    std::string bound_host_id;
    std::string bound_instance_id;

    ReconnectConfig() : enabled(true), interval_ms(1000),
                        max_retries(0), current_retry(0), timer_id(0),
                        explicit_connect(false), has_topic_endpoint(false),
                        has_instance(false) {}
};

struct HeartbeatState {
    uint32_t interval_ms;
    uint32_t timeout_ms;
    uint32_t timer_id;          // 周期发送定时器
    uint32_t deadline_timer_id; // 单次 ACK deadline
    int64_t  last_ack_time;
    bool     pending;
    HeartbeatState() : interval_ms(DEFAULT_HEARTBEAT_INTERVAL),
                       timeout_ms(DEFAULT_HEARTBEAT_TIMEOUT),
                       timer_id(0), deadline_timer_id(0),
                       last_ack_time(0), pending(false) {}
};

/*
 * @brief  本地发布 topic 的最新快照与周期发送状态
 * @note   仅 owner 线程访问；同一 topic 的所有 key 共用一套版本/帧序列与周期 timer。
 */
struct TopicKeyValue {
    Buffer      value;
    uint64_t    version;

    TopicKeyValue() : version(0) {}
};

struct TopicPublishState {
    std::string topic_name;
    std::string owner_service;
    uint32_t    topic_id;
    uint32_t    idl_hash;
    uint32_t    period_ms;
    uint64_t    epoch;          // 发布激活代际，重新激活/重启后变化
    uint64_t    seq;            // 帧序列号；每发送一帧递增
    uint64_t    version_seq;    // 全局单调版本计数器；每 key 的 version 取自此序列
    uint32_t    timer_id;       // 重复周期 timer id；0 表示未调度
    std::map<uint64_t, TopicKeyValue> values;

    TopicPublishState()
        : topic_id(0), idl_hash(0), period_ms(0), epoch(0), seq(0)
        , version_seq(0), timer_id(0) {}
};

/*
 * @brief  单个远端服务的全部本地状态，统一服务缓存/重连配置/心跳状态
 * @note   约束 6：新增每服务状态必须在此统一登记与清理
 */
struct ServiceState {
    ServiceInfo     info;
    bool            has_info;
    ReconnectConfig reconnect;
    bool            has_reconnect;
    HeartbeatState  heartbeat;
    bool            has_heartbeat;

    ServiceState()
        : has_info(false), has_reconnect(false), has_heartbeat(false) {}
};

/*
 * @brief  服务状态 watch 的本地登记
 * @note   约束 6：SM 重连后按此重放 watch 订阅
 */
struct ServiceWatchEvent {
    ServiceIdentity identity;
    bool online;

    ServiceWatchEvent() : online(false) {}
};

struct ServiceWatchSubscription {
    uint64_t watch_id;
    std::vector<ServiceWatchRequest> requests;
    ServiceWatchCallback callback;
    bool active;
    std::vector<ServiceWatchEvent> pending;

    ServiceWatchSubscription() : watch_id(0), active(false) {}
};


/*
 * @brief  本运行时作为 watcher 的本地登记项
 * @note   约束 6：SM 重连后按此重放（控制面状态恢复）
 */
struct DiagWatcherEntry {
    std::string       topic_name;   // 目标 diag 数据话题名
    bool              active;       // SM 侧关联是否已确认；SM 重连后置 false 待重放
    DiagWatcherEntry() : active(false) {}
};

/*
 * @brief  诊断与统计状态聚合
 * @details 将原散落在 Impl 的诊断成员（统计、进程标识、diag 数据服务/watch 状态、
 *          watcher 登记表）收敛为单一成员，减少 Impl 的成员数量。
 * @note    约束 6：watcher 表是控制面恢复状态，SM 重连后必须重放
 */
struct DiagState {
    RuntimeStats stats;
    int          active_count;     // 已启用诊断的服务数（>0 才触发 BROADCAST 钩子）
    uint32_t     pid;              // 本进程 pid
    std::string  process_name;     // 本进程名（缺失时回退 pid-N）
    bool         watch_active;     // 本运行时作为 watcher 的本地事件发射开关
    Service*     data_service;     // 诊断专用本地服务（可能为 NULL）
    uint32_t     watch_topic_id;   // 本进程 diag 数据话题 id；0 表示未发布
    // SM 重连后按此重放（约束 6 控制面状态恢复）
    std::map<uint32_t, DiagWatcherEntry> watchers;

    DiagState()
        : active_count(0), pid(0), watch_active(false),
          data_service(NULL), watch_topic_id(0) {}
};

} // namespace omnibinder

#endif
