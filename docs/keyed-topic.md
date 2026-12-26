# Keyed Topic（按 key 分槽的 latest-only topic）

OmniBinder 只有一种 topic 状态模型：**每个 topic 都是 `map<key, {version, value}>`**。
没有独立的 `state` 语法或 API，也没有 `$state$` 命名空间。

- 未声明 key 的 topic 使用固定隐式 key `0`，只有一个槽位；
- `topic Name keyed by uint32|uint64 key_name { ... }` 声明多个独立槽位；
- key 是 topic 元数据，不属于值类型 `Name` 的字段和序列化布局；
- 每个 key 独立 latest-only，更新 key 1 不会覆盖 key 2。

## IDL 与生成 API 示例

```idl
topic SensorSnapshot {
    int32 temperature_c;
}

topic GunStatus keyed by uint32 gun_id {
    int32 power_w;
}

service Charger {
    publishes GunStatus period 100;
    publishes SensorSnapshot period 1000;
}
```

C++ 生成接口（省略 RPC 方法）：

```cpp
struct GunStatusUpdate {
    std::uint32_t gun_id;
    std::string publisher_service;
    std::string instance_id;
    uint64_t version;
    bool reset;
    bool snapshot;
    bool snapshot_end;
    bool removed;
    GunStatus value;
};
typedef std::function<void(const GunStatusUpdate&)> GunStatusCallback;

class ChargerStub : public omnibinder::Service {
public:
    int PublishGunStatus(std::uint32_t gun_id, const GunStatus& value);
    int RemoveGunStatus(std::uint32_t gun_id);
    int PublishSensorSnapshot(const SensorSnapshot& value);
    int RemoveSensorSnapshot();                       // 隐式 key 0
};

class ChargerProxy : public omnibinder::ServiceProxyBase {
public:
    void SubscribeGunStatus(const GunStatusCallback& callback);
    void UnsubscribeGunStatus();
    void SubscribeSensorSnapshot(const SensorSnapshotCallback& callback);
    void UnsubscribeSensorSnapshot();
};
```

`onStart()` 自动把 IDL 的 `publishes X period N` 登记为发布 topic，周期由
`declarePublishedTopic()` 交给运行时管理。`PublishX` 序列化后立即发布该 key 的新版本，
`RemoveX` 发布 tombstone；无 key 版本固定使用 key 0。生成的 Proxy 解码统一 topic envelope，
把来源逻辑身份 `(publisher_service, instance_id)` 与 reset/snapshot/snapshot_end/removed、
value 一起交给回调，并按来源内 per-key version 过滤旧帧/重复 delta。
`reset`、`snapshot_end` 和 `removed` 时不要读取 `value`。

C 生成接口语义相同：每个 topic 生成 `<pkg>_<Topic>Update`、`<pkg>_<Topic>_update_cb`，
prefix 为 `<pkg>_<Service>`，提供 `_publish_<topic>`、`_remove_<topic>` 以及
Proxy 上的 `_proxy_subscribe_<topic>` / `_proxy_unsubscribe_<topic>`。

## 核心语义

- **发布更新**：`publishTopicKey(topic, hash, key, value)` 更新该 key，per-key version 递增，
  立即向当前订阅者发送单 key delta；不重置 period 定时器。
- **删除 key**：`removeTopicKey(topic, key)` 删除存在的 key，version 递增并发送
  `TOPIC_FLAG_REMOVED` 帧；key 不存在时返回成功且不发送任何帧。
- **订阅快照**：新订阅、重绑定、重连后，publisher 依次发送：
  `RESET|SNAPSHOT` -> 当前每个 key 的 `SNAPSHOT`（保持各 key 原 version）-> `SNAPSHOT_END`。
  当前 key 表为空时也发送 reset + snapshot_end。
- **周期快照**：`period > 0` 时定时器按固定周期发送完整 key 表的权威快照，每个 key
  保持原 version；输入更新不会重置周期定时器。空表也发送 reset + snapshot_end。
- **版本**：version 在来源 epoch 内按 key 单调递增；reset 的 version 为 0，snapshot_end
  不携带业务 version。生成 Proxy 对普通 delta/removed 按来源内 per-key version 去重；
  reset 只清空该来源的版本基线，随后快照条目用于重建当前表（`snapshot=true`，即使 version
  未变化也会交付，不应计为新业务 delta）。低层回调直接暴露全部标志和 version。
- **来源隔离**：来源逻辑身份 = `(publisher_service, instance_id)`；`host_id` 只是端点元数据，
  不参与来源键、去重或 reset 分组。多 publisher 实例各自维护 key 表和版本，不跨来源合并；
  `TopicSubscriptionSelector` 支持服务级或实例级订阅。
- **无 ack / 无历史 / 无持久化**：丢失更新或删除由下一轮周期快照修复；`period = 0`
  时只在订阅时发一次初始快照，之后是 best-effort latest-only。需要逐条可靠处理的变化
  属于后续独立的 event QoS1 范围。

## 低层 C++ API

```cpp
enum TopicFlag : uint8_t {
    TOPIC_FLAG_REMOVED      = 1,
    TOPIC_FLAG_SNAPSHOT     = 2,
    TOPIC_FLAG_RESET        = 4,
    TOPIC_FLAG_SNAPSHOT_END = 8
};

struct TopicKeyedUpdate {
    std::string publisher_service;
    std::string host_id;
    std::string instance_id;
    uint32_t topic_id;
    uint64_t epoch;
    uint64_t key;
    uint64_t version;
    bool removed, snapshot, reset, snapshot_end;
};
typedef std::function<void(const TopicKeyedUpdate& update, const Buffer& value)>
    TopicKeyedCallback;

int publishTopicKey(const std::string& topic_name, uint32_t idl_hash,
                    uint64_t key, const Buffer& value);
int removeTopicKey(const std::string& topic_name, uint64_t key);
int subscribeTopicKey(const std::string& topic_name, uint32_t expected_idl_hash,
                      const TopicKeyedCallback& on_update,
                      const TopicErrorCallback& on_error);
int subscribeTopicKey(const TopicSubscriptionSelector& selector,
                      const std::string& topic_name, uint32_t expected_idl_hash,
                      const TopicKeyedCallback& on_update,
                      const TopicErrorCallback& on_error);
int unsubscribeTopicKey(const std::string& topic_name);
int unsubscribeTopicKey(const TopicSubscriptionSelector& selector,
                        const std::string& topic_name);
```

`publishTopicKey` 首次调用自动向 ServiceManager 声明 topic；正常服务端路径由生成的
`onStart()` 调用 `declarePublishedTopic()`。发布统一使用 `publishTopicKey`，不再提供公开
`broadcast(topic_id, data)` 兼容入口。

## 低层 C API

```c
#define OMNI_TOPIC_FLAG_REMOVED      1
#define OMNI_TOPIC_FLAG_SNAPSHOT     2
#define OMNI_TOPIC_FLAG_RESET        4
#define OMNI_TOPIC_FLAG_SNAPSHOT_END 8

typedef void (*omni_topic_keyed_callback_t)(
    uint32_t topic_id, const char* publisher_service,
    const char* host_id, const char* instance_id,
    uint64_t epoch, uint64_t key, uint64_t version, int flags,
    const omni_buffer_t* value, void* user_data);

int omni_runtime_publish_topic_key(omni_runtime_t* rt, const char* topic_name,
        uint32_t idl_hash, uint64_t key, const omni_buffer_t* value);
int omni_runtime_remove_topic_key(omni_runtime_t* rt, const char* topic_name,
        uint64_t key);
int omni_runtime_subscribe_topic_key(omni_runtime_t* rt, const char* topic_name,
        uint32_t expected_idl_hash, omni_topic_keyed_callback_t callback,
        void* user_data);
int omni_runtime_unsubscribe_topic_key(omni_runtime_t* rt, const char* topic_name);
```

`*_for_service` 变体使用 service 级选择器（生成 C Proxy 使用它来区分来源服务）。

## 线与运行时

数据面复用现有 `MSG_BROADCAST` 帧与 topic 订阅关系；帧 payload 是 topic envelope
（多字节小端）：

```text
flags:       uint8_t
epoch:       uint64_t
key:         uint64_t
version:     uint64_t
value_size:  uint32_t
value:       uint8_t[value_size]
```

topic hash 包含 `unkeyed` 或 `keyed + key 类型`，不含 key 参数名，因此 unkeyed、
uint32-keyed、uint64-keyed 三类 topic 的 IDL hash 不混用。每个 topic 在 publisher
内只保存一份 key 值表；周期 timer、epoch、帧 seq 与 per-key version 都由 topic 级
状态统一管理。运行时只认识 key：无 key topic 由生成代码固定传 0。

## 限制

- key 类型 v1 只支持 `uint32` / `uint64`，不支持 string/composite key；
- 无自动 key 数量/字节配额、TTL 或淘汰策略，发布应用需自行调用 `RemoveX`；
- 每次 publish/remove 只保证一个 key，不提供跨 key 原子更新；
- snapshot 多帧不构成跨帧原子事务；应用应等 `snapshot_end` 后再把表视为完整快照；
- 大 key 表的周期全量快照流量约为 `当前 key 表总大小 / period`，应合理设置 period 或拆分 topic；
- 不持久化、不历史回放、不自动 ack；publisher 重启后从空表 / 新 epoch 开始。
