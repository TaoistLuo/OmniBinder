# OmniBinder IDL 语法规范

中文 | [English](idl-specification.en.md)

## 1. 概述

OmniBinder IDL（Interface Definition Language）使用类 protobuf 风格的语法来定义服务接口、
数据结构和广播话题。IDL 文件扩展名为 `.bidl`，通过 `omni-idlc` 编译器生成 C 和 C++ 代码。

## 2. 文件结构

一个 `.bidl` 文件的基本结构：

```
// 文件注释

package <包名>;

import "path/to/dependency.bidl";   // 可选，导入其他 IDL 文件

// 结构体定义
struct <名称> {
    <类型> <字段名>;
    ...
}

// 话题定义
topic <名称> {
    <类型> <字段名>;
    ...
}

// 服务定义
service <名称> {
    <返回类型> <方法名>(<参数类型> <参数名>);
    ...
    publishes <话题名>;
    ...
}
```

### 2.1 导入声明（import）

`import` 语句必须出现在 `package` 声明之后、任何类型定义之前。

#### 2.1.1 语法

```
import "<路径>";
```

#### 2.1.2 路径解析规则

- **相对路径**：相对于当前 `.bidl` 文件所在目录解析
  ```
  import "common_types.bidl";          // 同目录
  import "../shared/common.bidl";      // 上级目录
  import "sub/types.bidl";             // 子目录
  ```
- **绝对路径**：直接使用指定的绝对路径
  ```
  import "/opt/idl/common_types.bidl"; // 绝对路径
  ```

#### 2.1.3 跨包类型引用

导入文件后，使用 `包名.类型名` 语法引用被导入包中的类型：

```
package demo;

import "common_types.bidl";   // common_types.bidl 中 package 为 common

struct MapData {
    common.Point center;       // 跨包引用：包名.类型名
    float32 zoom_level;
}

service MapService {
    common.StatusResponse UpdateLocation(common.Point p);
}
```

#### 2.1.4 代码生成映射

跨包类型在生成代码中的映射：

| IDL 类型 | C++ 生成代码 | C 生成代码 |
|----------|-------------|-----------|
| `common.Point` | `common::Point` | `common_Point` |
| `common.StatusResponse` | `common::StatusResponse` | `common_StatusResponse` |

生成的头文件会自动包含被导入包的生成头文件（按该包的输出基名解析；同包片段合并后不会 include 自身）：

- C++: `#include "common.bidl.h"`（`common.bidl` 为被导入包的输出基名，规则见 2.1.6）
- C: `#include "common.bidl_c.h"`

#### 2.1.5 规则与限制

- 不允许循环导入（A import B，B import A；同包片段之间也不允许循环 import）
- 同一文件不会被重复加载（多个文件 import 同一依赖时只解析一次）
- **同一个 package 可以拆分为多个 `.bidl` 文件**：多个文件声明相同 `package` 时视为同一逻辑包的片段，合并后共享同一作用域与生成命名空间
- 同包文件之间引用类型时必须显式 `import` 定义该类型的文件；同包 import 不会创建新包/新命名空间，类型仍直接使用短名（无需 `pkg.` 前缀）
- 编译器只按“显式输入文件 + 递归 import 闭包”加载文件，**不会按 package 名扫描目录或自动收集同包其它文件**
- 需要完整生成一个多文件包时：提供一个包入口 `.bidl` import 全部片段，或在 `omni-idlc` / `omnic_generate(FILES ...)` 中显式列出该包全部文件
- 默认情况下，编译主文件时其 import 闭包中所有包也会生成代码；`--no-import-generation` 可只生成显式列出的包（CMake 集成使用此模式，要求 `FILES` 列出全部包文件）
- 单文件包输出名保持 `<file_basename>.h/.cpp`；多文件包统一生成一份 `<package>.bidl.h/.cpp`（C 为 `<package>.bidl_c.h/.c`），可用 `--output-basename=<name>` 覆盖

#### 2.1.6 多文件同包示例

```idl
// common_types.bidl
package demo;
struct SensorData { int32 sensor_id; float64 temperature; }
```

```idl
// sensor_service.bidl
package demo;
import "common_types.bidl";

service SensorService {
    SensorData GetLatestData();
}
```

```idl
// control_service.bidl
package demo;
import "common_types.bidl";

service ControlService {
    void ResetSensor(int32 sensor_id);
}
```

```idl
// demo.bidl —— 包入口：显式 import 全部片段，闭包完整
package demo;
import "common_types.bidl";
import "sensor_service.bidl";
import "control_service.bidl";
```

```bash
omni-idlc --lang=cpp --output=generated idl/demo.bidl
# 生成 generated/demo.bidl.h/.cpp（namespace demo 同时包含两个 service 与全部 struct）
```

也可以在命令行显式列出同一包的全部文件（等价于声明完整集合）：

```bash
omni-idlc --lang=cpp --output=generated --no-import-generation \
  idl/common_types.bidl idl/sensor_service.bidl idl/control_service.bidl
```

同包跨文件使用类型但未 import 定义文件时，编译器报错并指出文件与缺失的 import。

## 3. 词法规则

### 3.1 注释

```
// 单行注释

/* 多行注释
   可以跨越多行 */
```

### 3.2 标识符

- 由字母、数字、下划线组成
- 必须以字母或下划线开头
- 区分大小写
- 推荐命名风格：
  - 结构体/服务/话题名：PascalCase（如 `SensorData`）
  - 字段名/方法名：snake_case（如 `sensor_id`）或 camelCase（如 `sensorId`）

### 3.3 关键字

以下为保留关键字，不能用作标识符：

```
package  import   struct  service  topic  publishes
bool     int8     uint8   int16    uint16
int32    uint32   int64   uint64
float32  float64  string  bytes   void
array
```

## 4. 类型系统

### 4.1 基础类型

| IDL 类型 | 说明 | C 类型 | C++ 类型 | 大小 |
|----------|------|--------|----------|------|
| `bool` | 布尔值 | `uint8_t` | `bool` | 1 byte |
| `int8` | 有符号8位整数 | `int8_t` | `int8_t` | 1 byte |
| `uint8` | 无符号8位整数 | `uint8_t` | `uint8_t` | 1 byte |
| `int16` | 有符号16位整数 | `int16_t` | `int16_t` | 2 bytes |
| `uint16` | 无符号16位整数 | `uint16_t` | `uint16_t` | 2 bytes |
| `int32` | 有符号32位整数 | `int32_t` | `int32_t` | 4 bytes |
| `uint32` | 无符号32位整数 | `uint32_t` | `uint32_t` | 4 bytes |
| `int64` | 有符号64位整数 | `int64_t` | `int64_t` | 8 bytes |
| `uint64` | 无符号64位整数 | `uint64_t` | `uint64_t` | 8 bytes |
| `float32` | 32位浮点数 | `float` | `float` | 4 bytes |
| `float64` | 64位浮点数 | `double` | `double` | 8 bytes |
| `string` | 字符串 | `char*` + `uint32_t` | `std::string` | 变长 |
| `bytes` | 字节数组 | `uint8_t*` + `uint32_t` | `std::vector<uint8_t>` | 变长 |

### 4.2 数组类型

使用 `array<T>` 语法定义数组：

```
struct Example {
    array<int32>      ids;          // 整数数组
    array<string>     names;        // 字符串数组
    array<SensorData> sensors;      // 结构体数组
}
```

| IDL 类型 | C 类型 | C++ 类型 |
|----------|--------|----------|
| `array<T>` | 数组结构体（`T* data` + `uint32_t count`；`string`/`bytes` 元素额外带 `uint32_t* lens`） | `std::vector<T>` |

### 4.3 自定义结构体类型

在同一个 package 内定义的 struct 可以作为字段类型使用：

```
struct Point {
    float32 x;
    float32 y;
}

struct Line {
    Point start;    // 使用自定义结构体作为字段类型
    Point end;
}
```

**限制**：不支持循环引用（结构体 A 包含 B，B 又包含 A）。

## 5. 结构体定义（struct）

### 5.1 语法

```
struct <名称> {
    <类型> <字段名>;
    <类型> <字段名>;
    ...
}
```

### 5.2 示例

```
struct SensorData {
    int32   sensor_id;
    float64 temperature;
    float64 humidity;
    int64   timestamp;
    string  location;
    bytes   raw_data;
}

struct DeviceInfo {
    string          name;
    string          model;
    uint32          firmware_version;
    array<string>   capabilities;
}
```

### 5.3 生成的 C++ 代码

```cpp
namespace demo {

struct SensorData {
    int32_t sensor_id;
    double temperature;
    double humidity;
    int64_t timestamp;
    std::string location;
    std::vector<uint8_t> raw_data;

    SensorData();  // 默认构造函数（所有字段零初始化）

    // 序列化到 Buffer
    bool serialize(omnibinder::Buffer& buf) const;

    // 从 Buffer 反序列化
    bool deserialize(omnibinder::Buffer& buf);
};

} // namespace demo
```

### 5.4 生成的 C 代码

```c
typedef struct demo_SensorData {
    int32_t sensor_id;
    double temperature;
    double humidity;
    int64_t timestamp;
    char* location;          /* NUL-terminated */
    uint8_t* raw_data;       /* bytes: length required */
    uint32_t raw_data_len;
} demo_SensorData;

/* 初始化（零初始化所有字段） */
void demo_SensorData_init(demo_SensorData* self);

/* 释放动态分配的内存 */
void demo_SensorData_destroy(demo_SensorData* self);

/* 序列化（返回值通过 out 参数/缓冲区传递） */
void demo_SensorData_serialize(const demo_SensorData* self,
    omni_buffer_t* buf);

/* 反序列化 */
int demo_SensorData_deserialize(demo_SensorData* self,
    omni_buffer_t* buf);
```

## 6. 话题定义（topic）

话题用于广播/订阅模式，定义广播消息的数据结构。

### 6.1 语法

```
topic <名称> {
    <类型> <字段名>;
    ...
}
```

### 6.2 示例

```
topic SensorUpdate {
    SensorData data;
    int64      publish_time;
}

topic SystemAlert {
    int32  alert_level;
    string message;
    string source;
}
```

### 6.3 说明

- topic 在序列化层面与 struct 完全相同
- topic 的特殊之处在于它会在 service 中通过 `publishes` 声明
- 每个 topic 会生成唯一的 topic_id（`fnv1a_32(topic_name)`）；C++ 端同时生成 `TOPIC_ID` / `TOPIC_IDL_HASH` 静态常量，C 端生成 `<pkg>_<Topic>_TOPIC_ID` / `<pkg>_<Topic>_TOPIC_IDL_HASH` 宏
- C 端生成的 `<pkg>_<Topic>_init()` 通过 `memset` 将全部字段零初始化

## 7. 服务定义（service）

### 7.1 语法

```
service <名称> {
    // 方法定义
    <返回类型> <方法名>(<参数类型> <参数名>);

    // 无参数方法
    <返回类型> <方法名>();

    // 无返回值方法（单向调用）
    void <方法名>(<参数类型> <参数名>);

    // 声明发布的话题（period 可选，单位毫秒；省略或 0 表示只发一次）
    publishes <话题名> [period <周期毫秒数>];
}
```

### 7.2 示例

```
service SensorService {
    // 请求-响应方法
    StatusResponse SetThreshold(ControlCommand cmd);
    SensorData     GetLatestData();

    // 单向调用（无返回值）
    void ResetSensor(int32 sensor_id);

    // 声明发布的话题：SensorUpdate 每 100ms 周期刷新最新快照；SystemAlert 只发一次
    publishes SensorUpdate period 100;
    publishes SystemAlert;
}
```

### 7.3 周期发布说明

- `publishes <话题名> period <N>;` 中 `N` 为非负十进制整数（单位 ms，最大 `4294967295`）。
- `N == 0` 或省略 `period`：只发一次——应用每次调用广播立即发送一帧并递增样本 `seq`，不做周期重发。
- `N > 0`：应用调用广播时更新最新快照缓存、递增 `seq` 并立即发送，同时把周期定时器重置为从本次调用起算 `N` 毫秒；应用静默一个周期后由 owner event-loop 定时器重发同一份缓存快照，`seq` 不变，之后每 `N` 毫秒继续刷新。
- 周期属于发布策略，不参与 IDL 兼容性哈希；修改周期不需要重建协议布局。
- 广播为 latest-only 语义：payload 应是完整的最新状态快照，而不是增量补丁或逐条事件。

### 7.4 方法规则

- 每个方法最多一个参数（如需多个参数，定义一个 struct 包装）
- 返回类型可以是 `void`（单向调用，不等待响应）
- 返回类型可以是基础类型或自定义 struct
- 参数类型可以是基础类型或自定义 struct

### 7.5 生成的 C++ 代码 — Stub（服务端骨架）

```cpp
namespace demo {

class SensorServiceStub : public omnibinder::Service {
public:
    SensorServiceStub();
    virtual ~SensorServiceStub();

    // ---- 用户需要实现的纯虚函数 ----
    virtual StatusResponse SetThreshold(const ControlCommand& cmd) = 0;
    virtual SensorData GetLatestData() = 0;
    virtual void ResetSensor(int32_t sensor_id) = 0;

    // ---- 广播方法（框架提供） ----
    void BroadcastSensorUpdate(const SensorUpdate& msg);
    void BroadcastSystemAlert(const SystemAlert& msg);

    // ---- 接口信息（框架使用） ----
    const omnibinder::InterfaceInfo& interfaceInfo() const override;

protected:
    // 框架内部调用，分发请求到对应方法
    // 返回 0 表示成功，非 0 表示错误码
    int onInvoke(uint32_t method_id,
                 const omnibinder::Buffer& request,
                 omnibinder::Buffer& response) override;
};

} // namespace demo
```

> Stub 会在 `onStart()` 中把 `publishes` 声明登记为 pending topic；
> runtime 在 `start()` 连接 SM 成功后统一发布。业务只需 `registerService()`，
> 不需要也不应再调用 `Publish<主题>()`。`Broadcast<主题>(msg)` 仍用于发送具体消息。

### 7.6 生成的 C++ 代码 — Proxy（客户端代理）

```cpp
namespace demo {

class SensorServiceProxy : public omnibinder::ServiceProxyBase {
public:
    explicit SensorServiceProxy(omnibinder::OmniRuntime& runtime)
        : ServiceProxyBase(runtime, "SensorService") {}
    ~SensorServiceProxy() {}

    // ---- 远程调用方法 ----
    int SetThreshold(const ControlCommand& cmd, StatusResponse& out);
    int GetLatestData(SensorData& out);
    void ResetSensor(int32_t sensor_id);

    // ---- 订阅广播话题 ----
    // 服务级：订阅 "SensorService" 发布的该话题全部实例，回调不带来源
    void SubscribeSensorUpdate(
        const std::function<void(const SensorUpdate&)>& callback);
    // 服务级：同上，但回调携带发布者实例身份（host_id + instance_id）
    void SubscribeSensorUpdateWithSource(
        const std::function<void(const std::string& host_id,
                                 const std::string& instance_id,
                                 const SensorUpdate&)>& callback);
    // 实例级：仅订阅指定逻辑实例，回调携带来源实例身份
    void SubscribeSensorUpdateInstance(
        const std::string& instance_id,
        const std::function<void(const std::string&, const std::string&,
                                 const SensorUpdate&)>& callback);
    void SubscribeSystemAlert(
        const std::function<void(const SystemAlert&)>& callback);

    // setInstance(instance_id)/connect(instance_id)/disconnect()/
    // isConnected()/OnServiceDied() 等由 ServiceProxyBase 提供
    // host_id 不参与业务身份；兼容重载仍可传 host_id
};
```

补充说明（话题来源实例身份，决策 D5）：

- `SubscribeX(cb)` 为服务级订阅（该服务发布的全部实例），回调不带来源
- `SubscribeXWithSource(cb)` / `SubscribeXInstance(instance_id, cb)`
  复用同一运行时回调类型 `TopicSourceCallback`，以独立参数回传 `host_id` + `instance_id`，
  **不改变广播消息 payload**；订阅方据此区分数据来自哪个实例。host_id 只是来源元数据，
  不参与逻辑选择
- 服务级订阅在数据面为每个发布者实例建立独立直连；实例级只接受所选实例
- 不同服务发布的同名话题互不下发（话题身份 = 发布者服务名 + 主题名）

补充说明：

- IDL 方法返回 `void` 仍表示业务语义上的 one-way / no-return
- 生成的 C++ Proxy 对 `void` 方法也生成 `void` 返回值，并调用 `runtime_.invokeOneWay(...)`；它不创建或等待响应，提交/序列化错误也无法通过该方法返回给调用者
- 但生成的 Stub `onInvoke()` 本身返回 `int`，用于向 runtime 显式返回 `ERR_DESERIALIZE`、`ERR_SERIALIZE` 等错误码
- 生成的序列化代码会检查每一步 `Buffer::writeXxx()` 的返回值，而不是假设写入永远成功
- `omni-cli call` 是诊断工具，当前仍走同步 `invoke(...)` 路径；它显示的空响应不等同于生成 C++ Proxy 的 one-way 调用契约

### 7.7 生成的 C 代码

`omni_impl` 是 `omnibinder_c.h` 提供的标记宏，展开为 `void`。生成头文件用
`omni_impl` 声明 `<pkg>_<Service>_impl_*()`，业务在 `.c` 中实现这些函数体；
`stub_create()` 会自动把它们绑定为内部回调表，**不需要业务手动 memset/赋值回调**。
缺少任一实现时链接器会报 `undefined reference to ..._impl_...`。


```c
/* ---- Stub 实现函数声明（业务只定义函数体，返回值通过 out 指针回传） ---- */
omni_impl demo_SensorService_impl_set_threshold(
    const struct demo_ControlCommand* cmd,
    common_StatusResponse* result, void* user_data);
omni_impl demo_SensorService_impl_get_latest_data(
    struct demo_SensorData* result, void* user_data);
omni_impl demo_SensorService_impl_reset_sensor(
    int32_t sensor_id, void* user_data);

/* 默认创建入口：自动绑定全部 *_impl_*；缺少任一实现会在链接期报错 */
omni_service_t* demo_SensorService_stub_create(void* user_data);
void demo_SensorService_stub_destroy(omni_service_t* svc);

/* 广播 */
void demo_SensorService_broadcast_sensor_update(
    omni_runtime_t* runtime, const demo_SensorUpdate* msg);

/* ---- Proxy 结构与函数 ---- */
typedef struct demo_SensorService_proxy {
    omni_runtime_t* runtime;
    int connected;
    int auto_reconnect_enabled;
    uint32_t reconnect_interval_ms;
    void (*death_callback)(void* user_data);
    void* death_user_data;
    void* _sub_ctxs[8];
    const char* _sub_topics[8];
    int _sub_ctx_count;
    int instance_bound;
    char instance_host_id[257];   /* MAX_SERVICE_NAME_LENGTH + 1 */
    char instance_id[257];
} demo_SensorService_proxy;

void demo_SensorService_proxy_init(
    demo_SensorService_proxy* p, omni_runtime_t* runtime);

int  demo_SensorService_proxy_set_instance(
    demo_SensorService_proxy* p, const char* host_id, const char* instance_id); /* 兼容 */
int  demo_SensorService_proxy_set_instance_id(
    demo_SensorService_proxy* p, const char* instance_id);
void demo_SensorService_proxy_disconnect(demo_SensorService_proxy* p);

/* 远程调用：方法名 snake_case；IDL void 方法在 C Proxy 中也返回 void */
int demo_SensorService_proxy_set_threshold(
    demo_SensorService_proxy* p,
    const struct demo_ControlCommand* cmd,
    common_StatusResponse* result);

int demo_SensorService_proxy_get_latest_data(
    demo_SensorService_proxy* p,
    struct demo_SensorData* result);

int demo_SensorService_proxy_subscribe_sensor_update(
    demo_SensorService_proxy* p,
    void (*callback)(const demo_SensorUpdate* msg, void* user_data),
    void* user_data);
```

补充：C Proxy 最多同时订阅 8 个话题（`_sub_ctxs[8]`），超出返回 -1；`string` 返回值通过 `char** result`（NUL 结尾）回传；`bytes` 返回值通过 `uint8_t** result, uint32_t* result_len` 回传。

> C stub 的 `stub_create()` 会自动调用 `omni_service_add_topic()` 登记 `publishes`；
> 实际发布由 runtime 在 `start()` 连接 SM 后执行，业务不需要调用
> `omni_runtime_publish_topic()`。`xxx_broadcast_*()` 仍用于发送具体消息。

## 8. 严格语义校验

`omni-idlc` 和 `omni-cli --idl` 在解析后使用同一套语义校验。校验失败时不会生成代码；CLI 会在连接 ServiceManager 前退出。当前规则包括：

- 同一包命名空间内的 struct、topic、service 声明名不能重复；每个文件最多一个 `package`，且必须位于 import 和声明之前
- 使用 import 必须先声明 package，所有 import 必须位于类型/服务声明之前；自定义类型必须能解析且必须指向 struct，不能把 topic/service 当作值类型
- `void` 只允许作为方法返回类型，不能用于字段、topic 字段、参数或数组元素
- 同一 service 内方法名不能重复（不支持按参数类型重载），`publishes` 条目也不能重复
- `publishes` 必须引用该 service 所在包中真实存在的 topic，不能引用 struct/service
- 禁止按值 struct 环，包括跨包限定类型形成的环；`array<T>` 是容器边，不构成按值环
- 合法的前向 struct 依赖会在生成前按依赖顺序排列

## 9. ID 生成规则

### 9.1 interface_id

基于服务名生成，使用 FNV-1a 32位哈希：

```
interface_id = fnv1a_32(package_name + "." + service_name)
```

### 9.2 method_id

基于方法名生成：

```
method_id = fnv1a_32(method_name)
```

### 9.3 topic_id

基于话题名生成：

```
topic_id = fnv1a_32(topic_name)
```

### 9.4 FNV-1a 哈希算法

```cpp
uint32_t fnv1a_32(const char* str) {
    uint32_t hash = 0x811c9dc5;  // FNV offset basis
    while (*str) {
        hash ^= (uint8_t)*str++;
        hash *= 0x01000193;      // FNV prime
    }
    return hash;
}
```

### 9.5 IDL 兼容性哈希

除上述运行时 ID 外，生成代码还会为每个方法和话题计算 IDL 哈希（方法名 + 参数/返回类型、话题名 + 字段类型），随注册/订阅上报，用于运行时校验发布者与订阅者的 IDL 是否一致：

- 哈希按**字段类型和声明顺序**递归计算；字段/变量名不参与哈希。
- 自定义类型按 `包名 + 类型名` 识别，并递归展开其全部字段类型。
- 跨包引用同样递归展开，因此任意深度嵌套类型的布局变化都会传播到包含它的方法/topic 哈希。
- 递归类型使用已访问类型集合避免无限展开。
- C++：话题常量 `<Topic>::TOPIC_IDL_HASH`；方法哈希由 `MethodInfo.idl_hash` 携带
- C：`<pkg>_<Topic>_TOPIC_IDL_HASH`、`<pkg>_<Service>_METHOD_<SNAKE_UPPER>_IDL_HASH` 宏；`<pkg>_<Service>_stub_create()` 会自动绑定业务实现的 `<pkg>_<Service>_impl_*()`，并通过 `omni_service_add_method_ex()` 把方法哈希一并注册到运行时

> 因此重命名字段不会触发 `ERR_IDL_MISMATCH`；改变字段类型、字段数量/顺序或任意层级嵌套类型的布局会触发。`publishes` 的 `period` 只影响发布调度，不参与哈希。

## 10. 完整 IDL 示例

### 10.1 基础类型文件

```
// common_types.bidl
// 公共类型定义

package common;

struct Timestamp {
    int64   seconds;
    int32   nanos;
}

struct StatusResponse {
    int32   code;
    string  message;
}
```

### 10.2 使用 import 的服务文件

```
// sensor_service.bidl
// 传感器服务接口定义

package sensor;

import "common_types.bidl";

// ---- 数据结构 ----

struct SensorData {
    int32   sensor_id;
    float64 temperature;
    float64 humidity;
    int64   timestamp;
    string  location;
}

struct ControlCommand {
    int32   command_type;
    string  target;
    int32   value;
}

struct SensorConfig {
    int32   sensor_id;
    float64 min_threshold;
    float64 max_threshold;
    int32   sample_interval_ms;
}

struct SensorList {
    array<SensorData> sensors;
    int32             total_count;
}

// ---- 广播话题 ----

topic SensorUpdate {
    SensorData data;
    int64      publish_time;
}

topic SensorAlert {
    int32   sensor_id;
    int32   alert_level;
    string  description;
    int64   timestamp;
}

// ---- 服务接口 ----

service SensorService {
    // 获取传感器数据
    SensorData            GetLatestData();
    common.StatusResponse SetThreshold(ControlCommand cmd);

    // 单向通知
    void ResetSensor(int32 sensor_id);

    // 广播话题
    publishes SensorUpdate;
    publishes SensorAlert;
}
```

## 11. omni-idlc 编译器使用

### 11.1 命令行用法

```bash
mkdir -p ./generated

# 生成 C++ 代码
omni-idlc --lang=cpp --output=./generated sensor_service.bidl

# 生成 C 代码
omni-idlc --lang=c --output=./generated sensor_service.bidl

# 同时生成 C 和 C++ 代码
omni-idlc --lang=all --output=./generated sensor_service.bidl
```

### 11.2 命令行参数

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `--lang=<cpp\|c\|all>` | 目标语言 | `cpp` |
| `--output=<dir>` | 输出目录（目录需已存在） | 当前目录 |
| `--dep-file=<file>` | 生成 Makefile 格式依赖文件 | 不生成 |
| `--no-import-generation` | 只为显式传入文件所属包生成代码 | 关闭（import 闭包全部生成） |
| `--output-basename=<name>` | 覆盖输出基名（要求只有一个显式 package） | 按单/多文件规则自动计算 |

命令行可传入一个或多个 `.bidl` 文件；同包多个文件合并为同一个逻辑包后统一校验、生成一份代码。

### 11.3 生成的文件

```bash
# 单文件包: sensor_service.bidl（package 中只有该文件）
# --lang=cpp 输出:
#   sensor_service.bidl.h
#   sensor_service.bidl.cpp
# --lang=c 输出:
#   sensor_service.bidl_c.h
#   sensor_service.bidl.c
#
# 多文件同包: package demo 由 common_types.bidl + sensor_service.bidl + control_service.bidl 组成
# （通过包入口 demo.bidl import 三者，或命令行显式列出全部文件）
# --lang=cpp 输出:
#   demo.bidl.h
#   demo.bidl.cpp
# --lang=c 输出:
#   demo.bidl_c.h
#   demo.bidl.c
```

### 11.4 CMake 集成

```cmake
# 在 CMakeLists.txt 中使用
find_package(OmniBinder REQUIRED)

add_executable(my_service main.cpp)

# 自动编译 IDL 文件并生成代码
# 同一 package 的多个文件一起列在 FILES 中：配置期按 package 分组，一次调用生成一份包级代码
omnic_generate(
    TARGET my_service
    LANGUAGE cpp
    FILES
        idl/common_types.bidl
        idl/sensor_service.bidl
        idl/control_service.bidl
    OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated
)

target_link_libraries(my_service OmniBinder::omnibinder_static)
```

`omnic_generate` CMake 函数会：
1. 在构建时自动调用 `omni-idlc` 编译 `.bidl` 文件
2. 将生成的源文件添加到目标的源文件列表
3. 将生成的头文件目录添加到目标的 include 路径
