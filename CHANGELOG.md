# Changelog

OmniBinder 版本变更记录。版本号遵循语义化版本；协议版本独立标识线协议兼容性。

## Unreleased

### Breaking

- **topic 统一为 keyed latest-only 模型，不保留兼容层**：删除独立 state 语法/API、`$state$` 命名空间和旧 raw topic 用户 API。
- `OmniRuntime` 的 topic 数据接口改为 `publishTopicKey` / `removeTopicKey` / `subscribeTopicKey` / `unsubscribeTopicKey`；删除 `broadcast(topic_id, data)` / `omni_runtime_broadcast` 公开兼容入口。`TopicKeyedUpdate`、`TopicKeyedCallback` 与 `TopicFlag` 暴露 `publisher_service`/`instance_id` 来源身份、epoch/key/version/reset/snapshot/snapshot_end/removed；`host_id` 仅端点元数据，不参与来源键/去重/reset。
- 删除 `TopicCallbackMode`、`TopicCallback`、`TopicSourceCallback`、独立 `publishState`/`removeState`/`subscribeState`/`unsubscribeState` 与 C 侧旧 callback-mode/state API；C 端使用 `omni_topic_keyed_callback_t`、`OMNI_TOPIC_FLAG_*` 和 `omni_runtime_*_topic_key`。
- 所有 topic 使用同一存储 `map<key,{version,value}>`；无 key topic 固定 key=0。`period > 0` 定时发送完整 key 表权威快照（reset + 所有 snapshot + snapshot_end），保持每 key 原 version，且 publish/remove 不重置周期 timer；空表也发送 reset + snapshot_end。
- IDL 恢复只有 `topic`：新增可选后缀 `topic X keyed by uint32|uint64 key_name`；key 类型只支持 uint32/uint64，key 不属于 value 布局。topic hash 加入 `unkeyed` 或 `keyed + key 类型`，不含 key 参数名。
- 所有 topic 的 C++ 生成接口改为 Update/Callback + Stub `PublishX`/`RemoveX` + Proxy `SubscribeX`/`UnsubscribeX`；删除 `BroadcastX`、`SubscribeX(mode, cb)`、`WithSource`、`Instance`。C 生成对应 Update/flags/callback、publish/remove、proxy subscribe/unsubscribe，删除 `*_broadcast_*` 与 mode 参数。生成 Proxy 按 `(publisher_service, instance_id)` 隔离来源与 per-key version 去重；`Update` 暴露 `publisher_service`/`instance_id`。生成代码对 key 名做标识符隔离（包括完全限定 topic hash 引用），并拒绝与固定 Update 成员、`<Topic>Update` 类型名冲突、C/C++ 关键字（含替代关键字）或会触发预处理宏展开的 key 名（公共/标准宏、生成 C 的 TOPIC 宏等；普通全大写业务名如 `ID` 合法）。订阅请求发出后若失败会完整回滚本次新建的控制面登记与数据面绑定；同 selector 已有订阅时失败只保留旧订阅，不误删旧回调。已有工程必须用新版 `omni-idlc` 重新生成并改调用点。

### Added

- **固定共享 RPC 回调线程池（可选）**：`OmniRuntime::setWorkerThreads(N)` / `omni_runtime_set_worker_threads()` 可在 `start()` 前启用固定 N 个共享 worker（运行期不扩容）；启用后所有本地服务的 `onInvoke` / `onInvokeOneWay` 在固定池中按主流 RPC 语义**完全并发执行**，同一服务/同一方法也可能同时执行，**业务实现者必须保证回调线程安全（强约束）**；owner 线程只做 I/O/控制面/心跳/timer/响应发送；回调内允许同步调用其它服务/方法（占用当前 worker，如 `A.a -> B.a -> A.b`，需要足够 worker）；默认 0 保持原 owner 内联执行。
- 所有 RPC 回调共享唯一一个全局有界队列，等待队列长度由 `setWorkerQueueLimit(Q)` / `omni_runtime_set_worker_queue_limit()` 控制（不含正在执行，默认 64，0 表示不排队；全局最多 N + Q 个在途）；队列满时带响应 RPC 返回 `ERR_BUSY (-504)`，one-way 丢弃并记录日志；不按服务/订阅建独立队列。
- `EventLoop` 增加内部投递队列：一方面使 worker 回调结果在 owner reply-wait 嵌套轮询期间也能被处理；另一方面 worker 回调内发起的 runtime API 以内部任务进入 owner，使 `A.a -> B.a -> A.b` 这类同 runtime 跨服务/跨方法同步回调链可在嵌套等待中推进，同时仍保持外部线程用户 pending API functor 在 reply wait 期间不执行的既有语义。
- 完全并发且不按方法加锁；`unregisterService()` 遇到该服务仍有在途/排队 worker 回调时返回 `ERR_BUSY`；`stop()` 丢弃未开始排队任务并等待正在执行的回调返回后回收 Service/entry；worker 回调内发起的 runtime API 使用内部投递队列，使 owner 在嵌套 waitForReply 期间仍可推进 `A.a -> B.a -> A.b` 等同 runtime 同步调用链。

- **IDL 支持多文件共用同一 package**：`package` 作为逻辑作用域可由多个 `.bidl` 文件片段组成；同包文件之间可 `import` 定义文件，同包 import 不创建新命名空间，类型仍以短名引用。
- 编译器 `omni-idlc` 支持一个或多个输入文件、同包 AST 合并、`--no-import-generation` 与 `--output-basename=<name>`；多文件包统一生成一份 `<package>.bidl.h/.cpp`（C 为 `<package>.bidl_c.h/.c`），单文件包保持原输出名。
- 语义校验增加文件级 import 可见性：同包跨文件引用类型/发布 topic 但未 import 定义文件时报错并指出文件；跨文件重复声明报错并列出冲突来源文件。
- `omnic_generate()` 在 CMake 配置期按 `package` 分组，同包多文件只调用一次生成器；要求 `FILES` 显式列出所有包文件，避免依赖隐式生成。
- 新增多文件同包解析、校验、代码生成、可执行程序与下游 CMake 构建测试。
- **IDL 新增 `enum` 与 tagged union**：enum 支持可选底层整数类型（默认 int32，支持 int8～uint32）、显式/自动递增值、负数与范围校验；union 必须绑定含 0 值成员的 enum，分支覆盖所有值类型（含数组、struct/topic、嵌套 union），提供按值环/重复/非法 tag 等语义校验与跨文件 import 可见性检查。
- **生成 C++11 RAII union 与 C tagged union 完整 API**：C++ 使用 `std::aligned_storage`/placement new 管理活跃分支，生成拷贝/移动/析构、`clear/tag/is_*/get_*/emplace_*/set_*`、`serialize/deserialize`；C 生成 `pkg_Union_init/destroy/copy/clear/is_*/set_*/tag_name/serialize/deserialize` 与 enum 整数 typedef/常量，支持 `array<enum>`、`array<union>` 与 union 嵌套。C 生成的 struct/topic/union/array 均生成 `*_copy` 深拷贝，`*_serialize` 统一返回 int（1/0），逐层传播嵌套失败，并通过 `omni_buffer_write_ok()` 检测底层写入失败；setter 先深拷贝再替换旧分支（自别名安全）。
- **omni-cli JSON/工具链支持 enum/union**：enum 接受名称或整数、已知值输出名称/未知值保留数字；union JSON 为单键对象或 `{}`（Unset），多键/未知分支报错；`type_resolver`、`type_codec`、`pre-code`、`sub`/`watch` 解析路径同步支持。枚举 type hash 不含值列表，union hash 包含绑定 enum 与分支签名。
- **enum/union 打磨与边界修复**：C++ union 改用全限定枚举类型，修复 enum 或 union 命名为 `Tag` 时生成的代码无法编译；C++ union API 清理为 `get_<branch>()` 受检指针、`emplace_<branch>()` 显式默认激活、按值 `set_<branch>(T)` 移动接管，移除隐式激活与返回共享静态默认值的旧访问器；每个 enum 必须声明值 0 成员，默认构造与 C `memset _init` 始终得到合法枚举值且不依赖声明顺序；union tag 支持 `MEMBER`、`Enum.MEMBER`、`pkg.Enum.MEMBER`/`pkg.MEMBER` 限定形式并校验限定前缀；idlc 检测 C 枚举常量名跨声明/大小写折叠碰撞并给出双方来源。
- **C 深拷贝引擎与事务化序列化**：所有生成 C 复合类型统一生成 `int *_copy(dst, src)`，逐字段分配/复制并失败清理；union 复合分支 setter 统一使用临时对象 `_init + _copy`，移除临时 Buffer 和 serialize/deserialize 拷贝路径，纯标量/enum/普通 struct/topic 退化为普通赋值。C 生成 `*_serialize` 失败时通过新增 `omni_buffer_write_position()`/`omni_buffer_set_write_position()` 回滚写游标，保持调用前缓冲前缀。
- **统一 keyed topic 运行时与生成封装（C++/C）**：topic 的 key 表独立 latest-only、per-key version/epoch、初始/周期快照、单 key 更新/删除/重连快照、严格 IDL hash；C++/C 类型化 Update/Callback 与 Publish/Remove/Subscribe/Unsubscribe 完整接入；来源逻辑身份按 `(publisher_service, instance_id)` 隔离；统一快照构造/发送并在 TCP 半写时断连恢复；删除公开 broadcast 兼容入口；新增 keyed topic 解析/校验/hash、key 名冲突编译、多实例 C/C++ Proxy 与生成运行集成测试。

### 验证

- 多文件同 package IDL 覆盖：import 闭包合并、未 import 同包定义报错、跨文件重复声明报错并列出文件、单文件/多文件输出命名、C/C++ 生成、CMake 分组与下游构建。
- 固定 worker 池覆盖：慢 RPC/one-way 不阻塞其他服务 RPC、同服务同方法并发执行、`A.a -> B.a -> A.b` 跨服务/跨方法同步调用链（含同 runtime self-proxy 嵌套等待）、全局队列上限 `ERR_BUSY`、在途回调时注销拒绝、`stop()` 等待回调完成；ASan/UBSan 与 TSan 回归无报告。
- 同一个 `OmniRuntime` 注册包内两个不同名服务并由生成的 Proxy 调用成功的集成测试（`test_multi_file_package`）。
- Release 全量 CTest、ASan/UBSan 与 TSan 定向回归通过（无 sanitizer 报告）。

## 2.0.0 - 2026-12-20

### 破坏性变更（升级前必读）

- **线协议升级到 v2**：所有消息帧尾部新增 4 字节 CRC32C，覆盖帧头与 payload。v2 与 1.x **不兼容**，ServiceManager、所有服务端/客户端、库和工具必须整体升级。
- **广播改为 latest-only 周期状态同步**：
  - `MSG_BROADCAST` payload 增加发布者 `epoch`（64 位）与 `sample_seq`（64 位）；
  - 订阅端按发布者逻辑实例独立维护 `epoch/seq`；旧 `seq` 丢弃，同 `seq` 仅 `EveryFrame` 回调，`epoch` 变化重置基线；
  - 广播 payload 必须是完整的最新状态快照；逐条事件/命令不应依赖 latest-only 广播送达。
- **公共 C++ API 签名变更（不保留旧签名）**：
  - `Service::declarePublishedTopic(topic_name, idl_hash, period_ms)`；`PublishedTopicInfo` 增加 `period_ms`；
  - `OmniRuntime::publishTopic(topic_name, idl_hash, period_ms)`；
  - 所有 `OmniRuntime::subscribeTopic(...)` 原函数增加 `TopicCallbackMode mode` 参数；
  - 新增 `enum class TopicCallbackMode : uint8_t { EveryFrame = 0, OnChange = 1 }`。
- **公共 C API 签名变更**：
  - `omni_service_add_topic(svc, topic_name, idl_hash, period_ms)`；
  - `omni_runtime_publish_topic(runtime, topic_name, idl_hash, period_ms)`；
  - `omni_runtime_subscribe_topic(runtime, topic_name, expected_idl_hash, mode, callback, user_data)`；
  - 新增 `omni_topic_callback_mode_t`：`OMNI_TOPIC_CALLBACK_EVERY_FRAME` / `OMNI_TOPIC_CALLBACK_ON_CHANGE`。
- **IDL 工具链与生成代码变更**：新增 `publishes <Topic> period <N>;` 语法；重新生成的 C/C++ Stub/Proxy 会按新签名登记周期、暴露 `TopicCallbackMode` 参数。已有工程必须用 `omni-idlc` 2.0 重新生成代码并重新编译。
- **omni-cli 命令和选项调整**：
  - 新选项：`--ip`（ServiceManager 地址）、`--port`、`--idl`、`--id`（逻辑 `instance_id`）、`--pid`、`--level`、`--filter`、`-h/--help`；
  - 移除旧 `-h/--host`、`-p`、`--instance-id`、`--host-id`，不再保留旧选项别名；
  - 移除冗余 `--host` 寻址参数；`host_id` 仅作为 list/info 展示与内部传输元数据；
  - `subscribe` 的正式名称为 `sub`（`subscribe` 保留兼容别名）；`log set` 改为 `log-set`（`log set` 保留兼容别名）；
  - 帮助信息改为中文分组、每条说明单行展示。
- **版本号**：项目版本由 1.2.0 提升到 2.0.0；共享库 `SOVERSION` 为 2（`libomnibinder.so.2.0.0`），CMake 包配置版本为 2.0.0。

### 新增能力

- `omni-cli pre-code <service> <method>`：连接在线实例解析方法元数据，根据 IDL 递归生成结构体/数组/标量参数模板（数组默认一个示例元素，不可 JSON 编码的数组元素回退 `[]`），输出一行可直接复制修改执行的完整 `call` 命令；`bytes` 直接字段无法用 JSON 模式编码时明确报错。
- 周期发布策略：IDL `publishes Topic period N;`（毫秒，省略或 0 只发一次）；应用广播立即发送并重置周期定时器，周期到期重发缓存快照且 `seq` 不变；服务注销/runtime 关闭时取消定时器并清理状态，SM 重连恢复保留既有 `epoch/seq`/缓存。
- 订阅回调模式：`EveryFrame` 每帧回调（含同 `seq` 周期重发）；`OnChange` 仅在 `epoch` 变化或 `seq` 更新时回调；每条订阅独立维护来源状态，后加入订阅者可在下一周期帧收到当前最新值。
- 全帧 CRC32C：覆盖控制面与数据面全部消息类型；损坏帧丢弃并继续解析后续帧，帧边界不可信时断连重连。
- 完整中文/英文 `omni-cli` 指南与 `pre-code` 示例，协议/IDL/API 文档同步更新。

### 验证

- Release 全量 CTest 37/37 通过（含新增帧完整性、订阅过滤、真实 TCP 控制面/数据面 CRC 坏帧恢复、周期广播/重置与 IDL period/代码生成测试）。
- ASan/UBSan 与 TSan 定向核心/新增测试通过，无 sanitizer 报告。
- 使用真实 ServiceManager 与示例服务完成 `pre-code` 生成命令、修改执行、`sub` 订阅、`log-set` 及旧选项拒绝的端到端验证。
- 在全新构建目录重新配置/编译/安装，并用安装产物验证独立 C/C++ 下游示例工程（`find_package(OmniBinder 2.0.0)`）。

### 1.2.0 → 2.0.0 升级步骤

1. 同时升级所有设备的 `libomnibinder`、`ServiceManager`、`omni-idlc`、`omni-cli`，不要与 1.x 混跑；
2. 用 2.0 的 `omni-idlc` 重新生成全部 C/C++ Stub/Proxy 并重新编译；
3. 更新调用点：发布声明/手动发布传入 `period_ms`，订阅传入 `EveryFrame` 或 `OnChange`；
4. 评估广播语义：确认每个 topic 的 payload 是完整最新状态；事件/命令迁移到 RPC 或可靠通道；
5. 若使用脚本封装 `omni-cli`，按新选项与命令名更新；旧 `--host` / `-p` / `--instance-id` / `--host-id` 会被拒绝。

## 1.2.0 - 2026-11-02

- 多实例逻辑身份 `(service_name, instance_id)`、服务状态 watch、运行时级会话心跳与超时协商。
- 统一 `init/start/stop` 生命周期，`start()` 支持轮询间隔与 tick 回调。
- 生成代码回归简单 owned 模型，统一 C 字符串，C API 完善动态库/示例；`omni-cli` 支持实例选择、诊断与 JSON I/O。
- 详细能力见 `release_1.2.0` 标签及该版本文档。

## 1.1.0 - 2026-07-19

- 量产就绪安全性加固、线程安全/生命周期与资源清理修复。

## 1.0.0 - 2026-07-06

- 首个发布版本：ServiceManager、RPC、发布订阅、SHM/TCP、IDL 工具链与 C/C++ API。
