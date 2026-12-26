# OmniBinder Release Features

> 当前版本：2.0.0（2026-12-20）  
> 升级说明与破坏性变更见 [CHANGELOG.md](CHANGELOG.md)。

OmniBinder 是一个面向嵌入式/分布式服务场景、多进程系统以及分布式多板系统的跨平台 IPC/RPC 框架。

产品为复杂业务系统提供统一的服务通信能力，支持本机高性能通信与跨设备网络通信，适用于传感器、控制、算法、网关、HMI、工业控制等场景。

---

## 产品概述

OmniBinder 提供统一的服务化通信模型，用于连接同一设备内的多个服务进程，以及跨板、跨设备的分布式服务节点。

通过统一运行时、服务注册发现机制、IDL 工具链与命令行工具，开发者可以使用一致的方式构建服务端、客户端和业务接口，而不需要分别处理本地 IPC 与跨设备 RPC 的差异。

---

## 核心特性

### 1. 分布式服务调用

支持以下调用模式：

- 同步 RPC
- one-way 调用
- 服务注册与发现
- 接口元数据查询

调用方无需区分本机与远端路径，可通过统一接口完成服务发现与远程调用。

### 2. 发布 / 订阅广播（latest-only 周期状态同步）

支持 topic 模式的**最新状态快照广播**与订阅，适用于：

- 状态广播
- 实时数据推送
- 界面刷新
- 多模块状态同步
- 监控数据分发

发布者与订阅者通过统一机制建立关系，数据面走高效通信路径。所有 topic 都是
`map<key,{version,value}>` 的 latest-only 状态表，没有独立 state 概念：

- IDL 通过 `publishes Topic period <毫秒>;` 声明固定周期；省略或 `period 0` 表示不周期刷新。
  可选 `topic T keyed by uint32|uint64 key_name` 声明多个槽位；无 key topic 固定隐式 key 0。
- 每次 Publish 更新一个 key 并递增该 key 的 `version`，立即发送 delta；Remove 删除存在的 key
  并发送 removed。更新不会重置周期 timer。
- `period > 0` 时定时发送完整当前 key 表的权威快照：`reset + 每个 key 的 snapshot +
  snapshot_end`，每个 key 保持原 version；空表也发送 reset + snapshot_end。
- 新订阅/重连接也会先收到该订阅快照。来源逻辑身份是
  `(publisher_service, instance_id)`，`host_id` 仅端点元数据；各来源独立维护 key/version，
  不跨实例合并或去重。生成 Proxy 对普通 delta/removed 按来源内 per-key version 去重；
  reset 只清该来源基线，随后快照条目以 `snapshot=true` 重新交付用于重建当前表，不计为新 delta。
  生成代码把来源身份、reset/snapshot/snapshot_end/removed/version/value 通过类型化 Update 回调暴露。
- topic 不保证每个 transient 变化都送达，也没有逐条 ack/重试/历史回放；需要逐条可靠处理的
  离散事实属于后续独立的 event QoS1 机制。

### 3. 服务状态 Watch

支持持久服务状态 watch，用于感知目标服务实例上线与离线。

该能力适用于：

- HMI / 上位机
- 控制器
- 网关
- 多服务协作系统

当目标实例注册、注销、崩溃、心跳超时或迁移时，订阅方可收到统一状态事件，用于更新业务状态、进入离线模式或触发恢复流程。

### 4. 逻辑服务实例身份

集群内由 `(service_name, instance_id)` 唯一确定一个逻辑服务实例；`host_id` 只描述当前部署位置，不参与业务寻址。

该能力适用于：

- 单板多实例（例如同一 `SensorService` 分别绑定不同串口 / 传感器）
- 多板同名服务（HMI 按逻辑实例发现与控制，不依赖板卡位置）
- 实例迁移/崩溃重启后以相同逻辑身份接替

提供的能力包括：

- 实例注册与共存：不同 `instance_id` 的同名服务同时在线，各自拥有独立数据面连接
- 实例发现：按服务名枚举全部逻辑实例（含 `instance_id` / `host_id` / `host` / `port`）
- 实例寻址：客户端只绑定 `instance_id` 即可连接；host_id 由 SM 解析
- 实例迁移：同一逻辑实例从新 host 注册时发送旧 offline + 新 online
- 实例级订阅与状态 watch：区分数据来源实例，按逻辑实例感知上下线
- C / C++ 双接口：C++ 提供 `setInstanceId` / `listServiceInstances` / `connectServiceInstance(name, instance_id)` / `setInstance(instance_id)`，C 提供 `omni_service_set_instance_id` / `omni_runtime_list_instances` / `omni_runtime_connect_service_instance` / 生成 Proxy 的 `*_proxy_set_instance_id`

**运行约束**：同一服务名下 `instance_id` 必须**集群内唯一**；相同逻辑身份会被视为同一实例并互相接管（后者顶替）。每台设备仍应具有**唯一 `host_id`**——克隆镜像会共享 `/etc/machine-id`，需在各设备通过 `setHostId()` 设置唯一标识（MAC / 芯片 ID / 序列号），否则 SHM 会误判为同机；host_id 不参与业务逻辑身份。

### 5. 全帧 CRC32C 完整性校验（协议 v2）

2.0.0 将线协议升级为 v2，所有控制面与数据面消息帧统一增加 4 字节帧尾 CRC32C：

- 覆盖范围：帧头（magic/version/type/sequence/length）+ payload，CRC 自身不参与计算；
- 覆盖所有帧类型：注册/发现/心跳/watch/topic 关系/诊断，以及 RPC/响应/单向调用/会话心跳/广播；
- 接收端先校验头部与长度、收齐整帧并验证 CRC，通过后才解析 payload 与业务分发；
- CRC 失败帧直接丢弃并记录日志；流式与成帧传输均跳过坏帧继续读取后续帧；无法确认帧边界时关闭连接并由重连恢复；
- CRC32C 仅用于发现偶然的数据错乱（位翻转、内存/共享内存/拷贝异常等），不提供身份认证、防篡改或加密；
- 协议 v2 与 1.x **不兼容**，升级必须同时更新全部服务、ServiceManager、库与工具。

---

## 混合传输模型

OmniBinder 采用混合传输模型：

- **本机优先 SHM**：同一设备内优先使用共享内存，以获得更低延迟和更高吞吐
- **跨机 TCP**：在跨设备、跨板场景下使用 TCP 建立统一调用路径

这一模型使业务层可以使用统一的调用方式，而底层根据部署关系自动选择更合适的传输路径。

---

## 控制面与数据面分离架构

OmniBinder 采用控制面与数据面分离架构：

### 控制面

由 ServiceManager 负责：

- 服务注册
- 服务发现
- topic 关系维护
- 服务状态 watch 管理

### 数据面

负责：

- RPC 请求 / 响应
- topic 数据传输
- SHM / TCP 具体承载

这一架构既保证了统一管理，又避免了所有业务数据都绕经中心节点带来的性能限制。

---

## 开发与集成能力

### 统一运行时接口

产品提供统一运行时接口 `OmniRuntime`，支持：

- runtime 初始化
- 服务注册
- 服务发现
- RPC 调用
- topic 订阅与发布
- 服务状态 watch

对外提供线程安全公共 API，便于接入多线程业务系统。

### IDL 与代码生成

产品支持通过 `.bidl` 定义接口与数据结构，并通过 `omni-idlc` 自动生成 C / C++ 接入代码。

支持的 IDL 要素包括：

- `package`
- `import`
- `struct`
- `service`
- `topic`
- `publishes`

通过代码生成可自动获得：

- C++ Stub / Proxy
- C Stub / Proxy
- 数据结构编解码能力

### C / C++ 双栈支持

产品同时支持：

- 原生 C++ 集成
- 纯 C 集成

适合现代 C++ 业务系统，也适合现有 C 项目与嵌入式控制组件接入。

---

## 工具链支持

### omni-idlc

用于将 `.bidl` 接口定义转换为可直接接入业务工程的 C / C++ 代码。2.0.0 支持 `publishes <Topic> period <毫秒>` 周期发布声明（`period` 不参与 IDL 兼容性哈希），并同步更新生成的发布声明与订阅回调模式参数。

### omni-cli

提供命令行调试与查询能力，支持：

- 服务列表查询
- runtime/PID 查询
- 服务详情查询
- 接口信息查询
- 远程方法调用
- `pre-code`：根据在线实例与 IDL 自动生成可直接复制、修改参数后执行的完整 `call` 命令与 JSON 参数模板
- 按 PID 设置 runtime 日志级别（`log-set`，兼容别名 `log set`）
- 按 PID watch IDL 业务接口输入/输出
- 订阅 topic 并逐条输出 JSON（`sub`，兼容别名 `subscribe`）

2.0.0 的 CLI 选项统一为短而直观的长选项：`--ip` / `--port` / `--idl` / `--id` / `--pid` / `--level` / `--filter`，移除了旧 `-h/--host`、`-p`、`--instance-id`、`--host-id` 及冗余的 `--host` 实例寻址参数；`host_id` 仅作为 list/info 展示和内部传输元数据保留。中文 `--help` 按示例、命令、选项、说明分组展示。

---

## 稳定性与恢复能力

产品当前已具备以下能力：

- ServiceManager 基础重连路径
- 控制面恢复主链路
- 长稳运行验证链路
- 断连恢复验证链路

这使产品能够支持持续集成、联调验证和业务系统接入。

---

## 下游独立集成示例

产品提供独立下游示例：

- `examples/artifact_examples/`

该示例展示了如何在独立业务工程中：

- 使用安装产物接入 OmniBinder
- 通过 `find_package(OmniBinder REQUIRED)` 进行链接
- 使用 `omni-idlc` 进行接口代码生成
- 实现服务端与客户端
- 完成 RPC、pub/sub、服务状态 watch 接入

示例同时提供：

- C++ 版本
- C 版本

适合作为客户接入与业务工程落地参考。

---

## 交付内容

本次交付包含：

- 核心运行时库
- ServiceManager
- SHM / TCP 传输能力
- IDL 编译器 `omni-idlc`
- 命令行工具 `omni-cli`
- C / C++ 头文件与运行时接口
- 测试与示例
- 完整文档
- 下游独立集成示例

---

## 适用场景

产品适用于以下场景：

- 单板多进程系统
- 多板分布式系统
- 传感器 / 算法 / 控制模块协作系统
- HMI / 上位机 / 网关系统
- 工业控制与设备管理系统
- 需要统一服务调用、状态广播与服务状态感知的业务系统

---

## 产品价值

OmniBinder 为客户提供：

- 统一的分布式 IPC/RPC 通信模型
- 面向本机与跨设备场景的一致调用体验
- 基于 SHM 的本机高性能通信能力
- 基于 TCP 的跨设备统一调用能力
- 可通过 IDL 驱动开发的接口定义方式
- 面向 C / C++ 的双栈接入能力
- 可直接参考的下游业务集成示例

这使其既可以作为通信基础设施，也可以作为业务系统快速集成与持续演进的基础平台。
