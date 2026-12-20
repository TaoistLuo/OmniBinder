/**************************************************************************************************
 * @file        runtime.h
 * @brief       进程级运行时入口 — 控制面 + 数据面 + 诊断的统一 API
 *
 * 线程模型：
 *   - 对外提供线程安全公共 API
 *   - 内部由 owner event-loop 串行驱动
 *   - 回调在 owner event-loop 线程执行
 *   - `stop()` 可从任意线程安全调用
 *
 * @author      taoist.luo
 * @version     1.0.0
 * @date        2025-02-11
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
#ifndef OMNIBINDER_RUNTIME_H
#define OMNIBINDER_RUNTIME_H

#include "omnibinder/types.h"
#include "omnibinder/buffer.h"
#include "omnibinder/error.h"
#include <string>
#include <vector>
#include <functional>

namespace omnibinder {

class Service;
class ServiceProxyBase;

/* @brief 服务实例状态关注条件；instance_id 为空表示该服务下全部逻辑实例
 * @note   host_id 仅为兼容字段，不参与逻辑匹配；逻辑身份 = service_name + instance_id。 */
struct ServiceWatchRequest {
    std::string service_name;
    std::string host_id;      // 兼容字段，不参与逻辑匹配
    std::string instance_id;  // 空串表示该服务下全部实例

    ServiceWatchRequest() {}
    ServiceWatchRequest(const std::string& name, const std::string& host,
                        const std::string& instance)
        : service_name(name), host_id(host), instance_id(instance) {}
};

/* @brief 服务实例上线/离线关注回调
 * @param[in] watch_id 注册时返回的 watch 组 ID
 * @param[in] identity 实际实例身份；初始无匹配时为 filter 身份
 * @param[in] online   true 上线，false 离线 */
typedef std::function<void(uint64_t watch_id, const ServiceIdentity& identity,
                           bool online)> ServiceWatchCallback;

/* @brief 话题消息回调（仅携带 topic_id 与数据，不区分发布者实例） */
typedef std::function<void(uint32_t topic_id, const Buffer& data)> TopicCallback;
/* @brief 话题错误回调（topic 不存在 / 发布者离线 / IDL 不匹配时触发） */
typedef std::function<void(uint32_t topic_id, ErrorCode error, const Buffer& raw_data)> TopicErrorCallback;
/* @brief 诊断事件回调（watchPid 订阅的运行时事件流） */
typedef std::function<void(const Buffer& data)> DiagEventCallback;

/* @brief owner event-loop 每次轮询后的 tick 回调
 * @note  在 owner 线程执行；必须短小、非阻塞、不得抛异常。 */
typedef std::function<void()> LoopTickCallback;

/* @brief 话题订阅回调模式
 * @note  EveryFrame：每收到一帧都回调（含同 seq 周期重发）；
 *        OnChange：仅 epoch 变化或 seq 更新时回调，同 seq 重发只刷新活跃状态。 */
enum class TopicCallbackMode : uint8_t {
    EveryFrame = 0,
    OnChange   = 1
};

/* @brief 话题消息回调（携带来源实例身份，决策 D5）
 * @details 服务级与实例级订阅共用本回调类型：收到消息时回传发布者的 host_id 与
 *          instance_id，订阅方据此区分数据来自哪个实例，无需改动消息 payload。 */
typedef std::function<void(const std::string& host_id, const std::string& instance_id,
                           uint32_t topic_id, const Buffer& data)> TopicSourceCallback;

/* @brief 话题订阅选择器：服务级（指定服务的全部实例）/ 实例级（指定实例）
 * @note  与旧 subscribeTopic(topic, ...) 的"仅按主题名（任意服务）"语义并存。
 *        服务级/实例级订阅与 TopicSourceCallback 搭配；旧接口与 TopicCallback 搭配。 */
struct TopicSubscriptionSelector {
    std::string publisher_service;  // 发布者服务名
    std::string host_id;            // 兼容字段；逻辑身份不再依赖 host_id
    std::string instance_id;        // 实例级：目标逻辑实例标识
    bool        instance_level;     // true 实例级；false 服务级

    TopicSubscriptionSelector() : instance_level(false) {}

    /* @brief 构造服务级选择器（该服务发布的 topic 全部实例） */
    static TopicSubscriptionSelector service(const std::string& publisher_service) {
        TopicSubscriptionSelector selector;
        selector.publisher_service = publisher_service;
        return selector;
    }

    /* @brief 构造实例级选择器（仅该服务的目标逻辑实例） */
    static TopicSubscriptionSelector instance(const std::string& publisher_service,
                                              const std::string& instance_id) {
        TopicSubscriptionSelector selector;
        selector.publisher_service = publisher_service;
        selector.instance_id = instance_id;
        selector.instance_level = true;
        return selector;
    }

    /* @brief 兼容旧调用：host_id 仅保留字段值，不参与逻辑匹配 */
    static TopicSubscriptionSelector instance(const std::string& publisher_service,
                                              const std::string& host_id,
                                              const std::string& instance_id) {
        TopicSubscriptionSelector selector = instance(publisher_service, instance_id);
        selector.host_id = host_id;
        return selector;
    }
};

/* @brief 生成数据面逻辑实例连接键
 * @param[in]  name        服务名称
 * @param[in]  instance_id 目标实例标识
 * @return 用于 invoke/heartbeat/重连/断开的连接键
 * @note   默认实例（instance_id 为空）的键即服务名本身；显式实例键在服务名后
 *         追加逻辑实例键。host_id 属于 endpoint 元数据，不参与连接键，
 *         因此同一逻辑实例迁移到其它板子后仍复用同一连接身份。
 *         与 connectServiceInstance() 配套：绑定实例后，invoke/心跳/重连/断开
 *         均以本键寻址该实例的数据面连接。 */
std::string makeServiceConnectionKey(const std::string& name,
                                     const std::string& instance_id);

/* @brief 进程级运行时入口：控制面（注册/发现/心跳/服务状态关注）+ 数据面（直连 RPC/广播）+ 诊断 */
class OmniRuntime {
public:
    OmniRuntime();
    ~OmniRuntime();

    // ============================================================
    // 生命周期
    // ============================================================

    /* @brief 初始化本地运行时资源（不连接 ServiceManager）
     * @param[in]  sm_host ServiceManager 所在主机地址（IP 或域名）
     * @param[in]  sm_port ServiceManager 监听端口（默认 9900）
     * @return 0 成功，<0 本地资源创建失败
     * @note   init() 只创建 EventLoop/ConnectionManager 等本地资源；
     *         SM 连接、服务注册、topic 发布、proxy 连接都在 start() 中执行。 */
    int  init(const std::string& sm_host, uint16_t sm_port = 9900);

    /* @brief 启动运行时并阻塞驱动 owner event-loop
     * @return 0 正常结束；<0 生命周期错误（未 init / 已运行）
     * @note   启动后依次连接 SM、激活已声明服务、发布 topic、连接 proxy。
     *         必须由业务线程调用；本函数不创建线程。 */
    int  start();

    /* @brief 启动运行时并指定 owner event-loop 的轮询等待策略
     * @param[in] poll_timeout_ms 每轮 poll 的最大等待毫秒数：
     *                            -1 无限阻塞（默认低 CPU 模式）；
     *                            0  非阻塞忙轮询（最低延迟，CPU 占用 100%）；
     *                            N>0 最多等待 N ms。
     * @param[in] on_tick 每轮 poll 处理完后在 owner 线程执行的回调；
     *                    可为空。必须短小、非阻塞、不得抛异常。
     * @return 0 正常结束；<0 生命周期/参数错误
     * @note   poll_timeout_ms == -1 时 on_tick 必须为空，否则返回 ERR_INVALID_PARAM；
     *         需要喂狗时使用 N>0，避免空闲期间无法执行 tick。
     *         on_tick 只在 start() 的 event-loop 轮询循环中执行；owner 线程处于同步 RPC
     *         reply-wait 期间不会执行，长阻塞会延迟喂狗。
     *         本函数仍然只驱动同一个 owner event-loop，不创建线程。 */
    int  start(int poll_timeout_ms, const LoopTickCallback& on_tick);

    /* @brief 停止 event-loop（线程安全，可从任意线程调用）
     * @note   仅标记停止；实际退出在下一轮事件循环检查时生效 */
    void stop();

    /* @brief 查询 event-loop 是否正在运行
     * @return true 正在运行，false 已停止 */
    bool isRunning() const;

    /* @brief 查询运行时是否已完成 SM 连接与服务/代理激活
     * @return true 已 ready，false 仍在等待 SM 或激活中 */
    bool isReady() const;

    // ============================================================
    // 控制面 — 与 ServiceManager 交互
    // ============================================================

    // 服务注册/发现

    /* @brief 声明本地服务（start 前只保存声明，start 后动态激活）
     * @param[in]  service 服务实例指针（由 IDL 生成的 Stub 子类）
     * @return 0 成功，<0 失败（服务名重复/参数错误）
     * @note   Service 生命周期由调用方管理，stop/注销前不可释放。 */
    int registerService(Service* service);

    /* @brief 从 ServiceManager 注销本地服务
     * @param[in]  service 之前注册的服务实例指针
     * @return 0 成功，<0 失败（未注册或 SM 通信错误）
     * @note   注销后所有已连接的 Proxy 将收到服务离线状态通知 */
    int unregisterService(Service* service);

    /* @brief 按名称查找远程服务
     * @param[in]  name 服务名称
     * @param[out] info 服务信息（地址、端口、接口列表等）
     * @return 0 成功，<0 失败（不存在或 SM 通信错误） */
    int lookupService(const std::string& name, ServiceInfo& info);

    /* @brief 列出所有已注册服务
     * @param[out] services 服务信息列表
     * @return 0 成功，<0 SM 通信错误 */
    int listServices(std::vector<ServiceInfo>& services);

    /* @brief 列出指定服务名下的全部实例（跨主机与实例身份）
     * @param[in]  name 服务名称
     * @param[out] out  服务实例信息列表；每项含 name、instance_id、host_id、host、port
     * @return 0 成功；ERR_SERVICE_NOT_FOUND 该名称下无任何实例；ERR_DESERIALIZE 应答畸形
     * @note   结果顺序为 SM 注册表实例键字典序（确定性，与 lookupService 选取的第一实例一致）；
     *         线程安全，内部经 callSerialized 投递到 owner event-loop */
    int listServiceInstances(const std::string& name, std::vector<ServiceInfo>& out);

    /* @brief 按逻辑身份查询服务实例（name + instance_id）
     * @param[in]  name        服务名称
     * @param[in]  instance_id 逻辑实例标识（空串表示默认实例）
     * @param[out] info        找到时返回实例信息（host_id 仅作为部署元数据）
     * @return 0 成功；ERR_SERVICE_NOT_FOUND 不存在；其它 SM 通信错误
     * @note   host_id 不参与逻辑身份匹配；实例 id 由业务保证在集群内唯一。 */
    int lookupServiceInstance(const std::string& name, const std::string& instance_id,
                              ServiceInfo& info);

    /* @brief 查询指定服务的接口定义列表
     * @param[in]  name   服务名称
     * @param[out] ifaces 接口信息列表
     * @return 0 成功，<0 失败 */
    int queryInterfaces(const std::string& name, std::vector<InterfaceInfo>& ifaces);

    /* @brief 查询指定服务已发布的 topic 列表
     * @param[in]  name       服务名称
     * @param[out] topics     topic 名称列表
     * @param[in]  timeout_ms 超时时间（毫秒，0 使用默认值）
     * @return 0 成功，<0 失败（含超时） */
    int queryPublishedTopics(const std::string& name, std::vector<std::string>& topics,
                             uint32_t timeout_ms = 0);

    // 话题声明（向 SM 注册发布/订阅关系）

    /* @brief 向 ServiceManager 声明 topic 发布
     * @param[in]  topic_name topic 名称
     * @param[in]  idl_hash   发布者 topic IDL 哈希（由 omni-idlc 生成；0 表示不声明）
     * @param[in]  period_ms  周期刷新间隔（ms）；0 表示每次应用调用只立即发送一次，
     *                        大于 0 表示应用调用后按周期重发最新缓存（不递增 seq）
     * @return 0 成功，<0 失败
     * @note   声明后其他服务可通过 queryPublishedTopics 发现此 topic；
     *         订阅者声明了期望哈希时，ServiceManager 会将本哈希转发给订阅者，
     *         哈希不一致会导致订阅失败（ERR_IDL_MISMATCH）且不投递数据；
     *         周期不参与 IDL 兼容性哈希 */
    int publishTopic(const std::string& topic_name, uint32_t idl_hash, uint32_t period_ms);

    /* @brief 订阅指定 topic（控制面注册 + 数据面接收）
     * @param[in]  topic_name topic 名称
     * @param[in]  mode       回调模式（EveryFrame / OnChange）
     * @param[in]  on_msg    消息回调（在 owner event-loop 线程执行）
     * @param[in]  on_err    错误回调（可选，topic 不存在或发布者离线时触发）
     * @return 0 成功，<0 失败
     * @note   回调在 owner event-loop 线程执行，应避免长时间阻塞 */
    int subscribeTopic(const std::string& topic_name, TopicCallbackMode mode,
                       const TopicCallback& on_msg, const TopicErrorCallback& on_err);

    /* @brief 订阅指定 topic（携带期望 IDL 哈希，控制面注册 + 数据面接收）
     * @param[in]  topic_name         topic 名称
     * @param[in]  expected_idl_hash  订阅者期望的 topic IDL 哈希（由 omni-idlc 生成；0 表示不校验）
     * @param[in]  mode               回调模式（EveryFrame / OnChange）
     * @param[in]  on_msg             消息回调（在 owner event-loop 线程执行）
     * @param[in]  on_err             错误回调（发布者哈希不匹配时收到 ERR_IDL_MISMATCH）
     * @return 0 成功，<0 失败；发布者哈希与期望不一致时返回 ERR_IDL_MISMATCH
     * @note   发布者尚未上线时订阅成功，待发布者通知到达后校验；不匹配则经 on_err 通知且不投递数据 */
    int subscribeTopic(const std::string& topic_name, uint32_t expected_idl_hash,
                       TopicCallbackMode mode, const TopicCallback& on_msg,
                       const TopicErrorCallback& on_err);

    /* @brief 取消 topic 订阅
     * @param[in]  topic_name topic 名称
     * @return 0 成功，<0 失败 */
    int unsubscribeTopic(const std::string& topic_name);

    /* @brief 按选择器订阅 topic（服务级 / 实例级，回调携带来源实例身份）
     * @param[in]  selector          订阅选择器（服务级或实例级）
     * @param[in]  topic_name        topic 名称
     * @param[in]  expected_idl_hash 订阅者期望的 topic IDL 哈希（0 表示不校验）
     * @param[in]  mode              回调模式（EveryFrame / OnChange）
     * @param[in]  on_msg            消息回调（携带发布者 host_id + instance_id；host_id 为端点元数据）
     * @param[in]  on_err            错误回调（可选）
     * @return 0 成功，<0 失败；发布者哈希与期望不一致时返回 ERR_IDL_MISMATCH
     * @note   服务级订阅该发布者服务的全部实例：每个实例使用独立数据面连接，
     *         回调据 host_id / instance_id 区分来源；实例级仅订阅指定实例。
     *         同一运行时对同一 (选择器, topic) 重复订阅为追加，可分别订阅多个实例。 */
    int subscribeTopic(const TopicSubscriptionSelector& selector,
                       const std::string& topic_name, uint32_t expected_idl_hash,
                       TopicCallbackMode mode,
                       const TopicSourceCallback& on_msg, const TopicErrorCallback& on_err);

    /* @brief 按选择器取消 topic 订阅（与 subscribeTopic 选择器一一对应）
     * @param[in]  selector   订阅选择器
     * @param[in]  topic_name topic 名称
     * @return 0 成功，<0 失败
     * @note   仅移除该选择器对应的订阅与数据面绑定，不影响同话题的其它选择器订阅 */
    int unsubscribeTopic(const TopicSubscriptionSelector& selector,
                         const std::string& topic_name);

    // 服务状态关注

    /* @brief 关注服务实例状态（按 name/host/instance 过滤，持久订阅）
     * @param[in]  requests  关注条件列表；service_name 必填，instance 为空表示全部
     * @param[in]  callback  状态变化回调（owner event-loop 线程执行）
     * @param[out] watch_id  本次注册的 watch 组 ID
     * @return 0 成功（SM 未就绪时先本地登记，连接后自动重放）；
     *         ERR_INVALID_PARAM 参数/重叠条件；其它 SM 通信错误
     * @note   订阅成功后立即补发当前匹配实例状态；list 内条件重叠会整组拒绝。
     *         host_id 仅为兼容字段，不参与逻辑匹配。
     *         SM 尚未启动/连接时仍返回成功并保留 watch，SM 恢复后自动重新注册。 */
    int watchServices(const std::vector<ServiceWatchRequest>& requests,
                      const ServiceWatchCallback& callback,
                      uint64_t& watch_id);

    /* @brief 取消一个 watch 组
     * @param[in] watch_id watchServices 返回的 ID
     * @return 0 成功；<0 参数/状态错误 */
    int unwatchServices(uint64_t watch_id);

    // ============================================================
    // 数据面 — 服务间直连通信
    // ============================================================

    // 连接管理

    /* @brief 建立到指定服务的数据面直连
     * @param[in]  name 服务名称
     * @return 0 成功，<0 失败（服务不存在或网络错误）
     * @note   同机自动使用 SHM，跨机走 TCP */
    int  connectService(const std::string& name);

    /* @brief 建立到指定逻辑服务实例 (name, instance_id) 的数据面直连
     * @param[in]  name        服务名称
     * @param[in]  instance_id 逻辑实例标识；host_id 由 SM 解析为 endpoint
     * @return 0 成功；ERR_SERVICE_NOT_FOUND 该名称下无匹配实例；网络/协议错误时返回对应错误码
     * @note   通过 listServiceInstances 解析目标实例后建立直连，不新增线协议。
     *         连接以 makeServiceConnectionKey(name, instance_id) 为键，
     *         之后对该实例的 invoke / 心跳 / 自动重连 / 断开均使用同一连接键。
     *         host_id 是部署位置元数据，不参与逻辑身份；实例迁移后仍复用同一逻辑键。 */
    int  connectServiceInstance(const std::string& name,
                                const std::string& instance_id);

    /* @brief 兼容旧调用：host_id 仅为兼容占位，忽略，不参与逻辑身份 */
    int  connectServiceInstance(const std::string& name,
                                const std::string& host_id,
                                const std::string& instance_id);

    /* @brief 断开到指定服务的数据面直连
     * @param[in]  name 服务名称
     * @return 0 成功，<0 失败 */
    int  disconnectService(const std::string& name);

    /* @brief 断开到指定逻辑服务实例的数据面直连
     * @param[in]  name        服务名称
     * @param[in]  instance_id 逻辑实例标识
     * @return 0 成功，<0 失败
     * @note   与 connectServiceInstance 使用同一连接键，断开该实例的连接与
     *         重连/心跳状态；对同名的其它实例无影响 */
    int  disconnectServiceInstance(const std::string& name,
                                   const std::string& instance_id);

    /* @brief 兼容旧调用：host_id 仅为兼容占位，忽略，不参与逻辑身份 */
    int  disconnectServiceInstance(const std::string& name,
                                   const std::string& host_id,
                                   const std::string& instance_id);

    /* @brief 查询与指定服务的数据面连接状态
     * @param[in]  name 服务名称
     * @return true 已连接，false 未连接 */
    bool isServiceConnected(const std::string& name) const;

    /* @brief 查询与指定逻辑服务实例的数据面连接状态
     * @param[in]  name        服务名称
     * @param[in]  instance_id 逻辑实例标识
     * @return true 已连接，false 未连接
     * @note   连接以 makeServiceConnectionKey(name, instance_id) 为键，
     *         与 connectServiceInstance 配套。按实例建立的连接不能用按服务名的
     *         isServiceConnected(name) 检测（后者只命中以服务名为键的连接）。 */
    bool isServiceInstanceConnected(const std::string& name,
                                    const std::string& instance_id) const;

    /* @brief 兼容旧调用：host_id 仅为兼容占位，忽略，不参与逻辑身份 */
    bool isServiceInstanceConnected(const std::string& name, const std::string& host_id,
                                    const std::string& instance_id) const;

    // 自动重连 / 重连间隔 / 心跳的 name 参数是"数据面连接键"：服务级连接即服务名；
    // 实例级连接为 makeServiceConnectionKey(name, instance_id)。生成的 Proxy
    // 绑定实例后即以实例连接键调用本组 API，无需额外的实例版接口。

    /* @brief 启用/禁用自动重连
     * @param[in]  name   服务名称（或实例连接键 makeServiceConnectionKey(...)）
     * @param[in]  enable true 启用，false 禁用（默认启用）
     * @note   启用后连接断开时自动尝试重连（使用指数退避策略） */
    void enableAutoReconnect(const std::string& name, bool enable = true);

    /* @brief 设置重连间隔
     * @param[in]  name        服务名称（或实例连接键 makeServiceConnectionKey(...)）
     * @param[in]  interval_ms 重连间隔（毫秒） */
    void setReconnectInterval(const std::string& name, uint32_t interval_ms);

    // 心跳
    //
    // 两类心跳互相独立，不可混淆：
    // 1) 控制面会话心跳：每个 runtime 一条 MSG_CONTROL_HEARTBEAT，覆盖该 runtime
    //    下全部服务与订阅；间隔/超时在 init 的 Session Hello 中协商（可用
    //    setHeartbeatPolicy(interval, timeout) 配置）。本组接口无法启停它；
    //    停止向 SM 宣告存活的唯一方式是 stop()。
    // 2) 数据面连接保活：本组 startHeartbeat/stopHeartbeat 接口，调用方作为客户端
    //    对某个远端服务名的直连做心跳检测，超时后触发数据面自动重连。stopHeartbeat
    //    只停止该检测，不注销服务、不影响控制面会话心跳。

    /* @brief 启动到指定服务的数据面连接心跳检测
     * @param[in]  name        服务名称（或实例连接键 makeServiceConnectionKey(...)）
     * @param[in]  interval_ms 心跳发送间隔（毫秒，默认 DEFAULT_HEARTBEAT_INTERVAL）
     * @param[in]  timeout_ms  心跳超时阈值（毫秒，默认 DEFAULT_HEARTBEAT_TIMEOUT）
     * @note   超时后自动触发数据面重连（如果启用了自动重连）。
     *         不涉及本地服务向 SM 的控制面注册心跳 */
    void startHeartbeat(const std::string& name,
                        uint32_t interval_ms = DEFAULT_HEARTBEAT_INTERVAL,
                        uint32_t timeout_ms = DEFAULT_HEARTBEAT_TIMEOUT);

    /* @brief 停止到指定服务的数据面连接心跳检测
     * @param[in]  name 服务名称（或实例连接键 makeServiceConnectionKey(...)）
     * @note   只停止检测与该服务的超时重连调度；不注销服务、不影响控制面注册心跳 */
    void stopHeartbeat(const std::string& name);

    // RPC 调用

    /* @brief 同步 RPC 调用（阻塞等待响应）
     * @param[in]  name       服务名称
     * @param[in]  iface_id   接口 ID（由 IDL 生成）
     * @param[in]  method_id  方法 ID（由 IDL 生成）
     * @param[in]  idl_hash   IDL 哈希（用于接口版本校验）
     * @param[in]  req        请求参数（Buffer 序列化）
     * @param[out] resp       响应数据
     * @param[in]  timeout_ms 超时时间（毫秒，0 使用默认值）
     * @return 0 成功，<0 失败（超时/序列化错误/网络错误）
     * @note   线程安全；内部通过 callSerialized 投递到 owner event-loop */
    int invoke(const std::string& name, uint32_t iface_id, uint32_t method_id,
               uint32_t idl_hash, const Buffer& req, Buffer& resp, uint32_t timeout_ms = 0);

    /* @brief 单向 RPC 调用（不等待响应）
     * @param[in]  name      服务名称
     * @param[in]  iface_id  接口 ID
     * @param[in]  method_id 方法 ID
     * @param[in]  idl_hash  IDL 哈希
     * @param[in]  req       请求参数
     * @return 0 发送成功，<0 失败
     * @note   无响应确认；适用于日志上报、通知等场景 */
    int invokeOneWay(const std::string& name, uint32_t iface_id, uint32_t method_id,
                     uint32_t idl_hash, const Buffer& req);

    // 话题广播（数据面直连，不经过 SM）

    /* @brief 广播最新状态快照到指定 topic 的所有订阅者
     * @param[in]  topic_id topic ID（由 fnv1a_32(topic_name) 生成）
     * @param[in]  data     完整的最新状态快照
     * @return 0 成功，<0 失败
     * @note   仅在已 publishTopic 后才能广播。每次调用立即发送并更新
     *         缓存、递增样本 seq；若 topic 配置了 period > 0，同时把周期定时器
     *         重置为从本次调用起算 period_ms。周期到期重发同一份缓存，seq 不变。 */
    int broadcast(uint32_t topic_id, const Buffer& data);

    // ============================================================
    // 诊断 — 运行时可观测性
    // ============================================================

    /* @brief 启用对指定服务的诊断监控
     * @param[in]  name 服务名称
     * @return 0 成功，<0 失败 */
    int  enableDiagnostic(const std::string& name);

    /* @brief 禁用对指定服务的诊断监控
     * @param[in]  name 服务名称
     * @return 0 成功，<0 失败 */
    int  disableDiagnostic(const std::string& name);

    /* @brief 设置指定进程的日志级别
     * @param[in]  pid   目标进程 ID
     * @param[in]  level 日志级别
     * @return 0 成功，<0 失败 */
    int  setLogLevelByPid(uint32_t pid, uint32_t level);

    /* @brief 列出所有已连接的运行时实例
     * @param[out] runtimes 运行时信息列表
     * @return 0 成功，<0 失败 */
    int  listRuntimes(std::vector<RuntimeInfo>& runtimes);

    /* @brief 订阅指定进程的诊断事件流
     * @param[in]  pid 目标进程 ID
     * @param[in]  cb  事件回调
     * @return 0 成功，<0 失败 */
    int  watchPid(uint32_t pid, const DiagEventCallback& cb);

    /* @brief 取消对指定进程的诊断事件订阅
     * @param[in]  pid 目标进程 ID
     * @return 0 成功，<0 失败 */
    int  unwatchPid(uint32_t pid);

    /* @brief 获取运行时统计信息
     * @param[out] stats 统计数据结构
     * @return 0 成功，<0 失败 */
    int  getStats(RuntimeStats& stats);

    /* @brief 重置运行时统计信息
     * @return 0 成功，<0 失败 */
    int  resetStats();

    /* @brief 清除本地服务发现缓存 */
    void clearServiceCache();

    /* @brief 关闭所有数据面连接 */
    void closeAllConnections();

    // ============================================================
    // 配置
    // ============================================================

    /* @brief 设置服务注册时的对外通告地址
     * @param[in]  host 通告地址（IP 或域名）
     * @note   跨机部署时，此地址将写入 ServiceInfo 供其他机器直连使用 */
    void setRegisterHost(const std::string& host);

    /* @brief 获取服务注册时的对外通告地址
     * @return 通告地址字符串 */
    std::string getRegisterHost() const;

    /* @brief 设置控制面心跳策略（Runtime → SM）
     * @param[in]  interval_ms 控制面心跳发送间隔；0 使用默认 3000ms
     * @param[in]  timeout_ms  期望的会话判死超时；0 由服务端默认值裁定
     * @note   必须在 init() 之前调用，init() 之后调用会被忽略。
     *         单次调用同时设置 interval 与 timeout，避免只配置一半导致
     *         “发送间隔与判死超时”语义不一致。
     *         服务端按 max(timeout_ms, interval_ms * 3) 裁定，并可配置运维上限；
     *         低功耗运行时可在 init() 前设置分钟/小时级间隔与超时。 */
    void setHeartbeatPolicy(uint32_t interval_ms, uint32_t timeout_ms);

    /* @brief 设置全局默认 RPC 超时
     * @param[in]  ms 超时时间（毫秒） */
    void setDefaultTimeout(uint32_t ms);

    /* @brief 设置共享 RPC 回调 worker 线程数（固定大小，不动态扩容）
     * @param[in]  threads worker 线程数；0 表示保持内联 owner 线程执行（默认）
     * @note   必须在 start() 之前调用；start() 之后调用会被忽略。
     *         线程数 > 0 时，所有本地服务的 onInvoke / onInvokeOneWay 回调进入固定
     *         N 线程共享池执行，owner event-loop 继续处理 I/O、控制面、心跳、timer、
     *         重连与响应发送。
     *         按主流 RPC 语义，RPC 回调完全并发：同一服务、同一方法也可能同时执行，
     *         业务实现者必须自行保证回调线程安全（强约束）。回调内可通过生成 Proxy
     *         同步调用其他服务/方法（如 A.a -> B.a -> A.b）；同步等待占用当前 worker，
     *         嵌套链路需要足够的 worker 数量，同一入口同步循环调用仍禁止。
     *         所有 RPC 回调共享一个全局有界队列；满了返回 ERR_BUSY，不临时创建线程。 */
    void setWorkerThreads(uint32_t threads);

    /* @brief 设置共享 worker 全局等待队列长度（不包含正在执行的任务）
     * @param[in]  waiting_limit 允许排队等待的回调数；默认 DEFAULT_WORKER_QUEUE_LIMIT(64)，
     *                           0 表示不排队（最多同时 N 个任务执行，超出返回 ERR_BUSY）
     * @note   必须在 start() 之前调用；仅影响启用 worker 时的入站 RPC。
     *         全局最多 N + waiting_limit 个在途 RPC 回调；队列满时带响应 RPC 返回
     *         ERR_BUSY，one-way 丢弃并记录日志。 */
    void setWorkerQueueLimit(uint32_t waiting_limit);

    /* @brief 设置服务端 RPC 回复发送的专用超时预算
     * @param[in]  ms 发送超时（毫秒），0 表示仅尝试一次（不等待）
     * @note   该预算独立于 setDefaultTimeout。服务端回复需要同步写回客户端，
     *         使用有界预算避免慢客户端长时间占住 owner event-loop。
     *         默认值为 DEFAULT_REPLY_SEND_TIMEOUT（1000ms）。 */
    void setReplySendTimeout(uint32_t ms);

    /* @brief 覆盖本机标识符 host_id（用于判断同机通信与 SHM 端点派生）
     * @param[in]  host_id 指定的主机/设备标识；空串表示使用平台默认机器标识
     * @note   必须在 init() 之前调用；init() 之后调用不再生效（返回后忽略）。
     *         默认取自 platform::getMachineId()（Linux 为 /etc/machine-id）。
     *         量产镜像可能被克隆导致多板 machine-id 相同，此时应在各设备显式设置
     *         本设备唯一标识（MAC / 芯片 ID / 序列号）——否则多板会被误判为同一
     *         身份而互相顶替，且 SHM 误判为同机（设计决策 D8）。
     *         host_id 写入服务注册信息，并在数据面据其判断同机/跨机传输选择。 */
    void setHostId(const std::string& host_id);

    /* @brief 获取本机标识符（用于判断同机通信）
     * @return 本机标识字符串；未设置时返回平台机器标识 */
    std::string hostId() const;

    /* @brief 设置稳定运行时身份 runtime_id
     * @param[in]  runtime_id 运行时身份（跨进程重启不变）
     * @note   必须在 init() 之前调用。默认值为 `process_name#pid-<seq>`：
     *         保证同机多进程唯一，但进程重启后 pid 变化；若需要“重启后立即
     *         顶替旧会话”（低功耗长超时场景），应显式设置为跨重启稳定的值
     *         （例如启动参数中的实例标识）。控制面/数据面会话均以
     *         (host_id, runtime_id) 作为稳定键。 */
    void setRuntimeId(const std::string& runtime_id);

    /* @brief 获取本运行时稳定身份（默认 process_name#pid-<seq>） */
    std::string runtimeId() const;

private:
    friend class ServiceProxyBase;

    OmniRuntime(const OmniRuntime&);
    OmniRuntime& operator=(const OmniRuntime&);

    // Proxy 生命周期登记/连接（由 ServiceProxyBase 构造/析构与 runtime 内部调用）
    void registerProxy(ServiceProxyBase* proxy);
    void unregisterProxy(ServiceProxyBase* proxy);
    int connectProxy(ServiceProxyBase* proxy);

    class Impl;
    Impl* impl_;
};

} // namespace omnibinder

#endif
