# OmniBinder 架构说明

面向实现者的内部细节请参考 `docs/architecture-internals.md`。

## 1. 项目定位

OmniBinder 是一个运行在用户态的微服务通信框架，面向嵌入式和分布式进程场景，支持：

- 同机进程间低延迟通信
- 跨板 / 跨机器通信
- 服务注册与发现
- 同步 RPC、单向调用、发布订阅、服务状态通知
- C / C++ 双语言接口与 IDL 驱动开发

框架的核心思想是：

- **控制面集中，数据面直连**
- **同机优先 SHM，跨机使用 TCP**
- **对外 API 保持简单，对内 runtime 按职责拆分**

## 2. 总体架构

### 2.1 分层模型

```
+-------------------------------------------------------------------+
|                          应用 / 工具层                              |
|  ServiceA / ServiceB / HMI / omni-cli / 生成的 Proxy / Stub       |
+-------------------------------------------------------------------+
|                         libomnibinder                               |
|                                                                   |
|  OmniRuntime (Facade / 协调层)                                      |
|    |-- SmControlChannel                                            |
|    |-- RpcRuntime                                                  |
|    |-- TopicRuntime                                                |
|    `-- ConnectionManager                                           |
|                                                                   |
|  EventLoop                                                         |
|  Transport Layer: TCP / SHM                                        |
+-------------------------------------------------------------------+
|                     ServiceManager（独立进程）                      |
|     服务注册 / 服务发现 / 心跳 / 服务状态通知 / 话题关系管理            |
+-------------------------------------------------------------------+
```

### 2.2 控制面与数据面

#### 控制面

控制面由 `ServiceManager` 统一负责：

- 服务注册 / 注销
- 服务发现 / 列表 / 接口查询
- 心跳与在线状态
- 服务状态通知
- topic 发布者 / 订阅者关系维护

控制面消息始终走 TCP。

#### 数据面

数据面不经过 `ServiceManager` 转发，由服务间直连：

- 同机：优先 SHM
- 跨机：TCP
- SHM 不可用或连接失败：自动降级到 TCP

## 3. 核心运行时组件

### 3.1 OmniRuntime

`OmniRuntime` 是对外的统一入口，负责：

- 初始化 runtime
- 连接 `ServiceManager`
- 注册本地服务
- 查询远程服务
- 发起 RPC / one-way 调用
- 订阅 / 发布 topic
- 订阅服务状态通知

`OmniRuntime` 主要承担 facade 和协调职责，本身不承载大部分底层细节。

### 3.2 SmControlChannel

`SmControlChannel` 负责控制面通道：

- 与 `ServiceManager` 的 TCP 连接
- 控制消息发送
- 控制消息接收与拆包
- pending reply 管理

所有注册、发现、订阅、心跳等控制消息都经过这一层。

### 3.3 RpcRuntime

`RpcRuntime` 负责同步 RPC 的核心运行时语义：

- sequence 分配
- 默认超时策略
- wait state
- deadline 管理
- `waitForReply()` 主循环委托

同步 RPC 的“等待回复”语义由这一层统一管理。

### 3.4 TopicRuntime

`TopicRuntime` 负责 topic 相关本地状态：

- topic callback 管理
- topic name / topic id 映射
- topic owner 状态
- publisher / subscriber 本地状态
- 本地 callback dispatch

topic 数据面仍然走 publisher 与 subscriber 之间的直连通道。

### 3.5 本地服务数据面托管 (Hosting)

`LocalServiceEntry` 直接持有具体 transport 对象完成本地服务数据面托管：

- `std::vector<IServerEndpoint*> endpoints` 持有各传输端点：TCP 端点负责 listen / accept，SHM 端点负责 UDS 握手与 per-client ring
- 端点接入的客户端统一为 `IMessageConnection*`，并配套拆包 `Buffer*` 与端点级 fd 集合
- `OmniRuntime::Impl` 的私有方法从 transport 侧收到的完整 `Message` 中执行 invoke / topic / diagnostic 的协议与业务分派
- 所有 transport 销毁前通过 `removeServiceEndpointsFromLoop()` 从 EventLoop 摘除端点级 fd

### 3.6 ConnectionManager

`ConnectionManager` 负责数据面连接管理：

- 维护服务连接池
- 避免重复建立直连
- 根据 `host_id` 判断同机，同机优先 SHM
- SHM 失败后降级 TCP
- 通过 `createClientConnection()` 创建实际数据面 transport
- 处理直连消息与断开回调

## 4. Transport 选择策略

### 4.1 主机标识

每个节点启动时都会获得本机 `host_id`，用于判断服务是否与调用方同机，以及派生 SHM 握手路径；它只是部署位置元数据，不参与逻辑实例身份 `(service_name, instance_id)`。

`host_id` 默认取自平台机器标识（Linux 为 `/etc/machine-id`），可在 `init()` 之前通过 `OmniRuntime::setHostId()` 显式覆盖。量产镜像可能被克隆导致多板 `machine-id` 相同，此时各设备应设置本设备唯一标识（MAC / 芯片 ID / 序列号）——否则 SHM 会误判为同机；逻辑实例唯一性由业务保证的 `instance_id` 决定（设计决策 D8）。

### 4.2 自动选择规则

当客户端通过 `ServiceManager` 拿到 `ServiceInfo` 后：

1. 比较本地 `host_id` 与目标服务的 `host_id`
2. 如果相同 → 优先尝试 SHM
3. 如果不同 → 直接使用 TCP
4. 如果 SHM 建立失败 → 自动回退到 TCP

这一策略由 `src/transport/transport_selector.h` / `transport_selector.cpp` 中的 `createClientConnection()` 实现。
`ConnectionManager::getOrCreateConnection()` 调用 `createClientConnection()`，传入 service_name、host、port、
双方 host_id 和 ShmConfig。函数内部判断同机后尝试 SHM，失败或跨机时自动回退到 TCP。

`transport_selector` 是新增传输的落点，但属**源码级、侵入式**扩展：新增传输还需同步修改 core（`TransportType`
分支、服务端端点半创建、topic 订阅模型），**非单点接入**，也不属于已安装公共 API、不承诺动态插件或二进制 ABI；
仅适用于与"点对点连接"模型一致的传输，**总线型传输（I2C/RS-485 等）不在支持范围**。
`ConnectionManager` 出站连接使用 `createClientConnection()`；
本地服务 hosting 在 `OmniRuntime::Impl` 中通过 `createServerEndpoint()` 创建服务端端点（`TransportType::TCP` / `TransportType::SHM`），不经过 `createClientConnection()`。
`ServiceManager` 控制面仍固定使用 TCP。

## 5. SHM 架构

### 5.1 设计目标

SHM 用于同机低延迟通信，设计原则是：

- 低延迟
- 每客户端独立 SHM，无共享争抢
- 无客户端数量上限
- 支持 eventfd 事件驱动

### 5.2 Per-Client 共享内存布局

每个客户端创建自己的 SHM，服务端通过 UDS 握手打开客户端 SHM，实现双向通信。

单客户端 SHM 内存布局：

```
+---------------------------------------------------------------+
| ShmControlBlock                                               |
| - magic / version                                              |
| - req_ring_capacity / resp_ring_capacity                       |
| - ready_flag                                                   |
+---------------------------------------------------------------+
| Request Ring (header + data)                                   |
| - 客户端写入请求，服务端读取                                    |
+---------------------------------------------------------------+
| Response Ring (header + data)                                  |
| - 服务端写入响应，客户端读取                                    |
+---------------------------------------------------------------+
```

UDS 握手流程：

```
Client → Server: [client_shm_name]             (客户端 SHM 名称，纯数据，无 fd)
Server → Client: [resp_eventfd, master_eventfd] (2 个 fd via SCM_RIGHTS)
```

- `resp_eventfd`：服务端写响应后 notify，唤醒客户端 epoll
- `master_eventfd`：客户端写请求后 notify，唤醒服务端 epoll

### 5.3 SHM 通信模型

- 请求方向：客户端写入**自己的**请求 ring，notify 服务端 master eventfd
- 响应方向：服务端从请求 ring 读取，处理后写入该客户端的响应 ring，notify 客户端 resp eventfd
- 无需共享请求队列、自旋锁、固定客户端上限
- 每个客户端独立 SHM，故障隔离，互不干扰
- 客户端断开后其 SHM 随进程消亡，无需手动回收 slot

### 5.4 SHM 默认容量

当前默认单客户端 SHM 配置：

- `req_ring_capacity = 4KB`
- `resp_ring_capacity = 4KB`

对 payload 较大的服务，可通过服务级配置显式放大：

```cpp
setShmConfig(ShmConfig(16 * 1024, 16 * 1024));
```

该配置通过 `ServiceInfo.shm_config` 传播到客户端，保证双方使用一致的 ring 容量。

### 5.5 SHM 事件驱动

当前 SHM 使用事件驱动通知：

- **Linux**: `eventfd + epoll`，通过 AF_UNIX (SCM_RIGHTS) 交换 fd
- **Windows**: Named Pipe + IOCP overlapped ReadFile，通过 TCP loopback 交换 pipe 名称
- Client `send()` → notify 服务端 master eventfd → 服务端 epoll 唤醒 → 排空所有客户端请求 ring
- Server 客户端连接 `IMessageConnection::send()` → notify 客户端 resp eventfd → 客户端 epoll 唤醒 → 读取响应
- 每对 notify/consume 严格配对，避免 level-triggered epoll 假唤醒

## 6. 服务生命周期

### 6.1 服务注册

服务启动后：

1. 建立 TCP 监听
2. 建立 SHM（如果启用）
3. 生成 `ServiceInfo`
4. 向 `ServiceManager` 注册：
    - name
    - host
    - port
    - host_id
    - instance_id
    - shm_config
    - interface metadata

其中 `host` 表示服务注册到 `ServiceManager` 的可达地址，后续会被其它节点用于直连该服务。
它既不等同于 `ServiceManager` 地址，也不应直接等同于本地 TCP 监听的 bind 地址。
跨机部署时，推荐显式通过 `OmniRuntime::setRegisterHost()` 或 `Service::setRegisterHost()` 指定。

当前同步 `invoke()` 的 TCP 发送语义是“写完或超时”：

- 客户端先在本次调用的 timeout 预算内把完整请求写入 socket
- 只有请求真正发送完成后，才开始等待 `MSG_INVOKE_REPLY`
- 如果链路背压严重、请求在 deadline 内无法完整发出，则直接返回 `ERR_TIMEOUT`

这样做的目的，是避免跨设备慢链路下把“请求仍在本地待发”错误地统计进 reply timeout。

### 6.2 服务发现

客户端查询服务时，`ServiceManager` 返回 `ServiceInfo`，包括：

- 服务地址
- 端口
- `host_id`
- `instance_id`
- `shm_config`
- 接口信息

同名服务的多个实例（不同 `host_id` 或不同 `instance_id`）会逐项返回，`listServiceInstances()` 可枚举某名称下的全部实例。

### 6.3 服务状态通知

客户端可按 service_name / host_id / instance_id 关注服务实例状态：

1. 向 `ServiceManager` 发送 `MSG_SUBSCRIBE_SERVICE_WATCH`
2. 只有收到 reply 成功后，才更新本地 watch 回调
3. 实例注册、注销、超时或 takeover 时，`ServiceManager` 下发 `MSG_SERVICE_WATCH_NOTIFY`

## 7. RPC 模型

### 7.1 同步 RPC

同步 RPC 的路径是：

1. client 查找服务
2. 选择 SHM 或 TCP
3. 发送 `MSG_INVOKE`
4. server 执行业务方法
5. 返回 `MSG_INVOKE_REPLY`
6. `RpcRuntime` 等待并交付结果

对于 TCP 路径，这里的 timeout 预算实际分为两个阶段：

1. send phase：在 deadline 内完整发送 `MSG_INVOKE`
2. reply phase：使用剩余预算等待 `MSG_INVOKE_REPLY`

因此一次超时可能发生在“请求未发完”阶段，也可能发生在“请求已发完但服务端未及时回复”阶段。

### 7.2 One-way 调用

one-way 调用发送 `MSG_INVOKE_ONEWAY`，服务端执行后不返回 reply。

### 7.3 interface 校验

当前实现中，`interface_id` 不匹配会被**硬拒绝**：

- 不再进入业务实现
- 同步调用会返回 `ERR_INTERFACE_NOT_FOUND`
- one-way 调用直接丢弃

这一规则在 TCP 和 SHM 两条路径中都一致生效。

## 8. 发布订阅模型

### 8.1 控制关系

topic 的发布者 / 订阅者关系由 `ServiceManager` 维护：

- 发布者通过 `publishTopic()` 声明发布
- 订阅者通过 `subscribeTopicKey()` 注册带 keyed update/callback 的订阅
- 相关本地状态均在收到 SM reply 成功后再更新

### 8.2 数据路径

topic 数据不经过 `ServiceManager` 中转。

路径是：

1. 发布者向 SM 声明 topic
2. 订阅者向 SM 订阅 topic
3. SM 通知订阅者 publisher 信息
4. 订阅者直连 publisher
5. publisher 广播数据直送订阅者

### 8.3 topic owner

当前 topic 发布状态显式记录 owner service。  
当某个 service 注销时，只会清理它 own 的 topic 状态，不会误伤同进程内其他 service 的 topic。

## 9. IDL / 代码生成 / 工具

### 9.1 omni-idlc

`omni-idlc` 根据 `.bidl` 文件生成：

- 结构体定义
- 序列化 / 反序列化代码
- Stub
- Proxy

当前外部 API 和 IDL 语义保持稳定，没有因内部 runtime 重构而破坏生成模型。

### 9.2 omni-cli

`omni-cli` 通过控制面与服务交互，支持：

- 服务列表查询
- runtime/PID 查询
- 服务详情查询
- 接口查询
- 方法调用
- 按 PID 设置 runtime 日志级别
- 按 PID watch IDL 业务接口输入/输出

在指定 `--idl` 时，可进行更友好的结构化输入输出。

## 10. 当前架构特征总结

当前 OmniBinder 的最终形态可以概括为：

- 控制面集中，数据面直连
- 同机优先 SHM，跨机使用 TCP
- SHM 为 per-client 独立 ring 模型
- 支持同步 RPC、one-way、发布订阅和服务状态通知
- 支持服务级 SHM 容量配置与自动传输选择

对使用该库的开发者来说，可以直接理解为：

- 通过 `OmniRuntime` 使用统一 API 完成服务注册、发现、调用与订阅
- 通过 IDL 与 `omni-idlc` 自动生成 Stub / Proxy，减少样板代码
- 通过 `omni-cli` 查询服务状态/runtime PID、接口信息、直接发起调用，并进行日志和 watch 调试

如果需要查看更细的内部运行时实现、模块边界和调用路径，请参考 `docs/architecture-internals.md`。
