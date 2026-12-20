#include "core/omni_runtime.h"
#include "core/runtime_helpers.h"
#include "transport/transport_selector.h"
#include "omnibinder/buffer_view.h"
#include "omnibinder/log.h"
#include <memory>
#include <new>

#define LOG_TAG "OmniRuntimeService"

namespace omnibinder {

namespace {

// 反序列化 "count + N 条 T" 回复体。count 来自网络，先按剩余字节数做上限校验，
// 避免畸形/损坏报文触发超大 reserve；分配失败返回错误码而非崩溃（无异常传播）
template <typename T, typename ReadFn>
int decodeCountedVector(BufferView& rbuf, ReadFn read_one, std::vector<T>& out,
                        size_t min_element_bytes) {
    uint32_t count = 0;
    if (!rbuf.tryReadUint32(count)) {
        return static_cast<int>(ErrorCode::ERR_DESERIALIZE);
    }
    if (min_element_bytes == 0) {
        min_element_bytes = 1;
    }
    if (count > rbuf.remaining() / min_element_bytes) {
        return static_cast<int>(ErrorCode::ERR_DESERIALIZE);
    }
    std::vector<T> decoded;
    try {
        decoded.reserve(count);
    } catch (const std::bad_alloc&) {
        return static_cast<int>(ErrorCode::ERR_OUT_OF_MEMORY);
    }
    for (uint32_t i = 0; i < count; ++i) {
        T item;
        if (!read_one(rbuf, item)) {
            return static_cast<int>(ErrorCode::ERR_DESERIALIZE);
        }
        decoded.push_back(item);
    }
    out.swap(decoded);
    return 0;
}

} // namespace

// ============================================================
// 服务注册
// ============================================================

int OmniRuntime::Impl::registerService(Service* service) {
    if (!service) {
        return static_cast<int>(ErrorCode::ERR_INVALID_PARAM);
    }
    {
        std::lock_guard<std::recursive_mutex> lock(api_mutex_);
        if (!started_) {
            const std::string& name = service->name();
            if (declared_services_.find(name) != declared_services_.end()
                || local_services_.find(name) != local_services_.end()) {
                return static_cast<int>(ErrorCode::ERR_SERVICE_EXISTS);
            }
            declared_services_[name] = service;
            return 0;
        }
    }
    return callSerialized([this, service]() -> int {
        return registerServiceInternal(service, true);
    });
}

bool OmniRuntime::Impl::isTransientSmError(int error) const {
    return error == static_cast<int>(ErrorCode::ERR_SM_UNREACHABLE)
        || error == static_cast<int>(ErrorCode::ERR_SEND_FAILED)
        || error == static_cast<int>(ErrorCode::ERR_TIMEOUT)
        || error == static_cast<int>(ErrorCode::ERR_CONNECTION_CLOSED);
}

int OmniRuntime::Impl::registerServiceInternal(Service* service, bool allow_pending) {
    if (!initialized_ || !service) {
        return static_cast<int>(ErrorCode::ERR_NOT_INITIALIZED);
    }

    const std::string& name = service->name();
    if (local_services_.find(name) != local_services_.end()) {
        return static_cast<int>(ErrorCode::ERR_SERVICE_EXISTS);
    }

    LocalServiceEntry* entry = new LocalServiceEntry();
    entry->service = service;

    std::string advertise_host;
    int     ret = initializeServiceListener(entry, service, advertise_host);
    if (ret != 0) {
        delete entry;
        return ret;
    }

    ShmConfig shm_config = service->shmConfig();
    initializeServiceShm(name, service->instanceId(), entry,
        shm_config.req_ring_capacity,
        shm_config.resp_ring_capacity);

    // 先进入本地服务表：即使 SM 暂不可达，本地端点/onStart 也已经启动。
    local_services_[name] = entry;
    const uint16_t registered_port = entry->port;
    service->onStart();

    // onStart 是用户回调重入点，可能 unregisterService 释放 entry（约束 1）。
    if (!isEntryAlive(name, entry)) {
        return 0;
    }

    ret = registerServiceWithManager(name, service, entry, advertise_host);
    if (ret != 0) {
        if (allow_pending && isTransientSmError(ret)) {
            ready_ = false;
            publishDeclaredTopicsForService(name, entry, service, true);
            OMNI_LOG_WARN(LOG_TAG,
                          "service %s activated locally; SM registration pending err=%d",
                          name.c_str(), ret);
            return 0;
        }

        // 非临时错误：撤销本地服务，保持注册失败语义。
        local_services_.erase(name);
        removeServiceEndpointsFromLoop(entry);
        detachClientsFromEntry(name, entry);
        service->onStop();
        service->runtime_ = NULL;
        delete entry;
        return ret;
    }

    publishDeclaredTopicsForService(name, entry, service, allow_pending);
    ready_ = sm_channel_.isConnected();
    OMNI_LOG_INFO(LOG_TAG, "Registered service %s on port %u", name.c_str(), registered_port);
    return 0;
}

int OmniRuntime::Impl::initializeServiceListener(LocalServiceEntry* entry, Service* service,
                                                 std::string& advertise_host) {
    IServerEndpoint* tcp = createServerEndpoint(service->name(), TransportType::TCP,
                                                  TransportConfig());
    if (!tcp) {
        return static_cast<int>(ErrorCode::ERR_LISTEN_FAILED);
    }
    int port = tcp->start("0.0.0.0", 0, TransportConfig());
    if (port < 0) {
        delete tcp;
        return static_cast<int>(ErrorCode::ERR_LISTEN_FAILED);
    }

    entry->endpoints.push_back(tcp);
    // 先绑定 runtime，再发布 port：外部线程观察到 port 非零时，runtime_ 已可见。
    service->runtime_ = owner_;
    entry->port = static_cast<uint16_t>(port);
    service->setPort(entry->port);
    advertise_host = resolveRegisterHost(service, listenerAdvertiseHost());
    wireServiceEndpoint(service->name(), entry, tcp);
    return 0;
}

std::string OmniRuntime::Impl::listenerAdvertiseHost() const {
    // core 固定以 0.0.0.0 绑定 TCP 监听；历史实现经
    // platform::getSocketAddress(listen_fd) 得到的也是通配地址。
    return normalizeAdvertiseHost("0.0.0.0");
}

std::string OmniRuntime::Impl::resolveRegisterHost(Service* service,
                                                     const std::string& listener_host) const {
    if (service && !service->getRegisterHost().empty()) {
        return service->getRegisterHost();
    }
    // register_host_ 由 api_mutex_ 统一保护（setRegisterHost/getRegisterHost 同锁），
    // 本函数可能在 owner 线程执行，也可能在无 driver 的内联路径执行
    std::lock_guard<std::recursive_mutex> lock(api_mutex_);
    if (!register_host_.empty()) {
        return register_host_;
    }
    return normalizeAdvertiseHost(listener_host);
}

void OmniRuntime::Impl::initializeServiceShm(const std::string& name,
                                              const std::string& instance_id,
                                              LocalServiceEntry* entry,
                                              size_t req_ring_capacity, size_t resp_ring_capacity) {
    // SHM 端点：每个客户端创建自己的 SHM，服务端通过握手打开；
    // 容量为 0 时由 SHM 传输使用默认值。
    TransportConfig config(req_ring_capacity, resp_ring_capacity);
    IServerEndpoint* shm = createServerEndpoint(name, TransportType::SHM, config, instance_id,
                                                host_id_);
    if (!shm) {
        OMNI_LOG_WARN(LOG_TAG, "createServerEndpoint(SHM) failed for service %s", name.c_str());
        return;
    }
    if (shm->start("", 0, config) != 0) {
        OMNI_LOG_WARN(LOG_TAG, "Failed to start SHM endpoint for service %s", name.c_str());
        delete shm;
        return;
    }

    entry->endpoints.push_back(shm);
    wireServiceEndpoint(name, entry, shm);
}

void OmniRuntime::Impl::wireServiceEndpoint(const std::string& name, LocalServiceEntry* entry,
                                            IServerEndpoint* endpoint) {
    // 回调只捕获 name：entry 可能被用户回调注销释放，回调内必须按名重查（约束 1）
    endpoint->setAcceptCallback([this, name](int client_id, IMessageConnection* client) {
        onServiceClientAccepted(name, client_id, client);
    });
    endpoint->setReadableCallback([this, name](int client_id) {
        onServiceClientReadable(name, client_id);
    });
    endpoint->setDisconnectCallback([this, name](int client_id) {
        onServiceClientDisconnected(name, client_id);
    });
    syncEndpointFds(name, entry);
}

void OmniRuntime::Impl::syncEndpointFds(const std::string& name, LocalServiceEntry* entry) {
    if (!entry) return;

    std::vector<int> fds;
    for (size_t i = 0; i < entry->endpoints.size(); ++i) {
        entry->endpoints[i]->pollFds(fds);
    }
    std::set<int> wanted(fds.begin(), fds.end());

    // 摘除已失效的 fd（正常断开路径已先摘除；此处兜底防残留，约束 3）
    std::set<int>::iterator reg = entry->endpoint_fds.begin();
    while (reg != entry->endpoint_fds.end()) {
        if (wanted.find(*reg) == wanted.end()) {
            loop_->removeFd(*reg);
            entry->endpoint_fds.erase(reg++);
        } else {
            ++reg;
        }
    }

    for (size_t i = 0; i < fds.size(); ++i) {
        int fd = fds[i];
        if (entry->endpoint_fds.find(fd) != entry->endpoint_fds.end()) continue;
        loop_->addFd(fd, EventLoop::EVENT_READ | EventLoop::EVENT_ERROR,
            [this, name](int efd, uint32_t ev) { this->onServiceEndpointEvent(name, efd, ev); });
        entry->endpoint_fds.insert(fd);
    }
}

int OmniRuntime::Impl::registerServiceWithManager(const std::string& name, Service* service,
                                                  LocalServiceEntry* entry,
                                                  const std::string& advertise_host) {
    return sendRegisterToManager(name, service, entry->port, advertise_host, NULL);
}

int OmniRuntime::Impl::sendRegisterToManager(const std::string& name, Service* service,
                                             uint16_t port, const std::string& advertise_host,
                                             ServiceHandle* out_handle) {
    Message msg(MessageType::MSG_REGISTER, allocSequence());
    ServiceInfo svc_info;
    svc_info.name = name;
    svc_info.host = advertise_host;
    svc_info.port = port;
    svc_info.host_id = host_id_;
    svc_info.instance_id = service->instanceId();
    svc_info.shm_config = service->shmConfig();
    svc_info.interfaces.push_back(service->interfaceInfo());
    if (!serializeServiceInfo(svc_info, msg.payload)) {
        OMNI_LOG_ERROR(LOG_TAG, "serialize_register_payload_failed service=%s", name.c_str());
        return static_cast<int>(ErrorCode::ERR_SERIALIZE);
    }

    if (!sendToSM(msg)) {
        return static_cast<int>(ErrorCode::ERR_SEND_FAILED);
    }

    Message reply;
    int ret = waitForReply(msg.getSequence(), effectiveTimeout(0), reply);
    if (ret != 0) {
        return ret;
    }

    ServiceHandle handle = INVALID_HANDLE;
    if (!decodeUint32ReplyPayload(reply, handle)) {
        return static_cast<int>(ErrorCode::ERR_DESERIALIZE);
    }
    if (handle == INVALID_HANDLE) {
        return static_cast<int>(ErrorCode::ERR_REGISTER_FAILED);
    }
    if (out_handle) {
        *out_handle = handle;
    }
    return 0;
}

void OmniRuntime::Impl::detachClientsFromEntry(const std::string& name,
                                               LocalServiceEntry* entry) {
    if (!entry) {
        return;
    }
    for (std::map<int, IMessageConnection*>::iterator it = entry->clients.begin();
         it != entry->clients.end(); ++it) {
        client_id_to_service_.erase(it->first);
        topic_runtime_.removeTcpSubscriberFd(it->first);
        topic_runtime_.removeShmSubscriberService(name, it->first);
    }
    for (std::map<int, ClientSessionState>::iterator sit = entry->client_sessions.begin();
         sit != entry->client_sessions.end(); ++sit) {
        if (sit->second.deadline_timer_id > 0) {
            loop_->cancelTimer(sit->second.deadline_timer_id);
            sit->second.deadline_timer_id = 0;
        }
    }
    entry->client_sessions.clear();
    entry->runtime_sessions.clear();
    entry->clients.clear();
}

void OmniRuntime::Impl::cleanupPendingServiceRegistration(const std::string& name,
                                                          LocalServiceEntry* entry) {
    if (!entry) {
        return;
    }

    removeServiceEndpointsFromLoop(entry);

    // 注册等待 SM reply 期间，端点 fd 已注册，可能有客户端接入。entry 随后会被
    // delete，若不先摘除这些客户端 fd，fd 号被复用时 EventLoop::addFd 会因表内
    // 残留而静默失败（约束 3）。
    detachClientsFromEntry(name, entry);
}

void OmniRuntime::Impl::removeServiceEndpointsFromLoop(LocalServiceEntry* entry) {
    if (!entry) {
        return;
    }

    // 端点 fd（监听/主控/握手）与 per-client fd（TCP client fd、SHM liveness fd）
    // 都必须在 entry/endpoint 销毁前从 event-loop 摘除（约束 3）
    for (std::set<int>::iterator it = entry->endpoint_fds.begin();
         it != entry->endpoint_fds.end(); ++it) {
        loop_->removeFd(*it);
    }
    entry->endpoint_fds.clear();
}

int OmniRuntime::Impl::unregisterService(Service* service) {
    if (!service) {
        return static_cast<int>(ErrorCode::ERR_INVALID_PARAM);
    }
    {
        std::lock_guard<std::recursive_mutex> lock(api_mutex_);
        if (!started_) {
            std::map<std::string, Service*>::iterator it = declared_services_.find(service->name());
            if (it == declared_services_.end()) {
                return static_cast<int>(ErrorCode::ERR_SERVICE_NOT_FOUND);
            }
            declared_services_.erase(it);
            return 0;
        }
    }
    return callSerialized([this, service]() -> int {
        return unregisterServiceInternal(service);
    });
}

int OmniRuntime::Impl::unregisterServiceInternal(Service* service) {
    if (!service) return static_cast<int>(ErrorCode::ERR_INVALID_PARAM);
    
    const std::string& name = service->name();
    std::map<std::string, Service*>::iterator declared = declared_services_.find(name);
    if (declared != declared_services_.end()) {
        declared_services_.erase(declared);
        return 0;
    }

    std::map<std::string, LocalServiceEntry*>::iterator it = local_services_.find(name);
    if (it == local_services_.end()) {
        return static_cast<int>(ErrorCode::ERR_SERVICE_NOT_FOUND);
    }

    // worker 回调排队/执行期间不能释放 entry/Service；调用方需等待回调完成后再注销。
    if (it->second->worker_callbacks > 0) {
        OMNI_LOG_WARN(LOG_TAG,
                      "unregister busy: service=%s has %u worker callbacks outstanding",
                      name.c_str(), static_cast<unsigned>(it->second->worker_callbacks));
        return static_cast<int>(ErrorCode::ERR_BUSY);
    }
    
    Message msg(MessageType::MSG_UNREGISTER, allocSequence());
    if (!msg.payload.writeString(name)) {
        return static_cast<int>(ErrorCode::ERR_SERIALIZE);
    }
    sendToSM(msg);
    
    LocalServiceEntry* entry = it->second;
    // 先从 local_services_ 摘除 entry，再执行 onStop()：onStop() 回调内若
    // 重入 unregisterService/registerService，不会 double-free 或操作已释放的
    // entry（各判活路径发现 map 中已无该服务会立即返回）
    local_services_.erase(it);
    removeServiceEndpointsFromLoop(entry);
    
    detachClientsFromEntry(name, entry);
    
    topic_runtime_.forgetPublishedTopicsByOwner(name);
    removeTopicPublishersByOwner(name);

    // 服务在诊断启用状态下注销：同时递减全局诊断计数，否则 diag_.active_count 单调泄漏
    if (entry->diag_enabled && diag_.active_count > 0) {
        diag_.active_count--;
        entry->diag_enabled = false;
    }

    service->onStop();
    service->runtime_ = NULL;
    delete entry;
    
    OMNI_LOG_INFO(LOG_TAG, "Unregistered service %s", name.c_str());
    return 0;
}

// ============================================================
// 服务发现
// ============================================================

int OmniRuntime::Impl::lookupService(const std::string& service_name, ServiceInfo& info) {
    return callSerialized([this, &service_name, &info]() -> int {
        return lookupServiceInfo(service_name, info);
    });
}

int OmniRuntime::Impl::lookupServiceInfo(const std::string& service_name, ServiceInfo& info) {
    ServiceState* cached = findServiceState(service_name);
    if (cached && cached->has_info) {
        info = cached->info;
        return 0;
    }

    Message msg(MessageType::MSG_LOOKUP, allocSequence());
    if (!msg.payload.writeString(service_name)) {
        return static_cast<int>(ErrorCode::ERR_SERIALIZE);
    }

    Message reply;
    int ret = sendSMRequestAndWaitReply(msg, reply);
    if (ret != 0) return ret;

    // 单次解析：bool + ServiceInfo 顺序读取，避免先 decodeBool 再用 BufferView
    // 重读同一字段的两遍解析风格
    BufferView rbuf(reply.payload.data(), reply.payload.size());
    bool found = false;
    if (!rbuf.tryReadBool(found)) {
        return static_cast<int>(ErrorCode::ERR_DESERIALIZE);
    }
    if (!found) {
        return static_cast<int>(ErrorCode::ERR_SERVICE_NOT_FOUND);
    }
    if (!deserializeServiceInfo(rbuf, info)) {
        return static_cast<int>(ErrorCode::ERR_DESERIALIZE);
    }

    ServiceState& svc_state = ensureServiceState(service_name);
    svc_state.info = info;
    svc_state.has_info = true;
    return 0;
}

int OmniRuntime::Impl::listServices(std::vector<ServiceInfo>& services) {
    return callSerialized([this, &services]() -> int {
        return listServicesInternal(services);
    });
}

int OmniRuntime::Impl::listServiceInstances(const std::string& name,
                                            std::vector<ServiceInfo>& out) {
    return callSerialized([this, &name, &out]() -> int {
        return listServiceInstancesInternal(name, out);
    });
}

int OmniRuntime::Impl::lookupServiceInstance(const std::string& name,
                                             const std::string& instance_id,
                                             ServiceInfo& info) {
    return callSerialized([this, &name, &instance_id, &info]() -> int {
        return lookupServiceInstanceInternal(name, instance_id, info);
    });
}

int OmniRuntime::Impl::lookupServiceInstanceInternal(const std::string& name,
                                                     const std::string& instance_id,
                                                     ServiceInfo& info) {
    std::vector<ServiceInfo> instances;
    int ret = listServiceInstancesInternal(name, instances);
    if (ret != 0) {
        return ret;
    }
    for (size_t i = 0; i < instances.size(); ++i) {
        if (instances[i].instance_id == instance_id) {
            info = instances[i];
            return 0;
        }
    }
    return static_cast<int>(ErrorCode::ERR_SERVICE_NOT_FOUND);
}

int OmniRuntime::Impl::listServicesInternal(std::vector<ServiceInfo>& services) {
    Message msg(MessageType::MSG_LIST_SERVICES, allocSequence());

    Message reply;
    int ret = sendSMRequestAndWaitReply(msg, reply);
    if (ret != 0) return ret;

    BufferView rbuf(reply.payload.data(), reply.payload.size());
    return decodeCountedVector(rbuf,
        [](BufferView& b, ServiceInfo& v) -> bool { return deserializeServiceInfo(b, v); },
        services, 28);
}

int OmniRuntime::Impl::listServiceInstancesInternal(const std::string& name,
                                                    std::vector<ServiceInfo>& out) {
    Message msg(MessageType::MSG_LIST_INSTANCES, allocSequence());
    if (!msg.payload.writeString(name)) {
        return static_cast<int>(ErrorCode::ERR_SERIALIZE);
    }

    Message reply;
    int ret = sendSMRequestAndWaitReply(msg, reply);
    if (ret != 0) return ret;
    if (reply.getType() != MessageType::MSG_LIST_INSTANCES_REPLY) {
        return static_cast<int>(ErrorCode::ERR_PROTOCOL_ERROR);
    }

    BufferView rbuf(reply.payload.data(), reply.payload.size());
    bool found = false;
    if (!rbuf.tryReadBool(found)) {
        return static_cast<int>(ErrorCode::ERR_DESERIALIZE);
    }
    if (!found) {
        out.clear();
        return static_cast<int>(ErrorCode::ERR_SERVICE_NOT_FOUND);
    }

    return decodeCountedVector(rbuf,
        [](BufferView& b, ServiceInfo& v) -> bool { return deserializeServiceInfo(b, v); },
        out, 28);
}

int OmniRuntime::Impl::queryInterfaces(const std::string& service_name,
                                        std::vector<InterfaceInfo>& interfaces) {
    return callSerialized([this, &service_name, &interfaces]() -> int {
        return queryInterfacesInternal(service_name, interfaces);
    });
}

int OmniRuntime::Impl::queryInterfacesInternal(const std::string& service_name,
                                              std::vector<InterfaceInfo>& interfaces) {
    Message msg(MessageType::MSG_QUERY_INTERFACES, allocSequence());
    if (!msg.payload.writeString(service_name)) {
        return static_cast<int>(ErrorCode::ERR_SERIALIZE);
    }
    
    Message reply;
    int ret = sendSMRequestAndWaitReply(msg, reply);
    if (ret != 0) return ret;
    
    // 单次解析：bool + count + InterfaceInfo 顺序读取
    BufferView rbuf(reply.payload.data(), reply.payload.size());
    bool found = false;
    if (!rbuf.tryReadBool(found)) {
        return static_cast<int>(ErrorCode::ERR_DESERIALIZE);
    }
    if (!found) {
        return static_cast<int>(ErrorCode::ERR_SERVICE_NOT_FOUND);
    }
    return decodeCountedVector(rbuf,
        [](BufferView& b, InterfaceInfo& v) -> bool { return deserializeInterfaceInfo(b, v); },
        interfaces, 10);
}

int OmniRuntime::Impl::queryPublishedTopics(const std::string& service_name,
                                            std::vector<std::string>& topics) {
    return queryPublishedTopics(service_name, topics, 0);
}

int OmniRuntime::Impl::queryPublishedTopics(const std::string& service_name,
                                            std::vector<std::string>& topics,
                                            uint32_t timeout_ms) {
    return callSerialized([this, &service_name, &topics, timeout_ms]() -> int {
        return queryPublishedTopicsInternal(service_name, topics, timeout_ms);
    });
}

int OmniRuntime::Impl::queryPublishedTopicsInternal(
    const std::string& service_name, std::vector<std::string>& topics,
    uint32_t timeout_ms) {
    Message msg(MessageType::MSG_QUERY_PUBLISHED_TOPICS, allocSequence());
    if (!msg.payload.writeString(service_name)) {
        return static_cast<int>(ErrorCode::ERR_SERIALIZE);
    }

    Message reply;
    int ret = sendSMRequestAndWaitReply(msg, reply, timeout_ms);
    if (ret != 0) {
        return ret;
    }
    if (reply.getType() != MessageType::MSG_QUERY_PUBLISHED_TOPICS_REPLY) {
        return static_cast<int>(ErrorCode::ERR_PROTOCOL_ERROR);
    }

    BufferView rbuf(reply.payload.data(), reply.payload.size());
    bool found = false;
    std::vector<std::string> decoded_topics;
    if (!deserializePublishedTopicsReply(rbuf, found, decoded_topics)) {
        return static_cast<int>(ErrorCode::ERR_DESERIALIZE);
    }
    if (!found) {
        topics.clear();
        return static_cast<int>(ErrorCode::ERR_SERVICE_NOT_FOUND);
    }

    topics.swap(decoded_topics);
    return 0;
}

} // namespace omnibinder
