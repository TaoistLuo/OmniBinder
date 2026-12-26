# OmniBinder 通信协议规范

## 1. 概述

OmniBinder 使用自定义的二进制协议进行通信，所有通信（控制通道和数据通道）都使用统一的消息帧格式。

## 2. 消息帧格式

所有消息都遵循以下帧格式：

```
 0                   1                   2                   3
 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1 2 3 4 5 6 7 8 9 0 1
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                         Magic (0x42494E44)                    |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|            Version            |             Type              |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                        Sequence Number                        |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                        Payload Length                         |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                                                               |
|                         Payload Data                          |
|                            (变长)                              |
|                                                               |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
|                         CRC32C (4 bytes)                      |
+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
```

### 2.1 字段说明

| 字段 | 大小 | 说明 |
|------|------|------|
| Magic | 4 bytes | 固定值 `0x42494E44`（ASCII "BIND"），用于帧同步 |
| Version | 2 bytes | 协议版本号，当前为 `0x0002` |
| Type | 2 bytes | 消息类型，见下文 |
| Sequence | 4 bytes | 序列号，用于请求/响应匹配。客户端请求从小整数递增；SM 主动消息（服务状态通知/发布者通知/诊断控制）从 `0x40000000` 起独立分配，避免与客户端等待序列碰撞 |
| Length | 4 bytes | Payload 长度（字节数） |
| Payload | N bytes | 消息体，根据 Type 不同有不同结构 |
| CRC32C | 4 bytes | 帧尾校验值，覆盖 Magic 到 Payload 的全部字节，小端序 |

**字节序**：所有多字节字段使用**小端序（Little Endian）**

**整帧长度限制**：`MESSAGE_HEADER_SIZE + length + MESSAGE_CRC_SIZE <= MAX_MESSAGE_SIZE`（16MB）。

### 2.2 消息头 C++ 定义

```cpp
namespace omnibinder {

const uint32_t OMNI_MAGIC = 0x42494E44;  // "BIND"
const uint16_t OMNI_VERSION = 0x0002;

#pragma pack(push, 1)
struct MessageHeader {
    uint32_t magic;      // OMNI_MAGIC
    uint16_t version;    // OMNI_VERSION
    uint16_t type;       // MessageType
    uint32_t sequence;   // 序列号
    uint32_t length;     // payload 长度
};
#pragma pack(pop)

const size_t MESSAGE_HEADER_SIZE = 16;
const size_t MESSAGE_CRC_SIZE = 4;   // 帧尾 CRC32C

} // namespace omnibinder
```

### 2.3 帧尾 CRC32C 校验

- 所有消息帧（控制面注册/发现/心跳/watch/诊断、数据面 RPC/会话心跳/广播等，不区分类型）统一携带 4 字节帧尾 CRC32C（Castagnoli）。
- CRC 覆盖从 `Magic` 到 `Payload` 最后一个字节的全部内容（包含头部 `version/type/sequence/length` 以及 payload），尾部 CRC 自身不参与计算。
- 接收端顺序：帧头合法性校验 → 收齐整帧 → CRC 校验 → 解析 payload → 业务分发。
- CRC 不匹配的帧直接丢弃并记录日志，不进入反序列化、不更新任何广播 `epoch/seq` 状态、不触发回调；流式传输下若帧边界仍可信可跳过坏帧继续读取下一帧，头部损坏无法确认帧边界时断开连接重连。
- CRC 只用于发现偶然的数据错乱（位翻转、共享内存读写异常等），不提供加密或身份认证。

## 3. 消息类型定义

### 3.1 控制通道消息（ServiceManager <-> 服务）

| Type 值 | 名称 | 方向 | 说明 |
|---------|------|------|------|
| 0x0001 | MSG_REGISTER | Service -> SM | 服务注册请求 |
| 0x0002 | MSG_REGISTER_REPLY | SM -> Service | 服务注册响应 |
| 0x0003 | MSG_UNREGISTER | Service -> SM | 服务注销请求 |
| 0x0004 | MSG_UNREGISTER_REPLY | SM -> Service | 服务注销响应 |
| 0x0005 | MSG_HEARTBEAT | Client -> Service | 数据面心跳（payload: incarnation_id） |
| 0x0006 | MSG_HEARTBEAT_ACK | Service -> Client | 数据面心跳响应（payload: service incarnation） |
| 0x0007 | MSG_CONTROL_HEARTBEAT | Runtime -> SM | 控制面运行时级心跳（payload: incarnation_id） |
| 0x0008 | MSG_CONTROL_HEARTBEAT_ACK | SM -> Runtime | 控制面心跳响应（payload: SM incarnation） |
| 0x0010 | MSG_LOOKUP | Service -> SM | 查询服务请求 |
| 0x0011 | MSG_LOOKUP_REPLY | SM -> Service | 查询服务响应 |
| 0x0012 | MSG_LIST_SERVICES | Service -> SM | 列出所有服务请求 |
| 0x0013 | MSG_LIST_SERVICES_REPLY | SM -> Service | 列出所有服务响应 |
| 0x0014 | MSG_QUERY_INTERFACES | Service -> SM | 查询服务接口请求 |
| 0x0015 | MSG_QUERY_INTERFACES_REPLY | SM -> Service | 查询服务接口响应 |
| 0x0016 | MSG_LIST_INSTANCES | Service -> SM | 按服务名列出全部实例请求 |
| 0x0017 | MSG_LIST_INSTANCES_REPLY | SM -> Service | 按服务名列出全部实例响应 |
| 0x0027 | MSG_SUBSCRIBE_SERVICE_WATCH | Service -> SM | 订阅服务实例上下线状态 |
| 0x0028 | MSG_SUBSCRIBE_SERVICE_WATCH_REPLY | SM -> Service | 状态订阅响应 |
| 0x0029 | MSG_UNSUBSCRIBE_SERVICE_WATCH | Service -> SM | 取消状态订阅 |
| 0x002A | MSG_SERVICE_WATCH_NOTIFY | SM -> Service | 服务实例上线/离线通知 |
| 0x0030 | MSG_PUBLISH_TOPIC | Service -> SM | 声明发布话题 |
| 0x0031 | MSG_PUBLISH_TOPIC_REPLY | SM -> Service | 声明响应 |
| 0x0032 | MSG_SUBSCRIBE_TOPIC | Service -> SM | 订阅话题 |
| 0x0033 | MSG_SUBSCRIBE_TOPIC_REPLY | SM -> Service | 订阅响应 |
| 0x0034 | MSG_TOPIC_PUBLISHER_NOTIFY | SM -> Service | 通知订阅者发布者地址 |
| 0x0035 | MSG_UNPUBLISH_TOPIC | Service -> SM | 取消发布话题 |
| 0x0036 | MSG_UNSUBSCRIBE_TOPIC | Service -> SM | 取消订阅话题 |
| 0x0037 | MSG_QUERY_PUBLISHED_TOPICS | Service -> SM | 查询某服务已发布的话题列表 |
| 0x0038 | MSG_QUERY_PUBLISHED_TOPICS_REPLY | SM -> Service | 查询响应（found + topic 列表） |
| 0x0040 | MSG_RUNTIME_HELLO | Runtime -> SM | 控制面会话协商：PID / runtime_id / incarnation / interval / timeout / 诊断能力 |
| 0x0041 | MSG_RUNTIME_HELLO_REPLY | SM -> Runtime | 控制面会话协商响应（SessionHelloAck） |
| 0x0042 | MSG_DIAG_SET_LOG_LEVEL | CLI/SM -> Runtime | 按 PID 设置 runtime 日志级别 |
| 0x0043 | MSG_DIAG_SET_LOG_LEVEL_REPLY | Runtime/SM -> CLI | 设置日志级别响应 |
| 0x0044 | MSG_DIAG_WATCH_START | CLI/SM -> Runtime | 启动指定 PID 的诊断 watch |
| 0x0045 | MSG_DIAG_WATCH_START_REPLY | Runtime/SM -> CLI | watch start 响应 |
| 0x0046 | MSG_DIAG_WATCH_STOP | CLI/SM -> Runtime | 停止指定 PID 的诊断 watch |
| 0x0047 | MSG_DIAG_WATCH_STOP_REPLY | Runtime/SM -> CLI | watch stop 响应 |
| 0x0049 | MSG_RUNTIME_LIST | CLI -> SM | 列出在线 runtime |
| 0x004A | MSG_RUNTIME_LIST_REPLY | SM -> CLI | 在线 runtime 列表响应 |

### 3.2 数据通道消息（服务 <-> 服务）

| Type 值 | 名称 | 方向 | 说明 |
|---------|------|------|------|
| 0x0100 | MSG_INVOKE | Client -> Server | 接口调用请求 |
| 0x0101 | MSG_INVOKE_REPLY | Server -> Client | 接口调用响应 |
| 0x0102 | MSG_INVOKE_ONEWAY | Client -> Server | 单向调用（服务端不发送回复） |
| 0x0110 | MSG_BROADCAST | Publisher -> Subscriber | 广播消息 |
| 0x0111 | MSG_SUBSCRIBE_BROADCAST | Subscriber -> Publisher | 订阅者直连发布者后发送，携带 topic_id 与 topic_name |
| 0x0112 | MSG_SESSION_HELLO | Client -> Service | 数据面会话协商（连接第一帧） |
| 0x0113 | MSG_SESSION_HELLO_ACK | Service -> Client | 数据面会话协商响应（裁定后的 interval/timeout） |

### 3.3 C++ 枚举定义

```cpp
namespace omnibinder {

enum class MessageType : uint16_t {
    // 控制通道 - 注册/注销
    MSG_REGISTER              = 0x0001,
    MSG_REGISTER_REPLY        = 0x0002,
    MSG_UNREGISTER            = 0x0003,
    MSG_UNREGISTER_REPLY      = 0x0004,
    MSG_HEARTBEAT             = 0x0005,
    MSG_HEARTBEAT_ACK         = 0x0006,
    MSG_CONTROL_HEARTBEAT     = 0x0007,
    MSG_CONTROL_HEARTBEAT_ACK = 0x0008,

    // 控制通道 - 服务发现
    MSG_LOOKUP                = 0x0010,
    MSG_LOOKUP_REPLY          = 0x0011,
    MSG_LIST_SERVICES         = 0x0012,
    MSG_LIST_SERVICES_REPLY   = 0x0013,
    MSG_QUERY_INTERFACES      = 0x0014,
    MSG_QUERY_INTERFACES_REPLY= 0x0015,
    MSG_LIST_INSTANCES        = 0x0016,
    MSG_LIST_INSTANCES_REPLY  = 0x0017,

    // 控制通道 - 服务实例状态 watch
    MSG_SUBSCRIBE_SERVICE_WATCH       = 0x0027,
    MSG_SUBSCRIBE_SERVICE_WATCH_REPLY = 0x0028,
    MSG_UNSUBSCRIBE_SERVICE_WATCH     = 0x0029,
    MSG_SERVICE_WATCH_NOTIFY          = 0x002A,

    // 控制通道 - 话题
    MSG_PUBLISH_TOPIC         = 0x0030,
    MSG_PUBLISH_TOPIC_REPLY   = 0x0031,
    MSG_SUBSCRIBE_TOPIC       = 0x0032,
    MSG_SUBSCRIBE_TOPIC_REPLY = 0x0033,
    MSG_TOPIC_PUBLISHER_NOTIFY= 0x0034,
    MSG_UNPUBLISH_TOPIC       = 0x0035,
    MSG_UNSUBSCRIBE_TOPIC     = 0x0036,
    MSG_QUERY_PUBLISHED_TOPICS = 0x0037,
    MSG_QUERY_PUBLISHED_TOPICS_REPLY = 0x0038,

    // 控制通道 - 运行时诊断
    MSG_RUNTIME_HELLO         = 0x0040,
    MSG_RUNTIME_HELLO_REPLY   = 0x0041,
    MSG_DIAG_SET_LOG_LEVEL    = 0x0042,
    MSG_DIAG_SET_LOG_LEVEL_REPLY = 0x0043,
    MSG_DIAG_WATCH_START      = 0x0044,
    MSG_DIAG_WATCH_START_REPLY = 0x0045,
    MSG_DIAG_WATCH_STOP       = 0x0046,
    MSG_DIAG_WATCH_STOP_REPLY = 0x0047,
    MSG_RUNTIME_LIST          = 0x0049,
    MSG_RUNTIME_LIST_REPLY    = 0x004A,

    // 数据通道 - 接口调用
    MSG_INVOKE                = 0x0100,
    MSG_INVOKE_REPLY          = 0x0101,
    MSG_INVOKE_ONEWAY         = 0x0102,  // 单向调用，服务端不发送回复

    // 数据通道 - 广播
    MSG_BROADCAST             = 0x0110,
    MSG_SUBSCRIBE_BROADCAST   = 0x0111,  // 订阅者直连发布者后发送
    MSG_SESSION_HELLO         = 0x0112,  // 数据面会话协商（连接第一帧）
    MSG_SESSION_HELLO_ACK     = 0x0113,  // 数据面会话协商响应
};

} // namespace omnibinder
```

## 4. Payload 结构定义

### 4.1 服务注册（MSG_REGISTER）

服务初始化时创建 TCP 监听和 SHM UDS listener，然后将可发现信息注册到 SM。当前 SHM 是 per-client 独立 ring 模型，`ServiceInfo` 中不再携带固定 `shm_name`，而是携带服务级 SHM ring 容量配置。

```
+------------------+------------------+------------------+
| service_name_len | service_name     | host_len         |
| (4 bytes)        | (N bytes)        | (4 bytes)        |
+------------------+------------------+------------------+
| host             | port             | host_id_len      |
| (N bytes)        | (2 bytes)        | (4 bytes)        |
+------------------+------------------+------------------+
| host_id          | instance_id_len  | instance_id      |
| (N bytes)        | (4 bytes)        | (N bytes)        |
+------------------+------------------+------------------+
| req_ring_cap     | resp_ring_cap    | interface_count  |
| (4 bytes)        | (4 bytes)        | (2 bytes)        |
+------------------+------------------+------------------+
| interfaces...    |
| (变长)            |
+------------------+------------------+------------------+

instance_id: 逻辑实例标识，由服务显式声明（Service::setInstanceId）。空串表示该服务的
          默认实例。集群内逻辑实例身份 = (service_name, instance_id)；host_id 只是当前
          部署位置元数据，不参与逻辑身份。instance_id 由业务保证集群内唯一。
          同机同名不同 instance_id 的服务是合法多实例，各自注册并派生不同的 SHM 名称与
          UDS 握手路径（host_id 与 instance_id 共同参与 SHM 名哈希派生，见 6.5 节）。
          host_id / instance_id 长度不得超过 MAX_SERVICE_NAME_LENGTH，否则注册被拒。

req_ring_cap / resp_ring_cap: 服务建议的每客户端 SHM request/response ring 容量。
          客户端同机连接时会创建自己的 SHM，并通过服务端 UDS listener 交换名称和 eventfd。

> **同逻辑身份重复注册（顶替/迁移）边界**：相同 `(service_name, instance_id)` 再次注册视为
> 后来者顶替；即使 host_id 不同也按实例迁移处理，SM 保留原 handle、刷新 ServiceInfo 与
> 控制 fd，并关闭被顶替的旧控制连接。若被顶替的是**仍存活的**进程，其 runtime 会自动重连
> 并重新注册，于是两个活实例可能互相顶替、反复 ping-pong（takeover churn）。这是**已接受
> 的边界行为**，不是缺陷：正确用法是同一服务名下各实例的 `instance_id` 集群内唯一。

interfaces 数组中每个元素:
+------------------+------------------+------------------+
| interface_id     | name_len         | name             |
| (4 bytes)        | (4 bytes)        | (N bytes)        |
+------------------+------------------+------------------+
| method_count     | methods...       |
| (2 bytes)        | (变长)            |
+------------------+------------------+

methods 数组中每个元素:
+------------------+------------------+------------------+
| method_id        | name_len         | name             |
| (4 bytes)        | (4 bytes)        | (N bytes)        |
+------------------+------------------+------------------+
| param_type_len   | param_type       | return_type_len  |
| (4 bytes)        | (N bytes)        | (4 bytes)        |
+------------------+------------------+------------------+
| return_type      | idl_hash         |
| (N bytes)        | (4 bytes)        |
+------------------+------------------+
```

### 4.2 服务注册响应（MSG_REGISTER_REPLY）

```
+------------------+
| service_handle   |
| (4 bytes)        |
+------------------+

service_handle:
  非零值 = 成功，返回服务句柄
  0 (INVALID_HANDLE) = 失败
```

### 4.3 控制面心跳（MSG_CONTROL_HEARTBEAT）

控制面心跳是**运行时级**的：每个 runtime 只发一条，覆盖该 runtime 下全部服务、
topic/death 订阅与诊断状态。payload 为发送方本次启动代际：

```
+------------------+
| incarnation_id   |
| (4 bytes)        |
+------------------+
```

SM 收到后按控制连接 fd 续期该会话的 deadline；不再按服务名逐条发送，也不再用
`(fd, service_name)` 解析心跳归属。会话超时后 `closeClient(fd)` 统一注销该
runtime 的所有服务、订阅与诊断状态，并逐实例下发离线状态通知。

### 4.4 控制面心跳响应（MSG_CONTROL_HEARTBEAT_ACK）

payload 为 SM 自身代际，供 runtime 识别 SM 重启：

```
+------------------+
| sm_incarnation_id|
| (4 bytes)        |
+------------------+
```

### 4.3.1 数据面会话协商（MSG_SESSION_HELLO / MSG_SESSION_HELLO_ACK）

每条数据面直连建立后，客户端必须发送 `MSG_SESSION_HELLO` 作为第一帧：

```
version | runtime_id | incarnation_id | heartbeat_interval_ms |
requested_timeout_ms | capabilities | host_id | process_name | pid
```

服务端按 `effective_timeout = max(requested, interval * HEARTBEAT_MISSED_FACTOR)`
裁定，并在 `MSG_SESSION_HELLO_ACK` 中返回：

```
version | status | accepted_interval_ms | effective_timeout_ms | service_incarnation_id
```

数据面心跳随后使用 `MSG_HEARTBEAT` / `MSG_HEARTBEAT_ACK`，payload 仅为发送方
`incarnation_id`。服务端按 client session 的 deadline 判死；同 `(host_id, runtime_id)`
的新代际会话可立即顶替旧会话（同代际的多条连接允许并存）。

### 4.5 服务查询（MSG_LOOKUP）

```
+------------------+------------------+
| service_name_len | service_name     |
| (4 bytes)        | (N bytes)        |
+------------------+------------------+
```

### 4.6 服务查询响应（MSG_LOOKUP_REPLY）

客户端通过此响应获取目标服务的完整信息，包括 host_id 与 SHM ring 容量配置，从而判断是否优先尝试共享内存通信。

```
+------------------+----------------------------------------------+
| found            | [if found: serialized ServiceInfo]           |
| (1 byte bool)    | (使用与 MSG_REGISTER 相同的序列化格式)          |
+------------------+----------------------------------------------+

found:
  1 = 找到服务，后续为完整的 ServiceInfo 序列化数据
      （格式与 MSG_REGISTER payload 相同：service_name, host,
       port, host_id, instance_id, shm_config, interfaces[]）
  0 = 服务不存在，无后续数据

客户端判断逻辑：
  if (本机 host_id == 响应中的 host_id):
      创建 per-client SHM
      通过服务端 UDS 握手路径（/tmp/omni_<fnv1a_32(server_shm_name) 的十六进制>.sock）交换 SHM 名称和 eventfd
      其中 server_shm_name 由 (service_name, host_id, instance_id) 共同派生（见 6.5 节）
      若 SHM 握手失败，则 fallback TCP
  else:
      使用 TCP 连接（host:port）
```

### 4.7 列出所有服务（MSG_LIST_SERVICES）

```
（无 payload）
```

### 4.8 列出所有服务响应（MSG_LIST_SERVICES_REPLY）

```
+------------------+------------------+
| service_count    | services...      |
| (4 bytes uint32) | (变长)            |
+------------------+------------------+

services 数组中每个元素为完整的 serialized ServiceInfo，
格式与 MSG_REGISTER payload 相同（service_name, host, port,
host_id, instance_id, shm_config, interfaces[]）。同名多实例会返回多个元素。
```

### 4.8.1 按名列出全部实例（MSG_LIST_INSTANCES）

```
+------------------+------------------+
| service_name_len | service_name     |
| (4 bytes)        | (N bytes)        |
+------------------+------------------+
```

请求 payload 与 MSG_LOOKUP 相同，但语义为"列出该名称下的全部实例"，
而非只取确定性的第一个实例。

### 4.8.2 按名列出全部实例响应（MSG_LIST_INSTANCES_REPLY）

```
+------------------+------------------+------------------------------+
| found            | instance_count   | [if found: serialized         |
| (1 byte bool)    | (4 bytes uint32) |  ServiceInfo × instance_count]|
+------------------+------------------+------------------------------+
```

found:
  1 = 找到该名称下的至少一个实例，随后为 instance_count 个完整的
      serialized ServiceInfo（格式与 MSG_REGISTER payload 相同：
      service_name, host, port, host_id, instance_id, shm_config, interfaces[]）
      同名多实例会逐项返回，顺序为 SM 注册表逻辑实例键 (instance_id) 字典序；
      host_id 仅作为 endpoint 元数据返回
  0 = 该名称下无任何实例，instance_count 为 0

客户端解析规则：
  found == 0 → 返回 ERR_SERVICE_NOT_FOUND
  found == 1 → 读取 instance_count，逐项反序列化；instance_count 与剩余字节
               不匹配或任一 ServiceInfo 反序列化失败 → ERR_DESERIALIZE

### 4.9 订阅服务实例状态（Watch）

一次订阅请求携带 watch_id、filter 数量以及每个 filter：

```
+------------------+------------------+
| watch_id (8)     | filter_count (4) |
+------------------+------------------+
| service_name_len | service_name     |
| host_id_len      | host_id          |
| instance_id_len  | instance_id      |
... 重复 filter_count 次
```

`service_name` 必填；`instance_id` 为空表示该服务下全部逻辑实例。`host_id` 字段为兼容
保留，不参与逻辑匹配。filter 之间按 (service_name, instance_id) 判断重叠，不允许重叠，
否则 SM 整组拒绝并记录日志。

订阅应答复用 `MSG_SUBSCRIBE_SERVICE_WATCH_REPLY`（bool）。订阅成功后，SM 立即补发当前状态：

- 当前有匹配在线实例：每个实例发送一次 `online=true`
- 当前没有匹配实例：发送一次 `online=false`，identity 使用该 filter 的字段

### 4.10 服务实例状态通知（MSG_SERVICE_WATCH_NOTIFY）

```
+------------------+------------------+------------------+------------------+
| watch_id (8)     | name_len         | name             | host_id_len      |
+------------------+------------------+------------------+------------------+
| host_id          | instance_id_len  | instance_id      | online (1)       |
+------------------+------------------+------------------+------------------+
```

| 场景 | online |
|------|--------|
| 新实例注册 | 1 |
| 实例注销 / 崩溃 / 心跳超时 | 0 |
| 同逻辑身份迁移/takeover 且 fd/端点变化 | 先 0 后 1（旧 host 的 offline + 新 host 的 online） |

name-only watch 会收到该名称下每个逻辑实例的每次上下线事件；不做名字级聚合。
客户端解析失败时丢弃并记录告警，不进入回调分发。

### 4.11 声明发布话题（MSG_PUBLISH_TOPIC）

```
+------------------+------------------+------------------------------+------------------+
| topic_name_len   | topic_name       | serialized publisher ServiceInfo | idl_hash     |
| (4 bytes)        | (N bytes)        | (变长，格式同 MSG_REGISTER)       | (4 bytes, 可选)  |
+------------------+------------------+------------------------------+------------------+
```

话题身份为 **(发布者服务名, 主题名)**：不同服务可使用同名主题而互不影响；同一服务的
同名主题允许存在多个发布者逻辑实例，由 `ServiceInfo.instance_id` 区分；`host_id` 只是
当前 endpoint 元数据。相同逻辑发布者实例重复声明为幂等更新，换 host 时覆盖旧 endpoint。

idl_hash 为发布者声明的 topic IDL 哈希（0 表示未声明）；订阅者声明了期望哈希时，
SM 会将该哈希经 MSG_SUBSCRIBE_TOPIC_REPLY / MSG_TOPIC_PUBLISHER_NOTIFY 转发给订阅者用于校验。
发送端始终写该字段；SM 读取时该字段缺省视为 0。

### 4.12 订阅话题（MSG_SUBSCRIBE_TOPIC / MSG_UNSUBSCRIBE_TOPIC）

```
+------------------+------------------+-----------+------------------+------------------+------------------+
| topic_name_len   | topic_name       | mode      | publisher_service| host_id          | instance_id      |
| (4 bytes)        | (N bytes)        | (1 byte)  | [mode>=1, 变长]   | [mode==2, 变长]   | [mode==2, 变长]   |
+------------------+------------------+-----------+------------------+------------------+------------------+
```

`mode` 为订阅粒度选择器：

| mode | 语义 | 附加字段 |
|------|------|----------|
| 0 | 仅按主题名（不限定发布者服务，匹配任意服务发布的该主题） | 无 |
| 1 | 服务级：匹配 `(publisher_service, topic_name)` 的全部发布者实例 | `publisher_service` |
| 2 | 实例级：在服务级基础上再匹配 `instance_id` 的单个逻辑发布者实例 | `publisher_service` + `instance_id`；`host_id` 字段兼容保留但不参与匹配 |

send 端始终写 `mode`；SM 读取时若 payload 仅含 `topic_name`（无尾随字节），按 mode 0 处理。
取消订阅使用相同 payload 格式，按选择器精确摘除；由 fd 断开
触发的批量清理不受影响。

订阅响应（MSG_SUBSCRIBE_TOPIC_REPLY）:

```
+------------------+------------------+
| accepted          | idl_hash         |
| (1 byte bool)     | (4 bytes, 成功时存在) |
+------------------+------------------+
```

idl_hash 为匹配选择器的首个发布者声明的哈希；无匹配发布者时为 0。订阅者期望哈希非 0 时：
- 发布者已上线：订阅请求直接返回 `ERR_IDL_MISMATCH`，不建立数据面连接；
- 发布者尚未上线：订阅成功，待 MSG_TOPIC_PUBLISHER_NOTIFY 到达时校验，
  不匹配则通过 on_err 回调上报 `ERR_IDL_MISMATCH` 并摘除该选择器对应的订阅。

订阅确认后，SM 会立即为所有匹配选择器的在线发布者实例各发送一条
MSG_TOPIC_PUBLISHER_NOTIFY；此后新发布者实例上线时，仅向选择器匹配的订阅者下发。

### 4.13 话题发布者通知（MSG_TOPIC_PUBLISHER_NOTIFY）

```
+------------------+------------------+------------------------------+------------------+
| topic_name_len   | topic_name       | serialized publisher ServiceInfo | idl_hash     |
| (4 bytes)        | (N bytes)        | (变长，格式同 MSG_REGISTER)       | (4 bytes, 可选)  |
+------------------+------------------+------------------------------+------------------+
```

ServiceInfo 中的 `name` / `instance_id` 标识逻辑发布者实例，`host_id` / host / port 描述
当前 endpoint：订阅者按逻辑选择器过滤并按逻辑连接键建立/复用数据面连接；收到广播时以
来源身份回填消息来源。发布者迁移 host 时同一逻辑连接会按新 endpoint 重建。

idl_hash 为发布者声明的 topic IDL 哈希（0 表示未声明）。订阅者持有非 0 期望哈希时，
两者不一致则不上报数据、不建立连接，并经 on_err 上报 `ERR_IDL_MISMATCH`。

### 4.13.1 查询已发布话题（MSG_QUERY_PUBLISHED_TOPICS / _REPLY）

请求 payload：

```
+--------------------+------------------+
| service_name_len   | service_name     |
| (4 bytes)          | (N bytes)        |
+--------------------+------------------+
```

响应 payload：

```
+-----------+---------------+----------------+-------------------+
| found     | topic_count   | topic_1_len    | topic_1 ...       |
| (1 byte)  | (4 bytes)     | (4 bytes)      | (变长)            |
+-----------+---------------+----------------+-------------------+
| topic_count 个 topic 依次排列；found = false 时仅 1 字节，无后续字段 |
+-----------------------------------------------------------------+
```

### 4.14 接口调用（MSG_INVOKE）

```
+------------------+------------------+------------------+
| interface_id     | idl_hash         | method_id        |
| (4 bytes)        | (4 bytes)        | (4 bytes)        |
+------------------+------------------+------------------+
| payload_len      | payload          |
| (4 bytes)        | (N bytes)        |
+------------------+------------------+------------------+

interface_id: 接口的唯一标识（由 IDL 编译器生成的哈希值）
idl_hash:     方法签名、参数类型和返回类型的递归哈希，用于 IDL 兼容性校验
method_id:    方法的唯一标识（由 IDL 编译器生成的哈希值）
payload:      方法参数的序列化数据
```

### 4.15 接口调用响应（MSG_INVOKE_REPLY）

```
+------------------+------------------+------------------+
| status           | payload_len      | payload          |
| (4 bytes)        | (4 bytes)        | (N bytes)        |
+------------------+------------------+------------------+

status:
  0 = 成功
  负值 = 错误码（见 error.h）

当前语义补充：

- `ERR_INTERFACE_NOT_FOUND`：接口不存在
- `ERR_METHOD_NOT_FOUND`：方法不存在
- `ERR_DESERIALIZE`：参数反序列化失败
- `ERR_SERIALIZE`：请求/响应序列化失败
- `ERR_INVOKE_FAILED`：调用失败或内部执行错误
- `ERR_IDL_MISMATCH`：IDL 哈希不匹配

RPC 侧严格 IDL 校验规则（MSG_INVOKE 的 `idl_hash` 字段）：

- 客户端 `idl_hash != 0` 时，服务端注册的方法哈希必须存在且与之相等；
  服务端未声明（0）、方法不存在或哈希不等，一律返回 `ERR_IDL_MISMATCH`（无论 TCP/SHM）。
- 客户端 `idl_hash == 0`（如 omni-cli hex 模式等无法提供哈希的调用方）跳过校验，
  作为受控的“未知哈希”逃生口。

`MSG_INVOKE_REPLY` 的 `status` 字段是当前运行时显式错误传播的正式协议出口，不再依赖内部 side-channel。
```

### 4.16 广播消息（MSG_BROADCAST）

`MSG_BROADCAST` 承载统一 keyed topic envelope（无 key topic 也使用，key 固定 0）：

```
+---------+---------+---------+----------+-----------------------------+
| topic_id| epoch   | seq     | data_len | payload                     |
| 4 bytes | 8 bytes | 8 bytes | 4 bytes  | data_len bytes              |
+---------+---------+---------+----------+-----------------------------+
```

- `topic_id`：topic 唯一标识（`fnv1a_32(topic_name)`）
- `epoch`：发布者本次发布激活代际，发布激活/重启时变化；订阅端看到 epoch 变化重置该来源的帧 seq 基线
- `seq`：topic 帧序列号；每发送一帧递增，包括 reset、每个 snapshot 条目、snapshot_end 和 delta
- `payload`：统一 topic envelope（小端）

```text
flags:      uint8_t   // REMOVED=1, SNAPSHOT=2, RESET=4, SNAPSHOT_END=8
epoch:      uint64_t  // 与 MSG_BROADCAST 头 epoch 一致
key:        uint64_t  // 无 key topic 固定 0
version:    uint64_t  // per-key 单调版本；reset/snapshot_end 为 0
value_size: uint32_t
value:      uint8_t[value_size]
```

- 普通 Publish：flags=0，包含一个 key 的新值，该 key 的 version 递增，立即发送。
- Remove：flags=REMOVED，value_size=0；只对存在的 key 发送 tombstone，version 递增。
- 初始订阅、重连和周期快照：依次发送
  `RESET|SNAPSHOT` -> 每个当前 key 的 `SNAPSHOT`（携带该 key 原 version）-> `SNAPSHOT_END`。
  每个帧独立递增 seq；空 key 表也发送 reset + snapshot_end。
- `period > 0` 使用固定周期 timer 发送完整当前 key 表，不因 Publish/Remove 重置周期。
- 订阅端按 `(publisher_service, instance_id)` 来源隔离，按 frame seq/epoch 去重帧；生成 Proxy
  再按来源内 per-key version 忽略旧/重复 delta。reset 只清该来源基线；周期 snapshot 以
  `snapshot=true` 重新交付当前 key 表用于丢帧修复，同 version 条目不算新的 delta。
- latest-only：不保证每个 transient 变化都被送达，无逐条 ack/重试/历史回放；event QoS1 属后续独立阶段。

## 5. 序列化规则

### 5.1 基础类型序列化

所有基础类型使用小端序：

| 类型 | 序列化方式 |
|------|-----------|
| bool | 1 byte, 0=false, 1=true |
| int8/uint8 | 1 byte |
| int16/uint16 | 2 bytes, little-endian |
| int32/uint32 | 4 bytes, little-endian |
| int64/uint64 | 8 bytes, little-endian |
| float32 | 4 bytes, IEEE 754 |
| float64 | 8 bytes, IEEE 754 |

### 5.2 字符串序列化

```
+------------------+------------------+
| length           | data             |
| (4 bytes)        | (N bytes)        |
+------------------+------------------+

- length: 字符串字节长度（不含结尾 \0）
- data: UTF-8 编码的字符串内容（不含结尾 \0）
```

### 5.3 字节数组序列化

```
+------------------+------------------+
| length           | data             |
| (4 bytes)        | (N bytes)        |
+------------------+------------------+

- length: 字节数组长度
- data: 原始字节数据
```

### 5.4 结构体序列化

结构体按字段定义顺序依次序列化，无对齐填充：

```
struct Example {
    int32  a;
    string b;
    float64 c;
}

序列化后:
+----------+----------+----------+----------+
| a        | b.len    | b.data   | c        |
| (4 bytes)| (4 bytes)| (N bytes)| (8 bytes)|
+----------+----------+----------+----------+
```

### 5.5 数组序列化

```
+------------------+------------------+
| count            | elements...      |
| (4 bytes)        | (变长)            |
+------------------+------------------+

- count: 元素个数
- elements: 每个元素按其类型序列化
```

## 6. 错误码定义

```cpp
namespace omnibinder {

enum class ErrorCode : int32_t {
    OK                      = 0,      // 成功
    
    // 通用错误 (-1 ~ -99)
    ERR_UNKNOWN             = -1,     // 未知错误
    ERR_INVALID_PARAM       = -2,     // 参数无效
    ERR_OUT_OF_MEMORY       = -3,     // 内存不足
    ERR_TIMEOUT             = -4,     // 超时
    ERR_NOT_INITIALIZED     = -5,     // 未初始化
    ERR_ALREADY_INITIALIZED = -6,     // 已初始化
    ERR_NOT_SUPPORTED       = -7,     // 不支持
    ERR_INTERNAL            = -8,     // 内部错误
    ERR_NOT_RUNNING         = -9,     // event-loop 已停止，不能投递任务
    
    // 网络错误 (-100 ~ -199)
    ERR_CONNECT_FAILED      = -100,   // 连接失败
    ERR_CONNECTION_CLOSED   = -101,   // 连接已关闭
    ERR_SEND_FAILED         = -102,   // 发送失败
    ERR_RECV_FAILED         = -103,   // 接收失败
    ERR_PROTOCOL_ERROR      = -104,   // 协议错误
    ERR_SM_UNREACHABLE      = -105,   // ServiceManager 不可达
    ERR_BIND_FAILED         = -106,   // 绑定失败
    ERR_LISTEN_FAILED       = -107,   // 监听失败
    ERR_ACCEPT_FAILED       = -108,   // 接受连接失败
    
    // 服务错误 (-200 ~ -299)
    ERR_SERVICE_NOT_FOUND   = -200,   // 服务不存在
    ERR_SERVICE_EXISTS      = -201,   // 服务已存在
    ERR_SERVICE_OFFLINE     = -202,   // 服务离线
    ERR_INTERFACE_NOT_FOUND = -203,   // 接口不存在
    ERR_METHOD_NOT_FOUND    = -204,   // 方法不存在
    ERR_INVOKE_FAILED       = -205,   // 调用失败
    ERR_REGISTER_FAILED     = -206,   // 注册失败
    ERR_UNREGISTER_FAILED   = -207,   // 注销失败
    ERR_IDL_MISMATCH        = -208,   // IDL 不匹配
    
    // 话题错误 (-300 ~ -399)
    ERR_TOPIC_NOT_FOUND     = -300,   // 话题不存在
    ERR_TOPIC_EXISTS        = -301,   // 话题已存在
    ERR_NOT_SUBSCRIBED      = -302,   // 未订阅
    ERR_NOT_PUBLISHER       = -303,   // 不是发布者
    
    // 传输层错误 (-400 ~ -499)
    ERR_TRANSPORT_INIT      = -400,   // 传输层初始化失败
    ERR_SHM_CREATE          = -401,   // 共享内存创建失败
    ERR_SHM_ATTACH          = -402,   // 共享内存附加失败
    ERR_SHM_FULL            = -403,   // 共享内存 ring 满
    ERR_SHM_TIMEOUT         = -404,   // 共享内存超时

    // 序列化错误 (-500 ~ -599)
    ERR_SERIALIZE           = -500,   // 序列化失败
    ERR_DESERIALIZE         = -501,   // 反序列化失败
    ERR_BUFFER_OVERFLOW     = -502,   // Buffer 溢出
    ERR_BUFFER_UNDERFLOW    = -503,   // Buffer 下溢
    ERR_BUSY                = -504,   // worker 全局在途回调队列已满（服务端可返回）
};

} // namespace omnibinder
```

## 6.5 SHM 握手协议

> **平台抽象**：SHM 握手机制通过 `platform.h` 的 `handshake_*` 接口统一抽象。
> 不同平台的底层实现不同，但上层的协议时序一致：
> - **Linux**：AF_UNIX + SCM_RIGHTS（传递 fd）
> - **Windows**：TCP loopback + Named Pipe 名称序列化（fd 无法跨进程传递）
> - **其他平台**：平台层只需提供 `handshake_*` / shm 原语；若 SHM 握手不可用，`transport_selector` 在创建客户端传输时自动回退 TCP

当客户端选择 SHM 通信时，需要通过握手通道（Linux: UDS, Windows: TCP loopback）与服务端完成握手，交换 SHM 名称和通知句柄。
协议采用 per-client SHM 模型：每个客户端创建自己的 SHM，服务端动态映射。

### 握手流程

```
Client                                     Server (UDS listener)
   |                                             |
   |  [本地] 创建自己的 SHM, 生成唯一名            |
   |                                             |
   |-------- UDS Connect ----------------------->|
   |    /tmp/omni_<fnv1a_32(server_shm_name) 的十六进制>.sock |
   |                                             |
   |-------- 发送 SHM 名称 (变长字符串) --------->|
   |         不附带 fd                           |
   |                                             |
   |<------- SCM_RIGHTS -------------------------|
   |         resp_eventfd + master_eventfd       |
   |         (2 个 fd 通过 ancillary data 传递)   |
   |                                             |
   |-------- 保留通道 (不关闭) ------------------>|
   |         握手通道作为 liveness channel 保留    |
   |                                             |
   |  [本地] 注册 resp_eventfd 到 EventLoop       |
   |                                             |
```

### eventfd 使用约定

- Linux 下服务端创建 1 个 `master_eventfd`（所有客户端共享）和每客户端 1 个 `resp_eventfd`；
  Windows 下客户端请求通知句柄由平台握手按客户端生成（`handshakeTakeLocalNotifyFd`）
- 客户端写入自己的 SHM Request 且发生 空→非空 跃迁时，调用 `eventfd_write(master_eventfd, 1)` 唤醒服务端
- 服务端写入客户端 SHM Response 且发生 空→非空 跃迁时，调用 `eventfd_write(resp_eventfd, 1)` 唤醒对应客户端
- Topic 广播：服务端写入客户端 SHM 后，调用 `eventfd_write(resp_eventfd, 1)` 通知客户端
- eventfd 使用 `EFD_NONBLOCK` 标志创建，注册到 event-loop（Linux `EpollBackend` 映射为 `EPOLLIN`）

### UDS 路径命名

```
握手路径 = /tmp/omni_<fnv1a_32(server_shm_name) 的十六进制>.sock

其中 server_shm_name = /binder_<服务名前 48 字节>_<fnv1a_32(hash_input) 的十六进制>
      hash_input = 服务名
                 + (host_id 非空 ? '\x1f' + host_id : "")
                 + (instance_id 非空 ? '\x1f' + instance_id : "")

示例: 服务名 "ServiceA"，host_id / instance_id 均空
      server_shm_name = "/binder_ServiceA_<fnv1a_32("ServiceA")>"
      握手路径 = "/tmp/omni_<fnv1a_32(server_shm_name)>.sock"

示例: 服务名 "ServiceA"，host_id="boardA"，instance_id="ttyUSB0"
      hash_input = "ServiceA\x1fboardA\x1fttyUSB0"
      server_shm_name = "/binder_ServiceA_<fnv1a_32("ServiceA\x1fboardA\x1fttyUSB0")>"

（host_id / instance_id 只参与哈希，不进入可见前缀，保证名称/路径长度有界；
  路径经哈希二次压缩，保持在 Linux sun_path 长度限制内）
```

## 7. 通信时序

### 7.1 服务注册时序

```
Service                                    ServiceManager
   |                                             |
   |  [本地] 创建 TCP 监听 (端口自动分配)           |
   |  [本地] 创建 1 个 master eventfd              |
   |  [本地] 创建 UDS 监听 /tmp/omni_<hash(server_shm_name)>.sock |
   |                                             |
   |-------- TCP Connect -----------------------|
   |                                             |
    |-------- MSG_REGISTER --------------------->|
    |         {name, host, port, host_id,        |
    |          instance_id, shm_config,          |
    |          interfaces[]}                      |
   |                                             |
   |<------- MSG_REGISTER_REPLY ----------------|
   |         {handle=1}                         |
   |                                             |
   |-------- MSG_CONTROL_HEARTBEAT ------------>|  (每3秒，运行时级)
   |<------- MSG_CONTROL_HEARTBEAT_ACK ---------|
   |                                             |
```

### 7.2 服务调用时序

```
ServiceB                ServiceManager              ServiceA
   |                          |                          |
   |--- MSG_LOOKUP ---------->|                          |
   |    {name="ServiceA"}     |                          |
   |                          |                          |
    |<-- MSG_LOOKUP_REPLY -----|                          |
    |    {host, port, host_id, |                          |
    |     instance_id,         |                          |
    |     shm_config,          |                          |
    |     interfaces[]}        |                          |
   |                          |                          |
    |  [判断] host_id 相同？                               |
    |    是 -> 创建自己的 SHM, 生成唯一名                  |
    |         连接握手路径 /tmp/omni_<hash(server_shm_name)>.sock |
    |         发送 SHM 名称 (变长字符串, 不附带 fd)        |
    |         接收 resp_eventfd + master_eventfd (SCM_RIGHTS)|
    |         保留通道作为 liveness channel                |
    |         注册 resp_eventfd 到 EventLoop              |
    |    否 -> TCP 连接 host:port                         |
   |                          |                          |
   |========= 直接建立连接 (TCP 或 SHM) ================>|
   |                          |                          |
   |--- MSG_INVOKE ------------------------------------ >|
   |    {interface_id, idl_hash, method_id, params}     |
   |                          |                          |
   |<-- MSG_INVOKE_REPLY ---------------------------------|
   |    {status, result}      |                          |
```

### 7.3 广播订阅时序

```
ServiceB                    ServiceManager                   ServiceA
   |                              |                             |
   |                              |<-- MSG_PUBLISH_TOPIC -------|
   |                              |  {topic="sensor", A 实例身份} |
   |                              |                             |
   |-- MSG_SUBSCRIBE_TOPIC ------>|                             |
   |   {topic="sensor",           |                             |
   |    mode=服务级/实例级选择器}   |                             |
   |                              |                             |
   |<-- MSG_TOPIC_PUBLISHER ------|                             |
   |    _NOTIFY（每个匹配实例一条）|                             |
   |   {topic, A 实例身份+地址}     |                             |
   |                              |                             |
   |===== 每个发布者实例各自直连（实例键） =====================>|
   |         MSG_SUBSCRIBE_BROADCAST {topic_id, topic_name}      |
   |                              |                             |
   |<-- MSG_BROADCAST ------------------------------------------|
   |    {topic_id, 统一 topic envelope}（来源逻辑身份 = publisher_service + instance_id）|
```

服务级订阅会为每个匹配的发布者实例建立独立数据面连接；实例级订阅只接受所选实例。
不同服务发布的同名主题互不下发（SM 按 `(发布者服务名, 主题名)` 与选择器匹配）。

## 8. 心跳与超时机制

### 8.1 参数

| 参数 | 默认值 | 说明 |
|------|--------|------|
| HEARTBEAT_INTERVAL | 3000 ms | 控制面/数据面心跳发送间隔 |
| HEARTBEAT_TIMEOUT | 10000 ms | 接收方判死超时（可由双方协商覆盖） |
| HEARTBEAT_MISSED_FACTOR | 3 | `effective_timeout >= interval * factor` 的安全下限 |
| SESSION_HELLO_TIMEOUT | 5000 ms | 连接建立后等待 Session Hello 的时间 |
| MAX_SESSION_TIMEOUT | 0（不限） | 可选运维上限；0 表示不限制 |

### 8.2 协商与判定

控制面（Runtime ↔ SM）：

```text
effective_timeout = max(requested_timeout, heartbeat_interval * 3)
```

- Runtime 在 `MSG_RUNTIME_HELLO` 中声明 interval / requested_timeout；
- SM 裁定后通过 `MSG_RUNTIME_HELLO_REPLY` 返回 accepted_interval / effective_timeout；
- 每个 runtime 一个会话，一个独立 deadline 定时器；
- `MSG_CONTROL_HEARTBEAT` 到达后续期；超时 `closeClient(fd)` 一次性移除该 runtime 的
  全部服务、订阅、诊断状态，并逐实例下发离线状态通知。

数据面（Client ↔ Service）：

- 每条直连第一帧为 `MSG_SESSION_HELLO`，服务端按同一公式裁定并在
  `MSG_SESSION_HELLO_ACK` 返回；
- 每个 client session 一个独立 deadline 定时器；
- `MSG_HEARTBEAT(incarnation_id)` 到达后续期；超时
  `onServiceClientDisconnected` 清理该 client 的订阅/缓冲并关闭连接；
- 发送方等待 ACK 的超时同样使用 `effective_timeout`。

> 不再使用“连续丢失 N 次心跳”的 `MAX_MISSED_HEARTBEATS` 模型。判死时间就是
> `effective_timeout`，默认 10s；低功耗可协商到分钟/小时级，无固定上限。

## 9. 版本兼容性

### 9.1 版本号规则

- 主版本号变化：协议不兼容
- 次版本号变化：向后兼容（新增字段在末尾）

### 9.2 版本协商

当前协议版本为 v2（`0x0002`，加入帧尾 CRC32C 与带 epoch/seq 的广播帧），不进行连接级版本协商，使用固定版本号；版本不一致的帧在帧头校验阶段被拒绝。
