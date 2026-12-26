# OmniBinder

中文 | [English](README.en.md)

**面向嵌入式/分布式服务场景的跨平台服务通信中间件**

OmniBinder 是一个面向嵌入式、桌面、分布式多板系统和多服务协作场景的跨平台服务通信中间件。当前支持 **Linux** 和 **Windows**，规划支持 Android、鸿蒙、FreeRTOS/ESP32 等。理论上，任何支持 TCP socket 和 C++11 编译器的平台均可适配——仅需实现约 20 个平台抽象函数，详见[平台适配指南](docs/platform-porting.md)。
它的目标不是只解决“进程怎么传数据”，而是解决**多个服务之间如何以统一方式完成注册、发现、调用、广播和状态感知**。
通过提供统一的服务通信与管理入口，以及自动选择的 SHM/TCP 数据通道，OmniBinder 让跨进程、跨板、跨设备的服务协作都能以一致模型完成集成。

一句话概括：**OmniBinder 是在分布式服务之间充当通信桥梁的中间件，让服务与服务之间的连接、调用和数据分发标准化。**

---

## 项目背景

在嵌入式、工业和边缘计算场景中，一个完整系统通常不是单体程序，而是由多个服务共同协作：
传感器采集、算法处理、设备控制、网关转发、HMI 展示、日志与监控等模块，往往运行在不同进程、
不同板卡，甚至不同设备上。

真正困难的地方，往往不是“某一次 socket 发送”，而是**如何把这些分散的服务稳定地连接起来，形成可发现、可调用、可广播、可感知状态的通信桥梁**：

- 服务启动后如何被其他模块发现
- 服务之间如何统一调用，而不是每个模块各写一套通信协议
- 状态和事件如何广播给多个消费者
- 某个服务异常退出后，其它模块如何感知并恢复
- 同机和跨机部署变化时，业务层如何不改接口

## 与常见方案的定位区别

OmniBinder 并不是要替代所有已有通信框架，而是面向一类更具体的工程问题：
**当系统由多个服务组成，并且这些服务可能分布在同机、跨板、跨设备环境中时，如何用一套统一模型完成服务管理与服务间通信。**

从这个角度看，常见方案可以这样理解：

| 方案类别 | 代表方案 | 更适合的场景 | 与 OmniBinder 的区别 |
|---|---|---|---|
| 本地 IPC / 服务总线 | Android Binder, D-Bus | 同机服务化通信、系统服务编排、本地进程协作 | 更偏本地系统内通信；若要继续覆盖跨板、跨设备场景，通常还需要额外的远程通信机制。与此同时，业务侧往往还要自行统一接口约定、封装服务端/客户端接入方式 |
| RPC 框架 | gRPC, Thrift, Cap'n Proto RPC | 标准化接口定义、跨语言服务调用、典型分布式系统 | 这类方案通常也具备成熟的接口描述与代码生成能力；OmniBinder 的区别不在于“有没有 codegen”，而在于把 **IDL、Stub/Proxy 生成、同机 IPC 与跨设备通信模型** 收敛到一套更统一的运行时中 |
| 消息中间件 / Broker | MQTT, RabbitMQ, NATS, Kafka | 事件分发、异步解耦、消息路由、状态上报 | 更偏异步消息模型；若系统还需要服务发现、同步 RPC 和服务生命周期感知，通常要与其它机制配合。业务接口、请求响应语义和类型封装也往往需要额外约定 |
| 消息通信库 | ZeroMQ 等 | 灵活的点对点、发布订阅、pipeline 通信拓扑 | 更偏底层通信抽象；若要形成完整服务管理模型，通常还需补充注册发现、接口约定、Stub/Proxy 封装和运行时管理 |
| 领域型分布式总线 | ROS 2, DDS, SOME-IP | 机器人、车载、实时控制、强数据分发导向系统 | 往往伴随更明确的领域假设、QoS 模型或生态约束 |
| 服务网格 / 云原生基础设施 | Istio, Linkerd, Envoy | 云原生微服务中的流量治理、观测、安全控制 | 与 OmniBinder 有交集，但并不直接替代进程内外统一通信运行时 |
| 自定义协议 | Socket + 自定义协议 | 完全定制的通信链路、极强可控性 | 灵活度最高，但当系统演化为多服务协作时，服务发现、接口管理、广播机制和状态感知通常仍需额外建设 |

OmniBinder 更适合的场景是：

- 你希望把**同机进程通信**和**跨设备服务调用**统一到一套接口模型中
- 你需要的不只是数据传输，还包括**服务注册发现、广播分发、服务上下线关注、运行时调试**等能力
- 你希望通过 **统一 IDL、自动生成 Stub/Proxy 代码和一致的服务接入方式** 来减少重复封装与手写协议适配
- 你的部署环境偏嵌入式，希望运行时足够轻量，并能同时支持 **C / C++** 接入
- 你希望业务代码关注“调用哪个服务”，而不是持续处理底层 transport、连接关系和接口编解码细节

OmniBinder 的设计目标是：**作为多个服务之间的统一通信中间件，为分布式服务系统提供服务注册发现、服务调用、事件广播和状态感知能力；同时保持零外部依赖、C++11 编译、同机 SHM 高速通信与跨板 TCP 网络通信兼容，并提供 C / C++ 双接口。**

换句话说，OmniBinder 解决的是**服务与服务之间怎么高效、统一、可管理地通信**，而不仅仅是“底层报文怎么收发”。

---

## 核心特性

OmniBinder 同时覆盖了**服务管理**和**服务间数据通路**两部分能力：

- **服务注册与发现** — 中心化 ServiceManager 管理所有服务的生命周期
- **远程方法调用 (RPC)** — 同步调用远端服务接口，支持请求/响应模式和单向调用
- **统一 keyed topic** — 所有 topic 都是 `map<key,{version,value}>`，无 key 时固定 key 0；IDL 可选 `keyed by uint32|uint64`。订阅收到 reset + 完整快照 + snapshot_end，更新/删除发单 key 事件；`publishes Topic period <ms>` 以固定周期发送完整当前表（保持每 key 原 version），发布更新不会重置周期 timer
- **服务状态 watch** — 按服务名/instance_id 关注逻辑实例上线与离线（host_id 仅作部署元数据）
- **自动连接管理** — 生成 Proxy 由 runtime `start()` 自动连接/重连；`connect()` 仅保留兼容
- **自动重连** — 服务恢复后自动重连（可配指数退避策略）
- **心跳检测** — 定期心跳及时发现服务异常，超时自动触发重连
- **多实例逻辑身份** — 同名服务用不同 `instance_id` 并存，集群内由 `(service_name, instance_id)` 唯一确定逻辑实例；host_id 只描述部署位置，支持按实例发现、寻址、订阅与状态关注
- **传输层自动选择** — 同机通信自动使用共享内存 (SHM)，跨机通信走 TCP
- **服务级 SHM 配置** — 默认使用小容量 SHM ring（当前 `4KB / 4KB`），特殊服务可按需放大 request / response 容量
- **IDL 代码生成** — 通过 `.bidl` 接口定义文件自动生成 Stub/Proxy 代码
- **零外部依赖** — 通过平台抽象层屏蔽 OS 差异，无需第三方库。核心库编译后仅约 **500KB**（strip 后），适合资源受限环境
- **命令行工具** — `omni-cli` 支持运行时查询服务、调用接口，支持 JSON 格式输入输出
- **全帧完整性校验** — 协议 v2 为所有控制面与数据面消息帧附加帧尾 CRC32C 校验，校验失败直接丢弃坏帧
- **可选固定共享回调线程池** — `setWorkerThreads(N)` 后服务 `onInvoke`/`onInvokeOneWay` 在固定 N 个共享 worker 完全并发执行（不动态扩容），慢服务不再阻塞 owner 心跳/控制面/其它服务；同一服务/方法与不同服务均可并发，**业务实现者必须保证回调线程安全**；所有 RPC 回调共享一个全局有界队列，满返回 `ERR_BUSY`；默认 0 保持单 owner 内联语义

### 多实例服务说明

同一集群内可以运行多个**同名**服务实例（例如两个 `SensorService` 分别绑定 `ttyUSB0` / `ttyUSB1`，可以在同一块板或不同板）：

- 每个实例必须显式声明**集群内唯一的 `instance_id`**（C++ `Service::setInstanceId()`，C `omni_service_set_instance_id()`）。逻辑实例身份为 `(service_name, instance_id)`；host_id 只描述部署位置。**相同逻辑身份从不同 host 注册会被视为实例迁移/接管（先 offline 后 online）**；默认空 `instance_id` 表示该服务的默认实例。
- 客户端可用 `listServiceInstances()` / `omni_runtime_list_instances()` 枚举某服务名下的全部实例；C++ Proxy 用 `setInstance(instance_id)`，C Proxy 用 `*_proxy_set_instance_id()` 设置目标，连接由 runtime start/重连自动完成。业务侧不需要传 host_id。
- 每块板仍应具有**唯一 `host_id`**：量产镜像常克隆 `/etc/machine-id`，会让 SHM 误判为同机。请在启动时通过 `OmniRuntime::setHostId()` / `omni_runtime_set_host_id()` 设置各设备唯一标识（MAC / 芯片 ID / 序列号）；host_id 不参与业务逻辑身份。
- 同一话题下允许多个同名服务实例并存发布：服务级订阅收到全部实例的数据并可按来源实例身份区分，实例级订阅只接收指定实例。

> **已知边界（同逻辑身份活实例顶替 churn）**：顶替发生在相同逻辑身份 `(service_name, instance_id)` 上。如果两个**都还在运行**的进程声明了完全相同的逻辑身份，即使 host_id 不同，SM 也会让后来者接管并关闭先来的控制连接；被顶替的活实例会自动重连并重新注册，于是两者可能反复互相顶替（takeover churn）。这是**已接受的边界行为，不是缺陷**：运维必须保证同一服务名下各实例的 `instance_id` 集群内唯一。

运行示例见[示例文档](docs/examples.md)的“单板运行两个同名服务实例”一节。

### 线程模型说明

- `OmniRuntime` 对外提供线程安全公共 API
- `init()` 只创建本地资源，`start()` 负责连接 SM、激活服务/topic/proxy 并阻塞驱动 event-loop
- runtime 不创建线程；业务自行创建线程执行 `start()`
- 内部运行时由单个 owner event-loop 串行驱动
- 回调（如 topic / service state callback）在 owner event-loop 线程执行
- 同步 reply wait 期间只处理 fd/timer，不执行新的 pending API functor
- `start()` / `stop()` 的并发协作规则见 [线程模型文档](docs/threading-model.md)

### 心跳与会话配置

OmniBinder 有两层独立心跳：

- **控制面（Runtime ↔ SM）**：每个 runtime 一个会话心跳。`init()` 前调用
  `runtime.setHeartbeatPolicy(interval_ms, timeout_ms)`；默认 `3000 / 10000ms`，
  `timeout=0` 由 SM 默认值裁定；无固定上限，低功耗可设置分钟/小时级。
- **数据面（Client ↔ Service）**：每条直连一个 Session Hello，协商成功后自动启动心跳。
  普通业务用 `proxy.startHeartbeat(interval, timeout)` 自定义；裸 runtime 使用
  `runtime.startHeartbeat(name, interval, timeout)`。两者配置的是同一个
  per-connection 心跳，Proxy 只是薄封装。
- 同进程重连会自动重放订阅；进程重启后需业务重新注册/订阅。
- 低功耗/快速重启需要立即顶替旧会话时，在 `init()` 前设置稳定的
  `runtime.setRuntimeId("...")`；默认 `runtime_id` 为 `process_name#pid-<seq>`。

### 错误处理模型说明

- Buffer 写接口返回 `bool`
- Buffer 读接口采用 `tryReadXxx(out)` 返回 `bool`
- 服务端 `onInvoke()` 返回 `int` 错误码
- 参数反序列化失败通常返回 `ERR_DESERIALIZE`
- 响应序列化失败通常返回 `ERR_SERIALIZE`
- 运行时主路径不再依赖 C++ 异常传播普通协议错误

---

## 性能表现

以下数据用于展示 OmniBinder 在**同机 SHM 场景**下的典型性能表现。

**测试环境摘要（Windows WSL2 Ubuntu20.04）：**

- 传输方式：TCP + SHM 自动选择（同机通信使用 SHM）
- RPC 预热轮数：50；RPC 测试轮数：1000 / 用例
- 话题模式：服务端每 500us 轮转发布 topic，客户端 owner event-loop 收包
- 测试服务 SHM ring：64KB / 64KB
- Topic 预热轮数：100；Topic 测试轮数：1000 / 用例
- event-loop：`start(0, nullptr)` 低延迟忙轮询模式

> **测试环境**：Windows WSL2 Ubuntu 20.04，以下数据仅供参考相对量级。裸金属 Linux 性能更高，详见[默认低延迟性能报告](docs/performance-report.md)。

| 测试项 | 样本数 | 去极值均值 | 95% 情况 | 说明 |
|--------|--------|-----------|-----------|------|
| RPC EchoBytes (0 bytes) | 1000 | 14.9 us | 49 us | 空 payload，主要反映协议与调度开销 |
| RPC EchoBytes (64 bytes) | 1000 | 16.6 us | 52 us | 常见小 payload RPC |
| RPC EchoBytes (256 bytes) | 1000 | 17.1 us | 51 us | 常见小 payload RPC |
| RPC EchoBytes (1024 bytes) | 1000 | 20.6 us | 53 us | 1KB 级 payload |
| RPC EchoBytes (4096 bytes) | 1000 | 31.9 us | 62 us | 4KB payload，测试服务显式放大 SHM ring |
| RPC EchoBytes (8192 bytes) | 1000 | 61.7 us | 82 us | 8KB payload，测试服务显式放大 SHM ring |
| RPC EchoInt32 | 1000 | 8.6 us | 24 us | 小基础类型 RPC |
| RPC EchoStruct | 1000 | 11.4 us | 44 us | 结构体 RPC |
| RPC Add (2 x int32) | 1000 | 8.7 us | 22 us | 小计算型 RPC |
| Topic pub/sub (0 bytes) | 1000 | 12.5 us | 25 us | 空广播 payload |
| Topic pub/sub (64 bytes) | 1000 | 12.0 us | 24 us | 小广播数据 |
| Topic pub/sub (256 bytes) | 1000 | 13.0 us | 27 us | 常见小广播数据 |
| Topic pub/sub (1024 bytes) | 1000 | 12.8 us | 27 us | 1KB 广播数据 |
| Topic pub/sub (4096 bytes) | 1000 | 16.4 us | 33 us | 4KB 广播数据 |
| Topic pub/sub (8192 bytes) | 1000 | 21.2 us | 43 us | 8KB 广播数据 |

从报告中的完整数据看：

- **0~1024 bytes 常见 RPC** 在当前 WSL2 环境下的去极值均值约为 **8.6~20.6 us**
- **4096~8192 bytes payload RPC** 在显式放大 SHM ring 的测试配置下，约为 **31.9~61.7 us**
- **Topic pub/sub** 约为 **12.0~21.2 us**（单向广播，无 RPC 往返开销）

> **性能说明**：上表使用 `start(0, nullptr)` 低延迟模式，owner event-loop 忙轮询，CPU 占用 100%。
> 默认 `start()` 使用阻塞 event-loop，在 WSL2 下单次 RPC/topic 需额外承担内核唤醒和线程调度开销
> （RPC 约 151 us、topic 约 94 us，见 [阻塞模式报告](docs/performance-report-blocking.md)）。
> 忙轮询适合延迟敏感的专用进程；普通服务优先使用默认阻塞模式以降低 CPU 占用。
> 数据在 WSL2 上采集，受虚拟化抖动影响，绝对数值仅供参考——裸金属 Linux 上延迟更低更稳定。
> "去极值均值"是去掉最低/最高各 1% 后的均值，能更准确反映典型性能（排除 OS 调度抖动污染）。

详细数据和分析见 [默认低延迟报告](docs/performance-report.md) 与 [阻塞模式报告](docs/performance-report-blocking.md)。

---

## 适用场景

| 场景 | 说明 |
|------|------|
| **单板多进程服务系统** | 同一台设备上的多个服务进程互相调用，形成统一的本地服务总线（同机自动走 SHM，低延迟） |
| **局域网分布式服务系统** | 多台设备通过以太网组成分布式系统，服务跨板调用但仍保持统一接口与管理方式（走 TCP） |
| **嵌入式网关 / 边缘节点** | 网关设备汇聚多个子板或外设服务，对内做服务桥接，对外统一暴露能力 |
| **机器人 / 自动驾驶** | 传感器、感知、规划、控制等模块分布在不同计算单元上，需要稳定的服务调用与事件分发 |
| **工业控制** | PLC、HMI、数据采集、控制策略等多个业务服务之间的实时通信与状态同步 |

如果你的系统本质上是**多个服务协同完成一件事**，而你希望它们之间有一层统一的通信桥梁，OmniBinder 就是为此设计的。

---

## 快速开始

### 编译

#### Linux

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

#### Windows (MinGW / MSVC)

```bash
# MinGW (推荐)
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8

# MSVC
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j8
```

要求：
- Windows: MinGW 7.3+ (GCC) 或 MSVC 2017+
- CMake 3.12+
- 零外部依赖

> **注意**：Windows 上 SHM 使用 Named Pipe + TCP loopback 实现，功能等价于 Linux 的 eventfd + AF_UNIX。
> 跨进程 SHM 完全支持，同进程多 EventLoop 场景 SHM 自动回退 TCP。

如果你只是普通主机构建，不需要交叉编译，直接继续安装即可：

```bash
cmake --install build
```

安装后目录为：

```text
install/
├── bin_host/
├── include/
└── lib/
```

如果你要做交叉编译，推荐使用双阶段构建脚本，一步完成主机工具 + 目标板运行时的安装：

```bash
CC=/path/to/target-gcc CXX=/path/to/target-g++ ./scripts/build_dual_stage_install.sh
```

如果工具链需要显式 toolchain 文件或 sysroot，再补：

```bash
CC=/path/to/target-gcc CXX=/path/to/target-g++ \
TOOLCHAIN_FILE=/path/to/toolchain.cmake \
./scripts/build_dual_stage_install.sh
```

> **注意**：双阶段脚本要求调用时通过 `CC/CXX` 指定目标编译器；脚本会在 host stage 主动清除这些变量，再在 cross stage 使用它们。
>
> 详细的工具链配置、环境变量说明、安装目录布局和手工构建流程见 [ARM 交叉编译指南](docs/cross-compiling-arm.md)。

构建选项：

| 选项 | 默认值 | 说明 |
|------|--------|------|
| `OMNIBINDER_BUILD_TESTS` | ON | 编译单元测试 |
| `OMNIBINDER_BUILD_EXAMPLES` | ON | 编译示例程序 |
| `OMNIBINDER_BUILD_TOOLS` | ON | 编译工具目标 |
| `OMNIBINDER_BUILD_SHARED` | ON | 同时构建动态库（`libomnibinder.so` / `.dll`），关闭后仅产静态库 |
| `OMNIBINDER_BUILD_HOST_IDLC` | Host 默认 ON / 交叉默认 OFF | 是否编译主机版 `omni-idlc` |

### 运行示例

最简单的入门示例在 `examples/simple_example/`（4 个源文件 + 2 个 IDL）：

```text
common.bidl     # 一个输入结构体 + 一个输出结构体
example.bidl    # 一个 RPC + 一个 publish
cpp_server.cpp
cpp_client.cpp
c_server.c
c_client.c
```

```bash
# 1. 启动 ServiceManager
./build/target/bin/service_manager

# 2. 启动简单服务端
./build/target/example/simple_cpp_server

# 3. 启动简单客户端
./build/target/example/simple_cpp_client
```

C 版本：

```bash
./build/target/example/simple_c_server
./build/target/example/simple_c_client
```

完整类型/能力示例在 `examples/all_type_example/`：

```bash
# 服务提供者（SensorService，注册服务 + 广播数据）
./build/target/example/example_cpp_sensor_server

# 服务消费者（调用接口 + 订阅广播）
./build/target/example/example_cpp_sensor_client
```

如果你要验证**业务工程如何依赖 OmniBinder 的构建产物**，请使用下游示例：

```bash
cmake --install build

# C++ examples
cmake -S examples/artifact_examples/cpp -B build/example_artifacts_cpp \
  -DCMAKE_PREFIX_PATH="$(pwd)/build/install"
cmake --build build/example_artifacts_cpp -j$(nproc)

# C examples
cmake -S examples/artifact_examples/c -B build/example_artifacts_c \
  -DCMAKE_PREFIX_PATH="$(pwd)/build/install"
cmake --build build/example_artifacts_c -j$(nproc)
```

该示例同时提供 C 和 CPP 两套版本，用于演示：服务之间调用控制接口、订阅 sensor 广播、以及通过服务状态 watch 感知 sensor 上线/离线。
更详细的下游构建说明请参考 `examples/artifact_examples/README.md`。

完整示例位于 `examples/all_type_example/`，覆盖：

- 基础类型 RPC（`EchoBool` ~ `EchoFloat64`、`EchoString`、`EchoBytes`）
- 自定义结构体 / 嵌套结构体 RPC（`EchoStatus`、`EchoConfig`、`EchoEnvelope`）
- 数组 RPC（`EchoIdArray`、`EchoLabelArray`、`EchoSensorArray`、`EchoBundle`）
- 普通服务接口（`GetLatestData`、`SetThreshold`、`ResetSensor`、`GetSensorCount`）
- 话题广播（`SensorUpdate`）
- 异步请求 + 话题回推结果（`RequestLatestDataAsync` + `AsyncResultReady`）
- 服务实例上线/离线关注（client 侧）

如果你想看完整示例，请直接参考 [examples/](examples/) 目录和 [示例文档](docs/examples.md)。

### 使用 omni-cli 查询和调试

**基础模式（Hex 格式）：**
```bash
# 列出所有已注册的服务
./build/target/bin/omni-cli list

# 查看某个服务的详细信息（接口、方法列表）
./build/target/bin/omni-cli info SensorService

# 调用远程接口（hex 输入/输出）
./build/target/bin/omni-cli call SensorService GetLatestData
```

**详细模式（JSON 格式）：**
```bash
# 查看服务接口（展开字段定义）
./build/target/bin/omni-cli --idl examples/all_type_example/sensor_service.bidl info SensorService

# 生成可直接复制修改的调用命令与参数模板
./build/target/bin/omni-cli --idl examples/all_type_example/sensor_service.bidl pre-code SensorService SetThreshold

# 调用接口（JSON 输入/输出）
./build/target/bin/omni-cli --idl examples/all_type_example/sensor_service.bidl call SensorService GetLatestData

# 带参数调用（JSON 格式）
./build/target/bin/omni-cli --idl examples/all_type_example/sensor_service.bidl call SensorService SetThreshold \
  '{"command_type":1,"target":"sensor1","value":100}'
```

**输出示例：**
```
Response (status=OK, 38 bytes, 0.81 ms):
  {
    "humidity": 61.95,
    "location": "Room-A",
    "sensor_id": 1,
    "temperature": 23.99,
    "timestamp": 1772645628
  }
```

详细使用说明请参考：[omni-cli 使用指南](docs/omni-tool-usage.md)

> `runtime.init(sm_host, sm_port)` 中的 `sm_host` 表示当前进程连接哪个 `ServiceManager`。
> `runtime.setRegisterHost(...)` 或 `service.setRegisterHost(...)` 表示服务注册到 `ServiceManager`
> 时写入 `ServiceInfo.host` 的地址，也就是其它机器后续直连该服务时使用的地址。
> 在跨机部署场景中，这两个地址通常不同，不应混用。
>
> 当前同步 `invoke()` 在 TCP 路径上会先在 timeout 预算内把完整请求写入 socket，
> 只有请求真正发完后才进入 reply 等待阶段。
> 因此跨设备慢链路下如果请求发送本身耗时较长，会先体现为发送阶段 timeout，
> 而不是“本地排队成功但 reply 提前超时”。

---

## 编程示例

### 定义接口 (IDL)

完整、可直接生成的定义位于 [`examples/all_type_example/sensor_service.bidl`](examples/all_type_example/sensor_service.bidl)，其导入的公共类型位于
[`examples/all_type_example/common_types.bidl`](examples/all_type_example/common_types.bidl)。下面的命令从仓库根目录运行；相比复制易漂移的片段，
请直接修改并编译这两个真实示例文件。

使用 `omni-idlc` 编译生成 C++ Stub/Proxy 代码：

```bash
mkdir -p generated/
./build/target/bin/omni-idlc --lang=cpp --output=generated/ examples/all_type_example/sensor_service.bidl
```

### 服务端

```cpp
#include "sensor_service.bidl.h"

template <typename T>
T unwrap(omnibinder::Result<T> r) { return r.value(); } // 示例省略错误处理

class MySensorService : public demo::SensorServiceStub {
public:
    bool EchoBool(bool value) override { return !value; }
    int32_t EchoInt32(int32_t value) override { return value + 3; }
    std::string EchoString(const std::string& value) override { return value + "_echo"; }

    demo::SensorData GetLatestData() override { ... }
    common::StatusResponse SetThreshold(const demo::ControlCommand& cmd) override { ... }
    int32_t GetSensorCount() override { return 3; }

    common::StatusResponse RequestLatestDataAsync(const demo::AsyncRequest& request) override {
        demo::AsyncResultReady ready;
        ready.result.request_id = request.request_id;
        ready.result.client_tag = request.client_tag;
        ...
        PublishAsyncResultReady(ready);

        common::StatusResponse ack;
        ack.code = 0;
        ack.message = "accepted";
        return ack;
    }
};

int main() {
    omnibinder::OmniRuntime runtime;
    runtime.setRegisterHost("192.168.1.10");
    runtime.init("127.0.0.1", 9900);

    MySensorService service;
    service.setShmConfig(omnibinder::ShmConfig(64 * 1024, 64 * 1024));
    runtime.registerService(&service);

    // runtime 不创建线程；业务线程负责驱动 event-loop。
    std::thread runtime_thread([&runtime]() { runtime.start(); });

    while (running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        demo::SensorUpdate msg;
        ...
        service.PublishSensorUpdate(msg);
    }

    runtime.stop();
    runtime_thread.join();
}
```

默认情况下，OmniBinder 的 SHM request/response ring 容量为 `4KB / 4KB`。这适合多数嵌入式控制类 RPC。
如果某个服务存在更大的本机请求或响应数据，可以像上面那样在服务端显式调用 `setShmConfig()` 单独放大。

### 客户端

```cpp
#include "sensor_service.bidl.h"

int main() {
    omnibinder::OmniRuntime runtime;
    runtime.init("127.0.0.1", 9900);

    demo::SensorServiceProxy proxy(runtime); // 只声明；start 后自动连接
    std::thread runtime_thread([&runtime]() { runtime.start(); });

    // 等待 runtime 完成 SM 连接和 proxy 自动连接（示例轮询 isConnected）
    while (!proxy.isConnected()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    bool echo_bool = unwrap(proxy.EchoBool(false));

    int32_t echo_i32 = unwrap(proxy.EchoInt32(32));

    std::string echo_string = unwrap(proxy.EchoString("hello"));

    demo::SensorData latest = unwrap(proxy.GetLatestData());

    demo::ControlCommand cmd;
    cmd.command_type = 1;
    cmd.target = "temperature";
    cmd.value = 30;
    common::StatusResponse resp = unwrap(proxy.SetThreshold(cmd));

    int32_t sensor_count = unwrap(proxy.GetSensorCount());

    proxy.SubscribeSensorUpdate([](const demo::SensorUpdateUpdate& update) {
        if (update.reset || update.snapshot_end || update.removed) return;
        const demo::SensorUpdate& msg = update.value;
        // 收到该 topic 的 keyed latest-only 更新
    });

    proxy.SubscribeAsyncResultReady([](const demo::AsyncResultReadyUpdate& update) {
        if (update.reset || update.snapshot_end || update.removed) return;
        const demo::AsyncResultReady& msg = update.value;
        // 收到异步请求的结果回推
    });

    demo::AsyncRequest req;
    req.request_id = 42;
    req.client_tag = "cpp-client";
    common::StatusResponse ack = unwrap(proxy.RequestLatestDataAsync(req));

    proxy.OnServiceDied([]() {
        // 服务异常退出通知
    });

    while (running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    runtime.stop();
    runtime_thread.join();
}
```

更完整的示例请参考 [examples/](examples/) 目录和 [示例文档](docs/examples.md)。

---

## 架构概览

从职责上看，OmniBinder 可以理解为一层位于多个业务服务之间的**通信桥梁中间件**：

- **向上**为业务模块提供统一的服务化接口
- **向下**屏蔽本机 IPC 与跨机 RPC 的差异
- **横向**把不同服务连接成一个可发现、可调用、可广播的分布式协作网络

```
┌─────────────────────────────────────────────────────┐
│                   ServiceManager                     │
│          (服务注册/发现/心跳/状态关注/话题管理)         │
└──────────┬──────────────────────────┬────────────────┘
           │ TCP (控制通道)            │ TCP (控制通道)
     ┌─────┴──────┐            ┌──────┴─────┐
     │  Service A  │            │  Service B  │
     │ (提供者)     │◄──────────►│ (消费者)     │
     └────────────┘  SHM/TCP    └────────────┘
                    (数据通道)
```

- **控制通道**：所有服务通过 TCP 连接 ServiceManager，完成注册、发现、心跳等
- **数据通道**：服务之间直连通信（同机自动选择 SHM，跨机走 TCP）
- **传输自动选择**：通过 `host_id` 判断是否同机，同机优先使用共享内存

详细架构设计见 [架构文档](docs/architecture.md)。

---

## 运行时与可观测性

当前版本提供以下能力：

- `OmniRuntime` 公共 API 线程安全访问
- ServiceManager 基础重连与控制面状态恢复
- 最小运行时统计：`RuntimeStats / getStats / resetStats`
- 标准化错误日志关键词（便于 grep / 日志平台检索）

建议重点关注的日志关键词：

- `sm_connect_failed`
- `sm_connect_timeout`
- `sm_connection_lost`
- `sm_reconnect_begin`
- `sm_reconnect_success`
- `rpc_timeout`
- `data_connect_failed`
- `data_connect_fallback`

相关测试包括：

- `test_threadsafe_client_and_reconnect`
- `test_runtime_stats`
- `test_error_logging`

---

## 文档

| 文档 | 说明 |
|------|------|
| [架构设计](docs/architecture.md) | 系统架构、组件说明、通信流程、线程模型 |
| [内部实现架构](docs/architecture-internals.md) | 面向二次开发者的内部 runtime、数据流、内存模型说明 |
| [通信协议](docs/protocol.md) | 二进制协议格式、消息类型、序列化规则、通信时序 |
| [API 参考](docs/api-reference.md) | OmniRuntime / Service / Buffer 等核心类的完整 API |
| [内存使用说明](docs/memory-guide.md) | C / C++ 业务侧内存申请/释放规则、生命周期与常见错误 |
| [IDL 规范](docs/idl-specification.md) | `.bidl` 接口定义语法、类型系统、代码生成规则 |
| [Keyed Topic](docs/keyed-topic.md) | 统一 keyed latest-only 模型、快照/周期语义、C++/C 低层 API |
| [ARM 交叉编译指南](docs/cross-compiling-arm.md) | Host/Target 分离构建、ARM 工具链、部署建议 |
| [omni-cli 使用指南](docs/omni-tool-usage.md) | 命令行工具使用说明、JSON 格式支持 |
| [测试说明](docs/testing-guide.md) | 测试用例用途、启动方式、推荐执行方法 |
| [使用示例](docs/examples.md) | 完整的服务端/客户端示例、跨板通信示例 |
| [下游 Sensor/HMI 示例](examples/artifact_examples/README.md) | 使用已构建 `lib` 与 `omni-idlc` 独立构建的 C/C++ 业务示例 |
| [发布特性](RELEASE_FEATURES.md) | 当前版本核心能力、交付内容与适用场景 |
| [变更日志](CHANGELOG.md) | 版本历史、2.0.0 破坏性变更与 1.2.0 → 2.0.0 升级步骤 |
| [性能报告（默认低延迟）](docs/performance-report.md) | `start(0, nullptr)` 忙轮询的 RPC 和话题延迟数据 |
| [性能报告（阻塞模式）](docs/performance-report-blocking.md) | 默认 `start()` 阻塞 event-loop 的延迟数据 |

---

## 项目结构

```
omnibinder/
├── include/omnibinder/            # 公共头文件
├── src/                           # 核心库实现
│   ├── core/                      # OmniRuntime、EventLoop、ConnectionManager 等
│   ├── transport/                 # TCP / SHM 传输实现
│   └── platform/                  # 平台抽象层
├── service_manager/               # ServiceManager 进程
├── tools/
│   ├── omni_idlc/                 # IDL 编译器源码
│   └── omni_cli/                  # 命令行工具源码
├── examples/
│   ├── simple_example/            # 最小快速开始示例（C/C++）
│   ├── all_type_example/          # 完整类型/能力矩阵示例（C/C++）
│   └── artifact_examples/         # 下游独立消费式示例
├── tests/                         # 单元 / 集成 / 性能 / 长稳测试
├── docs/                          # 对外文档
├── RELEASE_FEATURES.md            # 当前版本发布特性文档
└── CMakeLists.txt
```

---

## 环境要求

- **操作系统**: Linux / Windows / 更多平台（详见[平台适配指南](docs/platform-porting.md)）
- **编译器**: GCC 4.8+, Clang 3.4+, MinGW 7.3+, MSVC 2017+（支持 C++11）
- **CMake**: 3.12+
- **外部依赖**: 无

### 平台差异

| 特性 | Linux | Windows |
|------|-------|---------|
| I/O 多路复用 | epoll | IOCP + select |
| 跨进程通知 | eventfd | Named Pipe |
| Unix Domain Socket | AF_UNIX | TCP loopback (127.0.0.1) |
| 共享内存 | POSIX SHM | Named File Mapping |
| 跨进程 SHM | ✅ 完整支持 | ✅ 完整支持 |

---

## 运行测试

```bash
cd build

# 运行全部测试（Linux / Windows（部分不支持） 均支持）
ctest --output-on-failure

# 单独运行性能测试（默认低延迟忙轮询，结果输出到 docs/performance-report.md）
./target/test/test_performance -o ../docs/performance-report.md

# 阻塞模式（低 CPU，结果输出到 docs/performance-report-blocking.md）
./target/test/test_performance --poll-timeout-ms -1 -o ../docs/performance-report-blocking.md
```

> **注意**：可用测试由平台和构建配置决定；Windows 构建会跳过依赖 POSIX/Linux 行为的部分测试。请以 `ctest -N` 的当前输出为准。

---

## License

MIT
