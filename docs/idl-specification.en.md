# OmniBinder IDL Specification

[中文](idl-specification.md) | English

## 1. Overview

OmniBinder IDL (Interface Definition Language) uses a protobuf-like syntax to define:

- service interfaces
- data structures
- broadcast topics

IDL files use the `.bidl` extension and are compiled by `omni-idlc` to generate C and C++ code.

---

## 2. File structure

Basic structure of a `.bidl` file:

```text
// file comments

package <package_name>;

import "path/to/dependency.bidl";   // optional

struct <Name> {
    <type> <field_name>;
}

topic <Name> {
    <type> <field_name>;
}

service <Name> {
    <return_type> <Method>(<param_type> <param_name>);
    publishes <TopicName>;
}
```

### 2.1 Import declaration

An `import` statement must appear after the `package` declaration and before any type definitions.

Syntax:

```text
import "<path>";
```

Path resolution rules:

- **relative path**: resolved against the current `.bidl` directory
- **absolute path**: resolved as-is

Cross-package type references use `package_name.TypeName`, for example:

```text
package demo;

import "common_types.bidl";

struct MapData {
    common.Point center;
    float32 zoom_level;
}

service MapService {
    common.StatusResponse UpdateLocation(common.Point p);
}
```

Generated code mapping:

| IDL type | Generated C++ | Generated C |
|---|---|---|
| `common.Point` | `common::Point` | `common_Point` |
| `common.StatusResponse` | `common::StatusResponse` | `common_StatusResponse` |

Generated headers automatically include the generated headers of imported packages, resolved by each package's output basename. Same-package fragments are merged into one output and do not include themselves.

### 2.1.5 Rules and limitations

- cyclic imports are not allowed (A imports B and B imports A; the same applies between same-package fragments)
- the same imported file is only loaded once
- **one package may be split across multiple `.bidl` files**: files declaring the same `package` are fragments of one logical package with one shared scope and generated namespace
- a file using a type declared in another file of the same package must explicitly `import` the defining file; a same-package import does not create a new package or namespace, so types are still referenced by their short name
- the compiler only loads `explicit inputs + recursive import closure`; it **does not scan directories or auto-collect same-package files**
- to generate a complete multi-file package, provide a package entry `.bidl` that imports every fragment, or explicitly list all files of the package in `omni-idlc` / `omnic_generate(FILES ...)`
- by default all packages in the import closure of the input are generated; `--no-import-generation` restricts generation to explicitly listed packages (used by CMake, which requires all package files in `FILES`)
- single-file packages keep `<file_basename>.h/.cpp`; multi-file packages generate one `<package>.bidl.h/.cpp` (C: `<package>.bidl_c.h/.c`); override with `--output-basename=<name>`

### 2.1.6 Multi-file same-package example

```idl
// common_types.bidl
package demo;
struct SensorData { int32 sensor_id; float64 temperature; }
```

```idl
// sensor_service.bidl
package demo;
import "common_types.bidl";
service SensorService { SensorData GetLatestData(); }
```

```idl
// control_service.bidl
package demo;
import "common_types.bidl";
service ControlService { void ResetSensor(int32 sensor_id); }
```

```idl
// demo.bidl: package entry explicitly imports every fragment
package demo;
import "common_types.bidl";
import "sensor_service.bidl";
import "control_service.bidl";
```

```bash
omni-idlc --lang=cpp --output=generated idl/demo.bidl
# generates generated/demo.bidl.h/.cpp in namespace demo with both services and all structs
```

Alternatively list all files of the package explicitly:

```bash
omni-idlc --lang=cpp --output=generated --no-import-generation \
  idl/common_types.bidl idl/sensor_service.bidl idl/control_service.bidl
```

Using a same-package type without importing its defining file is a compile error that reports both the file and the missing import.

---

## 3. Lexical rules

### 3.1 Comments

```text
// single-line comment

/* multi-line
   comment */
```

### 3.2 Identifiers

- letters, digits, and underscores are allowed
- must begin with a letter or underscore
- case-sensitive
- recommended styles:
  - structs / services / topics: `PascalCase`
  - fields / methods: `snake_case` or `camelCase`

### 3.3 Keywords

Reserved keywords:

```text
package  import   struct  service  topic  publishes
bool     int8     uint8   int16    uint16
int32    uint32   int64   uint64
float32  float64  string  bytes   void
array
```

---

## 4. Type system

### 4.1 Primitive types

| IDL type | Meaning | C type | C++ type | Size |
|---|---|---|---|---|
| `bool` | boolean | `uint8_t` | `bool` | 1 byte |
| `int8` | signed 8-bit integer | `int8_t` | `int8_t` | 1 byte |
| `uint8` | unsigned 8-bit integer | `uint8_t` | `uint8_t` | 1 byte |
| `int16` | signed 16-bit integer | `int16_t` | `int16_t` | 2 bytes |
| `uint16` | unsigned 16-bit integer | `uint16_t` | `uint16_t` | 2 bytes |
| `int32` | signed 32-bit integer | `int32_t` | `int32_t` | 4 bytes |
| `uint32` | unsigned 32-bit integer | `uint32_t` | `uint32_t` | 4 bytes |
| `int64` | signed 64-bit integer | `int64_t` | `int64_t` | 8 bytes |
| `uint64` | unsigned 64-bit integer | `uint64_t` | `uint64_t` | 8 bytes |
| `float32` | 32-bit floating point | `float` | `float` | 4 bytes |
| `float64` | 64-bit floating point | `double` | `double` | 8 bytes |
| `string` | string | `char*` + `uint32_t` | `std::string` | variable |
| `bytes` | byte array | `uint8_t*` + `uint32_t` | `std::vector<uint8_t>` | variable |

### 4.2 Array types

Use `array<T>` syntax:

```text
struct Example {
    array<int32>      ids;
    array<string>     names;
    array<SensorData> sensors;
}
```

| IDL type | C type | C++ type |
|---|---|---|
| `array<T>` | generated array struct (`T* data` + `uint32_t count`; string/bytes elements additionally carry `uint32_t* lens`) | `std::vector<T>` |

### 4.3 User-defined struct types

Structs defined in the same package can be used as field types.

Circular references are not supported.

---

## 5. Struct definition (`struct`)

Syntax:

```text
struct <Name> {
    <type> <field_name>;
    ...
}
```

Example:

```text
struct SensorData {
    int32   sensor_id;
    float64 temperature;
    float64 humidity;
    int64   timestamp;
    string  location;
    bytes   raw_data;
}
```

Generated C++ shape:

```cpp
namespace demo {

struct SensorData {
    int32_t sensor_id;
    double temperature;
    double humidity;
    int64_t timestamp;
    std::string location;
    std::vector<uint8_t> raw_data;

    SensorData();
    bool serialize(omnibinder::Buffer& buf) const;
    bool deserialize(omnibinder::Buffer& buf);
};

}
```

Generated C shape:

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

void demo_SensorData_init(demo_SensorData* self);
void demo_SensorData_destroy(demo_SensorData* self);
void demo_SensorData_serialize(const demo_SensorData* self, omni_buffer_t* buf);
int demo_SensorData_deserialize(demo_SensorData* self, omni_buffer_t* buf);
```

---

## 6. Topic definition (`topic`)

Topics define the payload used for publish/subscribe broadcast.

Syntax:

```text
topic <Name> {
    <type> <field_name>;
    ...
}
```

Example:

```text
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

Notes:

- at the serialization layer, a `topic` is equivalent to a `struct`
- the semantic difference is that a topic is declared through `publishes` inside a `service`
- every topic gets a unique `topic_id` = `fnv1a_32(topic_name)`; generated code also exposes `TOPIC_ID` / `TOPIC_IDL_HASH` constants (C++) and `<pkg>_<Topic>_TOPIC_ID` / `<pkg>_<Topic>_TOPIC_IDL_HASH` macros (C)
- the generated C `<pkg>_<Topic>_init()` zero-initializes all fields via `memset`

---

## 7. Service definition (`service`)

Syntax:

```text
service <Name> {
    <return_type> <Method>(<param_type> <param_name>);
    <return_type> <Method>();
    void <Method>(<param_type> <param_name>);
    publishes <TopicName>;
}
```

Example:

```text
service SensorService {
    StatusResponse SetThreshold(ControlCommand cmd);
    SensorData     GetLatestData();
    void           ResetSensor(int32 sensor_id);

    publishes SensorUpdate;
    publishes SystemAlert;
}
```

Method rules:

- each method has at most one parameter; wrap multiple fields in a struct if needed
- return type may be `void` for one-way invocation
- parameter and return types may be primitive or user-defined struct types

Generated C++ Stub shape:

```cpp
class SensorServiceStub : public omnibinder::Service {
public:
    virtual StatusResponse SetThreshold(const ControlCommand& cmd) = 0;
    virtual SensorData GetLatestData() = 0;
    virtual void ResetSensor(int32_t sensor_id) = 0;

    void BroadcastSensorUpdate(const SensorUpdate& msg);
    void BroadcastSystemAlert(const SystemAlert& msg);

    // ---- Interface info (used by the framework) ----
    const omnibinder::InterfaceInfo& interfaceInfo() const override;

protected:
    // Called by the framework to dispatch a request to the matching method.
    // Returns 0 on success, non-zero as an error code.
    int onInvoke(uint32_t method_id,
                 const omnibinder::Buffer& request,
                 omnibinder::Buffer& response) override;
};
```

> The Stub records every `publishes` topic as pending in `onStart()`;
> runtime publishes them after `start()` connects to ServiceManager.
> Applications only call `registerService()` and must not call `Publish<Topic>()`.
> `Broadcast<Topic>(msg)` remains available for sending payloads.

Generated C++ Proxy shape:

```cpp
class SensorServiceProxy : public omnibinder::ServiceProxyBase {
public:
    explicit SensorServiceProxy(omnibinder::OmniRuntime& runtime)
        : ServiceProxyBase(runtime, "SensorService") {}
    ~SensorServiceProxy() {}

    int SetThreshold(const ControlCommand& cmd, StatusResponse& out);
    int GetLatestData(SensorData& out);
    void ResetSensor(int32_t sensor_id);

    // Service-level: all instances published by "SensorService", callback has no source.
    void SubscribeSensorUpdate(const std::function<void(const SensorUpdate&)>& callback);
    // Service-level with source: callback also receives publisher host_id + instance_id.
    void SubscribeSensorUpdateWithSource(
        const std::function<void(const std::string& host_id,
                                 const std::string& instance_id,
                                 const SensorUpdate&)>& callback);
    // Instance-level: only the selected instance, callback carries source identity.
    void SubscribeSensorUpdateInstance(
        const std::string& host_id, const std::string& instance_id,
        const std::function<void(const std::string&, const std::string&,
                                 const SensorUpdate&)>& callback);
    void SubscribeSystemAlert(const std::function<void(const SystemAlert&)>& callback);

    // connect(instance_id), setInstance(instance_id), disconnect(),
    // isConnected(), enableAutoReconnect(), startHeartbeat(), stopHeartbeat(),
    // OnServiceDied(), ... are inherited from ServiceProxyBase.
};
```

Notes on topic source identity:

- `SubscribeX(cb)` is a service-level subscription (all instances published by that service); the callback has no source
- `SubscribeXWithSource(cb)` / `SubscribeXInstance(instance_id, cb)` reuse the same runtime callback type `TopicSourceCallback`, passing `host_id` + `instance_id` as separate arguments, and **do not change the broadcast message payload**; `host_id` is source metadata only, not a logical selector
- a service-level subscription opens one data-plane connection per publisher instance; an instance-level subscription accepts only the selected instance
- same-name topics published by different services do not cross-deliver (topic identity is publisher service name + topic name)
- when a proxy is bound to a logical instance via `connect(instance_id)` / `setInstance(instance_id)`, its method calls address the data-plane connection keyed by `makeServiceConnectionKey(name, instance_id)`; generated methods use `connectionKey()`. `host_id` is endpoint metadata and does not participate in the key

Generated C API shape:

`omni_impl` is a marker macro from `omnibinder_c.h` that expands to `void`.
Generated headers declare `<pkg>_<Service>_impl_*()` with it; define those bodies in
your `.c` file. `stub_create()` binds them into the internal callback table, so you
never need to memset or assign callbacks manually. A missing implementation produces
an `undefined reference to ..._impl_...` link error.


```c
/* ---- Stub implementation declarations (define bodies externally) ---- */
omni_impl demo_SensorService_impl_set_threshold(
    const struct demo_ControlCommand* cmd,
    common_StatusResponse* result, void* user_data);
omni_impl demo_SensorService_impl_get_latest_data(
    struct demo_SensorData* result, void* user_data);
omni_impl demo_SensorService_impl_reset_sensor(
    int32_t sensor_id, void* user_data);

/* Default entry point: binds every *_impl_*; a missing implementation is a link error. */
omni_service_t* demo_SensorService_stub_create(void* user_data);
void demo_SensorService_stub_destroy(omni_service_t* svc);

/* Broadcast */
void demo_SensorService_broadcast_sensor_update(
    omni_runtime_t* runtime, const demo_SensorUpdate* msg);

/* ---- Proxy struct and functions ---- */
typedef struct demo_SensorService_proxy {
    omni_runtime_t* runtime;
    int connected;
    int auto_reconnect_enabled;
    uint32_t reconnect_interval_ms;
    void (*death_callback)(void* user_data);
    void* death_user_data;
    void* _sub_ctxs[8];          /* at most 8 topic subscriptions */
    const char* _sub_topics[8];
    int _sub_ctx_count;
    int instance_bound;
    char instance_host_id[257];  /* MAX_SERVICE_NAME_LENGTH + 1 */
    char instance_id[257];
} demo_SensorService_proxy;

void demo_SensorService_proxy_init(demo_SensorService_proxy* p, omni_runtime_t* runtime);
int  demo_SensorService_proxy_set_instance(demo_SensorService_proxy* p,
                                           const char* host_id, const char* instance_id);
void demo_SensorService_proxy_disconnect(demo_SensorService_proxy* p);

/* Method names are snake_case; IDL void methods also return void in the C proxy. */
int  demo_SensorService_proxy_set_threshold(demo_SensorService_proxy* p,
                                            const struct demo_ControlCommand* cmd,
                                            common_StatusResponse* result);

int  demo_SensorService_proxy_get_latest_data(demo_SensorService_proxy* p,
                                              struct demo_SensorData* result);

int  demo_SensorService_proxy_subscribe_sensor_update(
    demo_SensorService_proxy* p,
    void (*callback)(const demo_SensorUpdate* msg, void* user_data),
    void* user_data);
```

After `..._proxy_set_instance_id()` (or the compatibility `..._proxy_set_instance()`), the C proxy routes its method calls through `omni_runtime_invoke_instance` / `omni_runtime_invoke_oneway_instance`, and its auto-reconnect / heartbeat / service-state watch through the logical instance connection key (`omni_runtime_service_connection_key(...)`) and `omni_runtime_watch_services(...)`. `host_id` is endpoint metadata and is not required. The C topic subscribe helper is topic-only (no source identity).

---

### 7.1 Runtime boundary contract

The generated Stub/Proxy code now follows an explicit-status runtime contract:

- business methods still keep their IDL return type (`void`, primitive, struct, array, ...)
- a generated C++ Proxy method for an IDL `void` method also returns `void` and calls `runtime_.invokeOneWay(...)`; it neither creates nor waits for a response, and cannot return serialization/submission errors through that method
- the generated `onInvoke(...)` itself returns `int`
- `0` means success
- non-zero means an `ErrorCode` such as `ERR_DESERIALIZE` or `ERR_SERIALIZE`
- generated serialization code checks the return value of every `Buffer::writeXxx()` call instead of assuming writes always succeed

This lets the runtime propagate decode/encode failures explicitly instead of relying on hidden side channels.

`omni-cli call` is a diagnostic path and currently uses synchronous `invoke(...)`; an empty response printed by the CLI is distinct from the generated C++ Proxy's one-way contract.

The generated C runtime callback contract is also explicit-status based:

```c
typedef int (*omni_invoke_callback_t)(uint32_t method_id,
    const omni_buffer_t* request, omni_buffer_t* response, void* user_data);
```

C handler typedefs are `void`-returning with out parameters (`<pkg>_<Service>_<snake_method>_handler_t`; `string`/`bytes` results use `char**`/`uint8_t**` plus `uint32_t*`), and `<pkg>_<Service>_stub_create()` binds the user-provided `<pkg>_<Service>_impl_*()` functions and registers each method id together with its IDL hash through `omni_service_add_method_ex()`.

> The generated C `stub_create()` calls `omni_service_add_topic()` for every
> `publishes` entry; topics are published automatically on service registration.
> Applications no longer call `omni_runtime_publish_topic()`.

## 8. Strict semantic validation

`omni-idlc` and `omni-cli --idl` run the same semantic validator after parsing. Validation errors prevent generation, and the CLI exits before connecting to ServiceManager. Current rules include:

- struct, topic, and service declaration names cannot collide in one package namespace; a file has at most one `package`, before imports and declarations
- imports require a package and must precede declarations; every custom value type must resolve to a struct, not a topic or service
- `void` is allowed only as a method return type, never as a field, topic field, parameter, or array element
- method names and `publishes` entries cannot repeat within a service; method overloading by parameter type is not supported
- `publishes` must name an existing topic in the service's package, not a struct or service
- by-value struct cycles are rejected, including qualified cross-package cycles; `array<T>` is a container edge and does not itself form a by-value cycle
- valid forward struct dependencies are ordered before code generation

## 9. ID generation rules

### 9.1 `interface_id`

Generated from service name using FNV-1a 32-bit hash:

```text
interface_id = fnv1a_32(package_name + "." + service_name)
```

### 9.2 `method_id`

Generated from method name:

```text
method_id = fnv1a_32(method_name)
```

### 9.3 `topic_id`

Generated from topic name:

```text
topic_id = fnv1a_32(topic_name)
```

### 9.4 FNV-1a example

```cpp
uint32_t fnv1a_32(const char* str) {
    uint32_t hash = 0x811c9dc5;
    while (*str) {
        hash ^= (uint8_t)*str++;
        hash *= 0x01000193;
    }
    return hash;
}
```

### 9.5 IDL compatibility hashes

Besides the runtime IDs above, generated code computes an IDL hash for every method and topic (method name + parameter/return types, topic name + field types) and reports it on registration/subscription, so the runtime can verify that publisher and subscriber agree on the IDL:

- The hash is recursive over **field types and declaration order**; field/variable names do not participate.
- Custom types are identified by `package + type name` and all their field types are expanded recursively.
- Imported package types are expanded too, so layout changes at any nesting depth propagate to every containing method/topic hash.
- Recursive types use a visited-type set to avoid infinite expansion.
- C++: the `<Topic>::TOPIC_IDL_HASH` constant; method hashes are carried in `MethodInfo.idl_hash`
- C: the `<pkg>_<Topic>_TOPIC_IDL_HASH` and `<pkg>_<Service>_METHOD_<SNAKE_UPPER>_IDL_HASH` macros; `<pkg>_<Service>_stub_create()` binds the `*_impl_*` functions and registers method hashes through `omni_service_add_method_ex()`

> Renaming fields therefore does not produce `ERR_IDL_MISMATCH`; changing a field type, field count/order, or the layout of any nested type does.

---

## 10. Complete IDL example

Base type file:

```text
package common;

struct Timestamp {
    int64 seconds;
    int32 nanos;
}

struct StatusResponse {
    int32  code;
    string message;
}
```

Service file using `import`:

```text
package sensor;

import "common_types.bidl";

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

service SensorService {
    common.StatusResponse SetThreshold(ControlCommand cmd);
    SensorData            GetLatestData();
    void                  ResetSensor(int32 sensor_id);

    publishes SensorUpdate;
    publishes SensorAlert;
}
```

---

## 11. Using the `omni-idlc` compiler

### 11.1 Command-line usage

```bash
mkdir -p ./generated

omni-idlc --lang=cpp --output=./generated sensor_service.bidl
omni-idlc --lang=c   --output=./generated sensor_service.bidl
omni-idlc --lang=all --output=./generated sensor_service.bidl
```

### 11.2 Parameters

| Parameter | Description | Default |
|---|---|---|
| `--lang=<cpp\|c\|all>` | target language | `cpp` |
| `--output=<dir>` | output directory; it must already exist | current directory |
| `--dep-file=<file>` | generate Makefile-style dependency file | disabled |
| `--no-import-generation` | generate only packages with explicitly listed files | disabled (all import-closure packages generated) |
| `--output-basename=<name>` | override the output basename (requires exactly one explicit package) | automatic single/multi-file rule |

One or more `.bidl` files may be passed; multiple files of the same package are merged into one logical package for validation and a single generated code unit.

### 11.3 Generated files

```text
Single-file package: sensor_service.bidl (the only file in its package)

--lang=cpp:
  sensor_service.bidl.h
  sensor_service.bidl.cpp
--lang=c:
  sensor_service.bidl_c.h
  sensor_service.bidl.c

Multi-file package: package demo from common_types.bidl + sensor_service.bidl + control_service.bidl
(compiled via a package entry importing all fragments, or all files listed explicitly)

--lang=cpp:
  demo.bidl.h
  demo.bidl.cpp
--lang=c:
  demo.bidl_c.h
  demo.bidl.c
```

### 11.4 CMake integration

```cmake
find_package(OmniBinder REQUIRED)

add_executable(my_service main.cpp)

omnic_generate(
    TARGET my_service
    LANGUAGE cpp
    FILES sensor_service.bidl
    OUTPUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated
)

target_link_libraries(my_service OmniBinder::omnibinder_static)
```

The `omnic_generate` helper will:

1. read each file's `package` declaration at configure time and group `FILES` by package
2. invoke `omni-idlc` once per package with all same-package files (multi-file package output is `<package>.bidl.*`)
3. pass `--no-import-generation`; therefore `FILES` must list every file of every package needed by the build (imports still validate cross-package dependencies and include paths)
4. add generated source/header files and include directories to each target

---

## Related documents

- [Top-level README](../README.en.md)
- [Examples Guide](examples.en.md)
- [omni-cli Usage Guide](omni-tool-usage.en.md)
