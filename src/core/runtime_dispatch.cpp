#include "core/omni_runtime.h"
#include "core/message_reader.h"
#include "core/runtime_helpers.h"
#include "omnibinder/log.h"

#define LOG_TAG "OmniRuntimeDispatch"

namespace omnibinder {

namespace {

std::string serviceClientLabel(IMessageConnection* client, int client_id) {
    const char* prefix = (client && client->isFramed()) ? "shm=" : "fd=";
    return std::string(prefix) + std::to_string(client_id);
}

} // namespace

// ============================================================
// 端点事件与入站请求分派
// ============================================================

bool OmniRuntime::Impl::isEntryAlive(const std::string& service_name,
                                     LocalServiceEntry* entry) const {
    std::map<std::string, LocalServiceEntry*>::const_iterator it =
        local_services_.find(service_name);
    // 对比指针地址即可，不解引用悬垂值
    return it != local_services_.end() && it->second == entry;
}

void OmniRuntime::Impl::emitDiagHook(LocalServiceEntry* entry, uint8_t direction,
                                     const Message& msg) {
    if (entry && entry->diag_enabled && entry->diag_topic_id != 0) {
        Buffer diag_buf;
        if (!diag_serialize_event(diag_buf, direction, msg)) {
            return;
        }
        broadcastInternal(entry->diag_topic_id, diag_buf);
    }
}

/*
 * @brief  端点级 fd 事件分发：每个端点自行判断 fd 归属，不认识则忽略
 * @note   端点回调可能执行用户代码并注销服务（删除 entry），每步后按名重查（约束 1）
 */
void OmniRuntime::Impl::onServiceEndpointEvent(const std::string& name, int fd,
                                               uint32_t events) {
    std::map<std::string, LocalServiceEntry*>::iterator it = local_services_.find(name);
    if (it == local_services_.end()) return;
    LocalServiceEntry* entry = it->second;

    for (size_t i = 0; i < entry->endpoints.size(); ++i) {
        entry->endpoints[i]->onPollEvent(fd, events);
        it = local_services_.find(name);
        if (it == local_services_.end() || it->second != entry) return;
    }

    // 接入新客户端后同步其在 EventLoop 中的 fd（liveness / per-client notify）
    syncEndpointFds(name, entry);
}

void OmniRuntime::Impl::onServiceClientAccepted(const std::string& name, int client_id,
                                                IMessageConnection* client) {
    std::map<std::string, LocalServiceEntry*>::iterator it = local_services_.find(name);
    if (it == local_services_.end() || !client) return;
    LocalServiceEntry* entry = it->second;

    entry->clients[client_id] = client;
    entry->client_recv_buffers[client_id] = new Buffer();
    client_id_to_service_[client_id] = name;

    ClientSessionState session;
    session.generation = ++client_session_generation_;
    entry->client_sessions[client_id] = session;
    armClientSessionDeadline(name, client_id, entry);

    if (entry->service) {
        entry->service->onClientConnected(serviceClientLabel(client, client_id));
    }
}

void OmniRuntime::Impl::armClientSessionDeadline(const std::string& name, int client_id,
                                                 LocalServiceEntry* entry) {
    if (!entry) return;
    std::map<int, ClientSessionState>::iterator it = entry->client_sessions.find(client_id);
    if (it == entry->client_sessions.end()) return;
    ClientSessionState& session = it->second;
    if (session.deadline_timer_id > 0) {
        loop_->cancelTimer(session.deadline_timer_id);
        session.deadline_timer_id = 0;
    }
    session.generation = ++client_session_generation_;
    const uint64_t generation = session.generation;
    const uint32_t timeout_ms = session.phase == ClientSessionPhase::NEGOTIATING
        ? DEFAULT_SESSION_HELLO_TIMEOUT
        : (session.timeout_ms > 0 ? session.timeout_ms : DEFAULT_HEARTBEAT_TIMEOUT);
    session.deadline_timer_id = loop_->addTimer(timeout_ms,
        [this, name, client_id, generation]() {
            this->onClientSessionDeadline(name, client_id, generation);
        }, false);
}

void OmniRuntime::Impl::onClientSessionDeadline(const std::string& name, int client_id,
                                                uint64_t generation) {
    std::map<std::string, LocalServiceEntry*>::iterator it = local_services_.find(name);
    if (it == local_services_.end() || !it->second) return;
    LocalServiceEntry* entry = it->second;
    std::map<int, ClientSessionState>::iterator sit = entry->client_sessions.find(client_id);
    if (sit == entry->client_sessions.end()) return;
    if (sit->second.generation != generation) return;
    const bool negotiating = (sit->second.phase == ClientSessionPhase::NEGOTIATING);
    OMNI_LOG_WARN(LOG_TAG, "%s service=%s client=%d runtime_id=%s",
                  negotiating ? "session_hello_timeout" : "session_heartbeat_timeout",
                  name.c_str(), client_id, sit->second.runtime_id.c_str());
    closeClientSession(name, client_id);
}

void OmniRuntime::Impl::closeClientSession(const std::string& name, int client_id) {
    onServiceClientDisconnected(name, client_id);
}

void OmniRuntime::Impl::onServiceClientReadable(const std::string& name, int client_id) {
    Message msg;
    while (true) {
        // 每轮循环前重新确认 entry/client/buffer 存活：上一轮用户回调可能
        // unregisterService → delete entry（约束 1/2）
        std::map<std::string, LocalServiceEntry*>::iterator it = local_services_.find(name);
        if (it == local_services_.end()) return;
        LocalServiceEntry* entry = it->second;
        std::map<int, IMessageConnection*>::iterator tit = entry->clients.find(client_id);
        if (tit == entry->clients.end() || !tit->second) return;
        IMessageConnection* transport = tit->second;
        std::map<int, Buffer*>::iterator bit = entry->client_recv_buffers.find(client_id);
        if (bit == entry->client_recv_buffers.end()) return;
        Buffer* recv_buf = bit->second;

        int ret = readNextMessage(*transport, *recv_buf, msg);
        if (ret == 0) return;
        if (ret < 0) {
            OMNI_LOG_WARN(LOG_TAG, "invalid client stream for %s client[%d], disconnecting",
                          name.c_str(), client_id);
            onServiceClientDisconnected(name, client_id);
            return;
        }

        handleServiceClientMessage(name, client_id, msg);
    }
}

void OmniRuntime::Impl::handleServiceClientMessage(const std::string& name, int client_id,
                                                   const Message& msg) {
    std::map<std::string, LocalServiceEntry*>::iterator it = local_services_.find(name);
    if (it == local_services_.end()) return;
    LocalServiceEntry* entry = it->second;
    std::map<int, IMessageConnection*>::iterator tit = entry->clients.find(client_id);
    if (tit == entry->clients.end() || !tit->second) return;
    IMessageConnection* transport = tit->second;
    const char* transport_label = dataChannelKindName(transport->type());

    std::map<int, ClientSessionState>::iterator sit = entry->client_sessions.find(client_id);
    if (sit == entry->client_sessions.end()) {
        closeClientSession(name, client_id);
        return;
    }
    if (sit->second.phase == ClientSessionPhase::NEGOTIATING
        && msg.getType() != MessageType::MSG_SESSION_HELLO) {
        OMNI_LOG_WARN(LOG_TAG, "session_message_before_hello service=%s client=%d type=%s",
                      name.c_str(), client_id, messageTypeToString(msg.getType()));
        closeClientSession(name, client_id);
        return;
    }

    switch (msg.getType()) {
    case MessageType::MSG_SESSION_HELLO: {
        BufferView buf(msg.payload.data(), msg.payload.size());
        SessionHello hello;
        if (!deserializeSessionHello(buf, hello)
            || hello.version != SESSION_PROTOCOL_VERSION
            || hello.incarnation_id == 0) {
            OMNI_LOG_WARN(LOG_TAG, "malformed_session_hello service=%s client=%d",
                          name.c_str(), client_id);
            closeClientSession(name, client_id);
            return;
        }
        const uint32_t interval = clampHeartbeatInterval(hello.heartbeat_interval_ms);
        uint32_t requested_timeout = hello.requested_timeout_ms;
        if (requested_timeout == 0) {
            requested_timeout = DEFAULT_HEARTBEAT_TIMEOUT;
        }
        const uint32_t effective_timeout =
            negotiateSessionTimeout(interval, requested_timeout, data_max_session_timeout_ms_);
        std::string runtime_id = hello.runtime_id.empty() ? hello.process_name : hello.runtime_id;
        if (runtime_id.empty()) {
            runtime_id = "runtime-" + std::to_string(hello.pid);
        }
        const std::string session_key = makeRuntimeSessionKey(hello.host_id, runtime_id);

        sit = entry->client_sessions.find(client_id);
        if (sit == entry->client_sessions.end()) return;

        if (sit->second.phase == ClientSessionPhase::ACTIVE) {
            // 同一连接上的参数更新（Proxy.startHeartbeat）：不允许更换身份。
            if (sit->second.runtime_id != runtime_id
                || sit->second.incarnation_id != hello.incarnation_id) {
                OMNI_LOG_WARN(LOG_TAG, "session_rehello_identity_mismatch service=%s client=%d",
                              name.c_str(), client_id);
                closeClientSession(name, client_id);
                return;
            }
            sit->second.interval_ms = interval;
            sit->second.timeout_ms = effective_timeout;
            sit->second.last_heartbeat_ms = platform::currentTimeMs();
            armClientSessionDeadline(name, client_id, entry);
        } else {
            // 同 (host_id, runtime_id) 的新连接顶替旧连接：快速重启/重连立即生效，
            // 不等待旧会话超时。用户会看到旧 client 的 onClientDisconnected。
            std::map<std::string, int>::iterator rs = entry->runtime_sessions.find(session_key);
            if (rs != entry->runtime_sessions.end() && rs->second != client_id) {
                const int old_client_id = rs->second;
                std::map<int, ClientSessionState>::iterator osit =
                    entry->client_sessions.find(old_client_id);
                // 只有“不同代际”才顶替旧连接（进程重启）。同一 incarnation 下
                // 一个 runtime 可能合法地持有同一服务的多条连接（例如诊断 watcher
                // 的实例键连接 + 默认键连接），不能误关。
                const bool supersede = (osit == entry->client_sessions.end())
                    || osit->second.incarnation_id != hello.incarnation_id;
                if (supersede) {
                    OMNI_LOG_INFO(LOG_TAG, "data_session_superseded service=%s runtime_id=%s "
                                  "old_client=%d new_client=%d",
                                  name.c_str(), runtime_id.c_str(), old_client_id, client_id);
                    closeClientSession(name, old_client_id);
                    std::map<std::string, LocalServiceEntry*>::iterator re =
                        local_services_.find(name);
                    if (re == local_services_.end() || !re->second) return;
                    entry = re->second;
                    sit = entry->client_sessions.find(client_id);
                    if (sit == entry->client_sessions.end()) return;
                }
            }
            ClientSessionState& session = sit->second;
            session.runtime_id = runtime_id;
            session.host_id = hello.host_id;
            session.session_key = session_key;
            session.incarnation_id = hello.incarnation_id;
            session.interval_ms = interval;
            session.timeout_ms = effective_timeout;
            session.last_heartbeat_ms = platform::currentTimeMs();
            session.phase = ClientSessionPhase::ACTIVE;
            entry->runtime_sessions[session_key] = client_id;
            armClientSessionDeadline(name, client_id, entry);
        }

        // closeClientSession 可能注销服务并释放 entry；重新取 client transport。
        std::map<std::string, LocalServiceEntry*>::iterator re = local_services_.find(name);
        if (re == local_services_.end() || !re->second) return;
        entry = re->second;
        tit = entry->clients.find(client_id);
        if (tit == entry->clients.end() || !tit->second) return;

        SessionHelloAck ack;
        ack.status = (interval == hello.heartbeat_interval_ms
                      && (hello.requested_timeout_ms == 0
                          || effective_timeout == hello.requested_timeout_ms))
            ? SESSION_STATUS_OK : SESSION_STATUS_CLAMPED;
        ack.accepted_interval_ms = interval;
        ack.effective_timeout_ms = effective_timeout;
        ack.peer_incarnation_id = incarnation_id_;

        Message reply(MessageType::MSG_SESSION_HELLO_ACK, msg.getSequence());
        if (!serializeSessionHelloAck(ack, reply.payload)
            || !sendOnFd(tit->second, reply)) {
            OMNI_LOG_WARN(LOG_TAG, "session_hello_ack_send_failed service=%s client=%d",
                          name.c_str(), client_id);
            closeClientSession(name, client_id);
            return;
        }
        OMNI_LOG_INFO(LOG_TAG, "data_session_established service=%s client=%d runtime_id=%s "
                      "incarnation=%u interval=%u timeout=%u",
                      name.c_str(), client_id, runtime_id.c_str(), hello.incarnation_id,
                      interval, effective_timeout);
        break;
    }
    case MessageType::MSG_HEARTBEAT: {
        sit = entry->client_sessions.find(client_id);
        if (sit == entry->client_sessions.end()
            || sit->second.phase != ClientSessionPhase::ACTIVE) {
            closeClientSession(name, client_id);
            return;
        }
        BufferView buf(msg.payload.data(), msg.payload.size());
        uint32_t incarnation = 0;
        if (!buf.tryReadUint32(incarnation)
            || incarnation != sit->second.incarnation_id) {
            OMNI_LOG_WARN(LOG_TAG, "data_heartbeat_incarnation_mismatch service=%s client=%d",
                          name.c_str(), client_id);
            closeClientSession(name, client_id);
            return;
        }
        sit->second.last_heartbeat_ms = platform::currentTimeMs();
        armClientSessionDeadline(name, client_id, entry);

        // 心跳 ACK 可丢弃：非阻塞、不占 owner loop 发送预算
        tit = entry->clients.find(client_id);
        if (tit != entry->clients.end() && tit->second) {
            Message ack(MessageType::MSG_HEARTBEAT_ACK, msg.getSequence());
            ack.payload.writeUint32(incarnation_id_);
            if (!sendOnFdBestEffort(tit->second, ack)) {
                OMNI_LOG_DEBUG(LOG_TAG, "heartbeat_ack_send_dropped service=%s client=%d",
                               name.c_str(), client_id);
            }
        }
        break;
    }
    case MessageType::MSG_INVOKE:
        onInvokeRequest(name, client_id, msg, transport_label);
        break;
    case MessageType::MSG_INVOKE_ONEWAY:
        onInvokeOneWayRequest(name, msg, transport_label);
        break;
    case MessageType::MSG_SUBSCRIBE_BROADCAST: {
        uint32_t topic_id = 0;
        std::string topic_name;
        if (!decodeSubscribeBroadcastPayload(msg, topic_id, topic_name)) {
            OMNI_LOG_WARN(LOG_TAG,
                          "malformed_subscribe_broadcast transport=%s seq=%u err=%d",
                          transport_label, msg.getSequence(),
                          static_cast<int>(ErrorCode::ERR_DESERIALIZE));
            break;
        }
        const bool is_shm = transport->isFramed();
        emitDiagHook(entry, DIAG_EVENT_SUBSCRIBE, msg);
        // emitDiagHook 可能触发断连/用户回调并注销本服务（约束 1）：注册订阅前重查
        it = local_services_.find(name);
        if (it == local_services_.end() || it->second != entry) break;
        if (entry->clients.find(client_id) == entry->clients.end()) break;
        if (is_shm) {
            topic_runtime_.addShmSubscriberService(topic_id, name,
                                                   static_cast<uint32_t>(client_id));
        } else {
            topic_runtime_.addTcpSubscriber(topic_id, client_id);
        }
        OMNI_LOG_INFO(LOG_TAG, "Broadcast subscriber client[%d] added for topic %s (id=0x%08x)",
                      client_id, topic_name.c_str(), topic_id);
        // 新绑定订阅者需要收到 reset + 每个 key 的当前快照 + snapshot_end。
        // 所有 topic 都走同一路径（无 key topic 也使用 key=0）；发送失败不回滚订阅关系。
        int snapshot_ret = sendTopicSnapshot(entry, name, client_id, is_shm, topic_id);
        if (snapshot_ret != 0) {
            OMNI_LOG_WARN(LOG_TAG,
                          "topic_snapshot_failed service=%s client[%d] topic=%s err=%d",
                          name.c_str(), client_id, topic_name.c_str(), snapshot_ret);
        }
        break;
    }
    case MessageType::MSG_BROADCAST: {
        // 防御分支：正常拓扑下广播由发布者发往订阅者，服务端不会收到；
        // 仍与客户端直连路径共用同一解码+诊断+分发 helper
        if (!dispatchBroadcastMessage(msg, std::string(), std::string(), std::string())) {
            OMNI_LOG_WARN(LOG_TAG,
                          "malformed_broadcast transport=server service=%s client=%d seq=%u err=%d",
                          name.c_str(), client_id, msg.getSequence(),
                          static_cast<int>(ErrorCode::ERR_DESERIALIZE));
        }
        break;
    }
    default:
        OMNI_LOG_DEBUG(LOG_TAG, "Unhandled message for %s client[%d]: %s",
                       name.c_str(), client_id, messageTypeToString(msg.getType()));
        break;
    }
}

bool OmniRuntime::Impl::dispatchBroadcastMessage(const Message& msg,
                                                 const std::string& publisher_service,
                                                 const std::string& host_id,
                                                 const std::string& instance_id) {
    uint32_t topic_id = 0;
    uint64_t epoch = 0;
    uint64_t seq = 0;
    Buffer data;
    if (!decodeBroadcastPayload(msg, topic_id, epoch, seq, data)) {
        return false;
    }
    TopicKeyedUpdate update;
    Buffer value;
    if (!decodeTopicEnvelope(data, update, value)) {
        return false;
    }
    if (update.epoch != epoch) {
        return false;
    }
    update.topic_id = topic_id;
    update.publisher_service = publisher_service;
    update.host_id = host_id;
    update.instance_id = instance_id;
    emitDiagEvent(DIAG_EVENT_BROADCAST, msg);
    // 空发布者身份（防御路径）退化为空选择器：匹配任意发布者。
    topic_runtime_.dispatchFrom(publisher_service, update, seq, value);
    return true;
}

void OmniRuntime::Impl::onServiceClientDisconnected(const std::string& name, int client_id) {
    std::map<std::string, LocalServiceEntry*>::iterator it = local_services_.find(name);
    if (it == local_services_.end()) {
        client_id_to_service_.erase(client_id);
        return;
    }
    LocalServiceEntry* entry = it->second;
    std::map<int, IMessageConnection*>::iterator cit = entry->clients.find(client_id);
    if (cit == entry->clients.end()) {
        client_id_to_service_.erase(client_id);
        return;
    }

    std::map<int, ClientSessionState>::iterator sit = entry->client_sessions.find(client_id);
    if (sit != entry->client_sessions.end()) {
        if (sit->second.deadline_timer_id > 0) {
            loop_->cancelTimer(sit->second.deadline_timer_id);
            sit->second.deadline_timer_id = 0;
        }
        if (!sit->second.session_key.empty()) {
            std::map<std::string, int>::iterator rs =
                entry->runtime_sessions.find(sit->second.session_key);
            if (rs != entry->runtime_sessions.end() && rs->second == client_id) {
                entry->runtime_sessions.erase(rs);
            }
        }
        entry->client_sessions.erase(sit);
    }

    IMessageConnection* client = cit->second;
    // 先摘除 EventLoop 注册再释放对象（约束 3）
    if (client && client->fd() >= 0) {
        loop_->removeFd(client->fd());
        entry->endpoint_fds.erase(client->fd());
    }
    entry->clients.erase(cit);

    client_id_to_service_.erase(client_id);
    topic_runtime_.removeTcpSubscriberFd(client_id);
    topic_runtime_.removeShmSubscriberService(name, client_id);

    std::map<int, Buffer*>::iterator bit = entry->client_recv_buffers.find(client_id);
    if (bit != entry->client_recv_buffers.end()) {
        delete bit->second;
        entry->client_recv_buffers.erase(bit);
    }

    std::string label = serviceClientLabel(client, client_id);
    if (entry->service) {
        entry->service->onClientDisconnected(label);
    }

    // 用户回调可能注销服务 → entry 及其 endpoint 已释放（析构完成资源回收）
    it = local_services_.find(name);
    if (it == local_services_.end() || it->second != entry) return;

    // 最后通知端点释放 per-client transport（removeClient 幂等）
    for (size_t i = 0; i < entry->endpoints.size(); ++i) {
        entry->endpoints[i]->removeClient(client_id);
    }
}

void OmniRuntime::Impl::sendInvokeResultReply(const std::string& name,
                                               LocalServiceEntry* entry,
                                               int client_id, uint32_t seq,
                                               const InvokeDispatchResult& result) {
    if (!entry) return;
    Message reply = (result.status == InvokeDispatchStatus::SUCCESS)
        ? makeInvokeSuccessReply(seq, result.response)
        : makeInvokeErrorReply(seq, static_cast<ErrorCode>(
            result.error_code != 0 ? result.error_code
                                   : static_cast<int>(ErrorCode::ERR_INVOKE_FAILED)));
    emitDiagHook(entry, DIAG_EVENT_RESPONSE, reply);
    // emitDiagHook 可能经话题分发执行用户回调并注销服务（约束 1）
    if (!isEntryAlive(name, entry)) return;
    std::map<int, IMessageConnection*>::iterator tit = entry->clients.find(client_id);
    IMessageConnection* transport = (tit != entry->clients.end()) ? tit->second : NULL;
    if (transport && !sendOnFd(transport, reply)) {
        OMNI_LOG_WARN(LOG_TAG, "invoke_reply_send_failed service=%s client=%d seq=%u status=%d",
                      name.c_str(), client_id, seq, result.error_code);
    }
}

void OmniRuntime::Impl::onInvokeRequest(const std::string& service_name, int client_id,
                                        const Message& msg,
                                        const char* transport_label) {
    std::map<std::string, LocalServiceEntry*>::iterator it = local_services_.find(service_name);
    if (it == local_services_.end()) return;

    LocalServiceEntry* entry = it->second;
    Service* service = entry->service;
    if (!service) return;

    emitDiagHook(entry, DIAG_EVENT_REQUEST, msg);
    emitDiagEvent(DIAG_EVENT_REQUEST, msg);

    // emitDiagHook 可能经话题分发执行用户回调并注销服务（约束 1）：调用前重查
    it = local_services_.find(service_name);
    if (it == local_services_.end() || it->second != entry) return;
    service = entry->service;
    if (!service) return;

    if (service_executor_) {
        uint32_t method_id = 0;
        Buffer request;
        bool need_handler = false;
        InvokeDispatchResult prepared = prepareLocalInvoke(
            service, msg, transport_label, service_name.c_str(),
            method_id, request, need_handler);
        if (!isEntryAlive(service_name, entry)) return;
        if (!need_handler) {
            sendInvokeResultReply(service_name, entry, client_id, msg.getSequence(), prepared);
            return;
        }
        uint64_t client_generation = 0;
        std::map<int, ClientSessionState>::const_iterator sit = entry->client_sessions.find(client_id);
        if (sit != entry->client_sessions.end()) client_generation = sit->second.generation;
        if (!enqueueWorkerInvoke(service_name, entry, service, msg.getSequence(), method_id,
                                 request, client_id, client_generation, transport_label, true)) {
            OMNI_LOG_WARN(LOG_TAG,
                          "invoke_rejected_busy service=%s client=%d seq=%u transport=%s",
                          service_name.c_str(), client_id, msg.getSequence(), transport_label);
            InvokeDispatchResult busy;
            busy.status = InvokeDispatchStatus::INVOKE_FAILED;
            busy.error_code = static_cast<int>(ErrorCode::ERR_BUSY);
            if (isEntryAlive(service_name, entry)) {
                sendInvokeResultReply(service_name, entry, client_id, msg.getSequence(), busy);
            }
        }
        return;
    }

    InvokeDispatchResult result = dispatchLocalInvoke(service, msg, transport_label,
                                                      service_name.c_str());

    // dispatchLocalInvoke 内执行用户 onInvoke，回调可能 unregisterService → delete entry。
    // 返回后必须重新判活，避免访问已释放的 entry 字段。
    if (!isEntryAlive(service_name, entry)) return;
    sendInvokeResultReply(service_name, entry, client_id, msg.getSequence(), result);
}

void OmniRuntime::Impl::onInvokeOneWayRequest(const std::string& service_name,
                                              const Message& msg,
                                              const char* transport_label) {
    std::map<std::string, LocalServiceEntry*>::iterator it = local_services_.find(service_name);
    if (it == local_services_.end()) return;
    LocalServiceEntry* entry = it->second;
    Service* service = entry->service;
    if (!service) return;
    emitDiagHook(entry, DIAG_EVENT_ONE_WAY, msg);
    emitDiagEvent(DIAG_EVENT_ONE_WAY, msg);

    // emitDiagHook 可能经话题分发执行用户回调并注销服务（约束 1）：调用前重查
    it = local_services_.find(service_name);
    if (it == local_services_.end() || it->second != entry) return;
    service = entry->service;
    if (!service) return;

    if (service_executor_) {
        uint32_t method_id = 0;
        Buffer request;
        bool need_handler = false;
        InvokeDispatchResult prepared = prepareLocalInvoke(
            service, msg, transport_label, service_name.c_str(),
            method_id, request, need_handler);
        if (!isEntryAlive(service_name, entry)) return;
        if (!need_handler) {
            if (prepared.status == InvokeDispatchStatus::IDL_MISMATCH) {
                OMNI_LOG_ERROR(LOG_TAG,
                               "oneway_idl_mismatch service=%s method=0x%08x err=%d message discarded",
                               service_name.c_str(), method_id, prepared.error_code);
            }
            return;
        }
        if (!enqueueWorkerInvoke(service_name, entry, service, msg.getSequence(), method_id,
                                 request, -1, 0, transport_label, false)) {
            OMNI_LOG_WARN(LOG_TAG, "oneway_rejected_busy service=%s seq=%u transport=%s",
                          service_name.c_str(), msg.getSequence(), transport_label);
        }
        return;
    }

    InvokeDispatchResult result = dispatchLocalInvoke(service, msg, transport_label,
                                                      service_name.c_str());
    if (result.status == InvokeDispatchStatus::IDL_MISMATCH) {
        uint32_t iface_id = 0, idl_hash = 0, method_id = 0;
        Buffer ignored;
        decodeInvokePayload(msg, iface_id, idl_hash, method_id, ignored);
        OMNI_LOG_ERROR(LOG_TAG,
                       "oneway_idl_mismatch service=%s method=0x%08x err=%d message discarded",
                       service_name.c_str(), method_id, result.error_code);
    }
}

InvokeDispatchResult OmniRuntime::Impl::prepareLocalInvoke(Service* service,
                                                            const Message& msg,
                                                            const char* transport_label,
                                                            const char* service_name,
                                                            uint32_t& method_id,
                                                            Buffer& request,
                                                            bool& need_handler) {
    need_handler = false;
    InvokeDispatchResult result;
    result.status = InvokeDispatchStatus::DECODE_FAILED;
    result.error_code = 0;

    uint32_t interface_id = 0;
    uint32_t client_idl_hash = 0;
    method_id = 0;
    if (!decodeInvokePayload(msg, interface_id, client_idl_hash, method_id, request)) {
        OMNI_LOG_WARN(LOG_TAG,
                      "malformed_invoke_payload service=%s transport=%s seq=%u err=%d",
                      service_name, transport_label, msg.getSequence(),
                      static_cast<int>(ErrorCode::ERR_DESERIALIZE));
        result.status = InvokeDispatchStatus::DECODE_FAILED;
        result.error_code = static_cast<int>(ErrorCode::ERR_DESERIALIZE);
        return result;
    }

    if (interface_id == OMNI_DIAG_IFACE_ID) {
        return dispatchDiagInvoke(service_name, request);
    }

    if (service->interfaceInfo().interface_id != interface_id) {
        result.status = InvokeDispatchStatus::INTERFACE_MISMATCH;
        result.error_code = static_cast<int>(ErrorCode::ERR_INTERFACE_NOT_FOUND);
        return result;
    }

    // 严格 IDL 校验：客户端声明哈希（非 0）时，服务端注册的方法哈希必须与之相等；
    // 服务端未声明（0）或方法不存在一律视为不匹配，避免 C 服务漏注册哈希时静默放行。
    // client_idl_hash == 0 表示调用方无法提供哈希（如 omni-cli hex 模式），保持兼容放行。
    if (client_idl_hash != 0) {
        uint32_t server_idl_hash = 0;
        const InterfaceInfo& iface = service->interfaceInfo();
        for (size_t i = 0; i < iface.methods.size(); ++i) {
            if (iface.methods[i].method_id == method_id) {
                server_idl_hash = iface.methods[i].idl_hash;
                break;
            }
        }
        if (client_idl_hash != server_idl_hash) {
            OMNI_LOG_WARN(LOG_TAG,
                          "idl_mismatch service=%s transport=%s method=0x%08x "
                          "client_hash=0x%08x server_hash=0x%08x",
                          service_name, transport_label, method_id,
                          client_idl_hash, server_idl_hash);
            result.status = InvokeDispatchStatus::IDL_MISMATCH;
            result.error_code = static_cast<int>(ErrorCode::ERR_IDL_MISMATCH);
            return result;
        }
    }

    need_handler = true;
    result.status = InvokeDispatchStatus::SUCCESS;
    return result;
}

InvokeDispatchResult OmniRuntime::Impl::executeLocalInvoke(Service* service,
                                                            uint32_t method_id,
                                                            const Buffer& request,
                                                            const char* transport_label,
                                                            const char* service_name,
                                                            uint32_t seq) {
    InvokeDispatchResult result;
    result.error_code = 0;
    int invoke_status = 0;
    try {
        invoke_status = service->onInvoke(method_id, request, result.response);
    } catch (...) {
        OMNI_LOG_ERROR(LOG_TAG,
                       "invoke_exception service=%s transport=%s seq=%u method=0x%08x",
                       service_name, transport_label, seq, method_id);
        invoke_status = static_cast<int>(ErrorCode::ERR_INTERNAL);
    }
    if (invoke_status != 0) {
        OMNI_LOG_WARN(LOG_TAG,
                      "invoke_failed service=%s transport=%s seq=%u method=0x%08x err=%d",
                      service_name, transport_label, seq, method_id,
                      invoke_status);
        result.status = InvokeDispatchStatus::INVOKE_FAILED;
        result.error_code = invoke_status;
        return result;
    }
    result.status = InvokeDispatchStatus::SUCCESS;
    return result;
}

InvokeDispatchResult OmniRuntime::Impl::dispatchLocalInvoke(Service* service, const Message& msg,
                                                            const char* transport_label,
                                                            const char* service_name) {
    uint32_t method_id = 0;
    Buffer request;
    bool need_handler = false;
    InvokeDispatchResult prepared = prepareLocalInvoke(
        service, msg, transport_label, service_name, method_id, request, need_handler);
    if (!need_handler) return prepared;
    return executeLocalInvoke(service, method_id, request, transport_label,
                              service_name, msg.getSequence());
}

bool OmniRuntime::Impl::submitWorkerJob(const std::string& name,
                                        const std::shared_ptr<WorkerInvokeJob>& job) {
    if (!service_executor_ || !job) return false;
    try {
        std::function<void()> task = [this, job]() { this->runWorkerInvoke(job); };
        return service_executor_->submit(task);
    } catch (...) {
        OMNI_LOG_ERROR(LOG_TAG, "worker_job_wrap_failed service=%s", name.c_str());
        return false;
    }
}

bool OmniRuntime::Impl::enqueueWorkerInvoke(const std::string& name, LocalServiceEntry* entry,
                                            Service* service, uint32_t sequence,
                                            uint32_t method_id, Buffer& request,
                                            int client_id, uint64_t client_generation,
                                            const char* transport, bool expect_reply) {
    if (!service_executor_ || !entry || !service) return false;

    std::shared_ptr<WorkerInvokeJob> job(new (std::nothrow) WorkerInvokeJob());
    if (!job) return false;
    job->service_name = name;
    job->service = service;
    job->entry = entry;
    job->sequence = sequence;
    job->method_id = method_id;
    job->client_id = client_id;
    job->client_generation = client_generation;
    job->expect_reply = expect_reply;
    job->transport_label = transport ? transport : "";
    job->request = std::move(request);

    if (!submitWorkerJob(name, job)) {
        return false;
    }
    // 回调并发执行；计数用于阻止注销/销毁在途回调引用的 Service（owner 线程访问）。
    entry->worker_callbacks++;
    return true;
}

void OmniRuntime::Impl::runWorkerInvoke(const std::shared_ptr<WorkerInvokeJob>& job) {
    if (!job || !job->service) return;
    InvokeDispatchResult result = executeLocalInvoke(
        job->service, job->method_id, job->request, job->transport_label.c_str(),
        job->service_name.c_str(), job->sequence);
    job->status = result.status;
    job->error_code = result.error_code;
    job->response = std::move(result.response);

    bool posted = false;
    try {
        if (loop_) {
            posted = loop_->postInternal([this, job]() { this->onWorkerInvokeDone(job); });
        }
    } catch (...) {
        posted = false;
    }
    if (!posted) {
        OMNI_LOG_WARN(LOG_TAG, "worker_completion_dropped service=%s seq=%u",
                      job->service_name.c_str(), job->sequence);
    }
}

void OmniRuntime::Impl::onWorkerInvokeDone(const std::shared_ptr<WorkerInvokeJob>& job) {
    if (!job) return;
    std::map<std::string, LocalServiceEntry*>::iterator eit =
        local_services_.find(job->service_name);
    if (eit == local_services_.end() || eit->second != job->entry) return;
    LocalServiceEntry* entry = eit->second;
    if (entry->worker_callbacks > 0) entry->worker_callbacks--;

    InvokeDispatchResult result;
    result.status = job->status;
    result.error_code = job->error_code;
    result.response = std::move(job->response);

    if (job->expect_reply) {
        bool generation_ok = false;
        std::map<int, ClientSessionState>::const_iterator cs =
            entry->client_sessions.find(job->client_id);
        if (cs != entry->client_sessions.end()
            && cs->second.generation == job->client_generation) {
            generation_ok = true;
        }
        if (generation_ok) {
            sendInvokeResultReply(job->service_name, entry, job->client_id,
                                  job->sequence, result);
        } else {
            OMNI_LOG_WARN(LOG_TAG,
                          "invoke_reply_dropped_client_gone service=%s client=%d seq=%u",
                          job->service_name.c_str(), job->client_id, job->sequence);
        }
    } else if (result.status == InvokeDispatchStatus::IDL_MISMATCH) {
        OMNI_LOG_ERROR(LOG_TAG,
                       "oneway_idl_mismatch service=%s seq=%u err=%d message discarded",
                       job->service_name.c_str(), job->sequence, result.error_code);
    }
}

InvokeDispatchResult OmniRuntime::Impl::dispatchDiagInvoke(const char* service_name,
                                                           const Buffer& request) {
    InvokeDispatchResult result;
    result.status = InvokeDispatchStatus::SUCCESS;
    result.error_code = 0;

    std::map<std::string, LocalServiceEntry*>::iterator eit = local_services_.find(service_name);
    LocalServiceEntry* entry = (eit != local_services_.end()) ? eit->second : NULL;
    if (!entry) {
        result.status = InvokeDispatchStatus::INVOKE_FAILED;
        result.error_code = static_cast<int>(ErrorCode::ERR_SERVICE_NOT_FOUND);
        return result;
    }

    bool enable = (request.size() >= 1 && request.data()[0] != 0);
    if (!enable && diag_.active_count == 0) {
        result.response.writeUint8(0);
        return result;
    }

    if (enable && !entry->diag_enabled) {
        std::string diag_topic = "__diag__" + std::string(service_name);
        uint32_t tid = topic_runtime_.getTopicId(diag_topic);
        if (tid == 0) {
            int pub_ret = publishTopicInternal(diag_topic, 0, 0);
            if (pub_ret != 0) {
                result.status = InvokeDispatchStatus::INVOKE_FAILED;
                result.error_code = pub_ret;
            } else {
                tid = topic_runtime_.getTopicId(diag_topic);
            }
        }
        // publishTopicInternal 会阻塞等待 SM reply，期间可能经 SM 消息触发用户回调
        // 注销本服务（约束 1），返回后须重查 entry 存活
        eit = local_services_.find(service_name);
        entry = (eit != local_services_.end()) ? eit->second : NULL;
        if (tid != 0 && entry) {
            entry->diag_topic_id = tid;
            entry->diag_enabled = true;
            diag_.active_count++;
            OMNI_LOG_INFO(LOG_TAG, "diag_enabled service=%s topic=%s topic_id=0x%08x",
                          service_name, diag_topic.c_str(), entry->diag_topic_id);
            result.response.writeUint8(0);
        } else {
            result.status = InvokeDispatchStatus::INVOKE_FAILED;
            result.error_code = static_cast<int>(ErrorCode::ERR_UNKNOWN);
        }
    } else if (!enable) {
        if (entry->diag_enabled && diag_.active_count > 0) {
            diag_.active_count--;
        }
        entry->diag_enabled = false;
        entry->diag_topic_id = 0;
        OMNI_LOG_INFO(LOG_TAG, "diag_disabled service=%s", service_name);
        result.response.writeUint8(0);
    } else {
        result.response.writeUint8(0);
    }
    return result;
}

// ============================================================
// 数据面直连 — ConnectionManager 回调
// ============================================================

void OmniRuntime::Impl::onDirectMessage(const std::string& service_name, Message& msg) {
    MessageType type = msg.getType();
    uint32_t seq = msg.getSequence();

    // 只有 MSG_INVOKE_REPLY 才可能消费为 RPC 回复。其余消息类型（MSG_BROADCAST、
    // MSG_HEARTBEAT_ACK 等主动消息）即使 seq 恰好命中正在等待的槽，也绝不进入
    // pending 槽——否则会被误当成 invoke 回复（seq 碰撞应答错配）。
    if (type == MessageType::MSG_INVOKE_REPLY) {
        if (storeAndConsumeDataReply(seq, msg)) {
            return;
        }
    }

    switch (type) {
    case MessageType::MSG_BROADCAST: {
        // 按连接携带的发布者实例身份回填来源（决策 D5）：连接上登记了 ServiceInfo 时
        // 使用其 name / host_id / instance_id，未登记（防御路径）则退化为旧式全量分发
        std::string publisher_service;
        std::string source_host_id;
        std::string source_instance_id;
        ServiceState* state = findServiceState(service_name);
        if (state && state->has_info) {
            publisher_service = state->info.name;
            source_host_id = state->info.host_id;
            source_instance_id = state->info.instance_id;
        }
        if (!dispatchBroadcastMessage(msg, publisher_service, source_host_id,
                                      source_instance_id)) {
            OMNI_LOG_WARN(LOG_TAG,
                          "malformed_broadcast transport=direct seq=%u err=%d",
                          msg.getSequence(), static_cast<int>(ErrorCode::ERR_DESERIALIZE));
        }
        break;
    }
    case MessageType::MSG_SESSION_HELLO_ACK: {
        BufferView buf(msg.payload.data(), msg.payload.size());
        SessionHelloAck ack;
        if (!deserializeSessionHelloAck(buf, ack)) {
            OMNI_LOG_WARN(LOG_TAG, "malformed_session_hello_ack key=%s",
                          service_name.c_str());
            break;
        }
        ServiceConnection* conn = conn_mgr_ ? conn_mgr_->getConnection(service_name) : NULL;
        if (!conn) break;
        conn->session_status = ack.status;
        conn->session_interval_ms = clampHeartbeatInterval(ack.accepted_interval_ms);
        conn->session_timeout_ms = ack.effective_timeout_ms > 0
            ? ack.effective_timeout_ms : DEFAULT_HEARTBEAT_TIMEOUT;
        conn->peer_incarnation = ack.peer_incarnation_id;
        conn->session_ready = (ack.status != SESSION_STATUS_REJECTED);
        conn->session_ack_received = true;
        break;
    }
    case MessageType::MSG_HEARTBEAT_ACK: {
        BufferView buf(msg.payload.data(), msg.payload.size());
        uint32_t peer_incarnation = 0;
        const bool has_peer = buf.tryReadUint32(peer_incarnation);
        ServiceConnection* conn = conn_mgr_ ? conn_mgr_->getConnection(service_name) : NULL;
        if (conn && has_peer) {
            if (conn->peer_incarnation != 0 && peer_incarnation != 0
                && conn->peer_incarnation != peer_incarnation) {
                OMNI_LOG_WARN(LOG_TAG, "service_incarnation_changed key=%s old=%u new=%u",
                              service_name.c_str(), conn->peer_incarnation,
                              peer_incarnation);
                handleServiceLost(service_name);
                break;
            }
            conn->peer_incarnation = peer_incarnation;
        }
        ServiceState* hb_state = findServiceState(service_name);
        if (hb_state && hb_state->has_heartbeat) {
            hb_state->heartbeat.last_ack_time = platform::currentTimeMs();
            hb_state->heartbeat.pending = false;
            if (hb_state->heartbeat.deadline_timer_id > 0) {
                loop_->cancelTimer(hb_state->heartbeat.deadline_timer_id);
                hb_state->heartbeat.deadline_timer_id = 0;
            }
        }
        break;
    }
    default:
        OMNI_LOG_DEBUG(LOG_TAG, "Unhandled direct message from %s: %s",
                       service_name.c_str(), messageTypeToString(type));
        break;
    }
}

void OmniRuntime::Impl::onDirectDisconnect(const std::string& service_name) {
    OMNI_LOG_WARN(LOG_TAG, "Direct connection to %s lost", service_name.c_str());
    diag_.stats.connection_errors++;

    // 断开前拷贝该连接绑定的话题：handleServiceLost 会移除连接并调度重连，
    // 重连成功后按此重放订阅。notifyError 会执行用户回调且可能修改
    // services_ 中该服务的条目，不能持迭代器/引用（约束 1/2）。
    // is_topic_publisher 旧语义（仅 pub_info.name 为空时成立）导致共享真实
    // 服务名的订阅者连接断开时既不重订阅也不通知错误；现在只要连接绑定过
    // 话题订阅（含共享连接），断开都通知订阅者。
    std::vector<std::string> topics;
    ServiceState* rc_state = findServiceState(service_name);
    if (rc_state && rc_state->has_reconnect) {
        topics = rc_state->reconnect.topic_subscriptions;
    }
    // 断开的发布者实例身份：仅通知匹配该来源的订阅错误回调，避免实例级订阅
    // 因无关发布者掉线收到假 ERR_CONNECTION_CLOSED
    std::string pub_service;
    std::string pub_instance_id;
    if (rc_state && rc_state->has_info) {
        pub_service = rc_state->info.name;
        pub_instance_id = rc_state->info.instance_id;
    }

    handleServiceLost(service_name);

    // 订阅回调保留：直连重连后会重放 MSG_SUBSCRIBE_BROADCAST，forgetSubscription
    // 会让重放回来的广播因缺少本地回调而静默丢弃
    for (size_t i = 0; i < topics.size(); ++i) {
        OMNI_LOG_WARN(LOG_TAG, "Topic subscription '%s' lost with publisher connection %s",
                      topics[i].c_str(), service_name.c_str());
        topic_runtime_.notifyError(fnv1a_32(topics[i]), pub_service, pub_instance_id,
                                   ErrorCode::ERR_CONNECTION_CLOSED);
    }
}

} // namespace omnibinder
