# OmniBinder

[中文](README.md) | English

**A cross-platform service communication middleware for embedded, desktop, and distributed service systems**

OmniBinder is a cross-platform service communication middleware designed for embedded, desktop, distributed multi-board deployments, and multi-service collaboration scenarios. Currently supports **Linux** and **Windows**, with planned support for Android, HarmonyOS, and FreeRTOS/ESP32. In theory, any platform with TCP sockets and a C++11 compiler can be adapted — requiring only ~20 platform abstraction functions. See the [Platform Porting Guide](docs/platform-porting.md) for details.

In one sentence: **OmniBinder acts as a communication bridge between distributed services, standardizing service connectivity, invocation, and data distribution.**

---

## Background

In embedded, industrial, and edge-computing systems, a complete solution is rarely a monolith. It is usually composed of multiple cooperating services: sensor acquisition, algorithm processing, device control, gateway forwarding, HMI, logging, and monitoring.
These modules often run in different processes, on different boards, or even on different devices.

The hard part is usually not a single socket send operation. The real challenge is how to connect those services into a stable communication bridge that is:

- discoverable after startup
- callable through a unified interface model
- able to broadcast state and events to multiple consumers
- capable of notifying peers when a service exits unexpectedly
- independent from deployment topology changes such as same-host vs. cross-host

---

## Where OmniBinder fits compared with common alternatives

OmniBinder is not trying to replace every existing communication framework. It targets a specific engineering problem:
**when a system is composed of multiple services distributed across the same host, multiple boards, or multiple devices, how do you unify service management and service-to-service communication under one model?**

| Category | Representative solutions | Best suited for | How OmniBinder differs |
|---|---|---|---|
| Local IPC / service bus | Android Binder, D-Bus | Same-host service communication, system service orchestration, local process collaboration | These focus more on local system communication. Additional mechanisms are typically needed for cross-board or cross-device scenarios. Application teams often still need to standardize interface contracts and client/server integration on their own. |
| RPC frameworks | gRPC, Thrift, Cap'n Proto RPC | Standardized interface definitions, cross-language RPC, general distributed systems | These frameworks have strong IDL and code generation capabilities. OmniBinder differs by unifying **IDL, Stub/Proxy generation, same-host IPC, and cross-device communication** within one runtime model tailored to embedded/distributed service systems. |
| Message middleware / brokers | MQTT, RabbitMQ, NATS, Kafka | Event distribution, async decoupling, routing, telemetry, and status reporting | These focus more on asynchronous messaging. If you also need service discovery, synchronous RPC, and service lifecycle awareness, they usually need to be combined with other mechanisms. |
| Messaging libraries | ZeroMQ and similar libraries | Flexible point-to-point, pub/sub, and pipeline topologies | These provide lower-level communication primitives. Service registration, contract management, Stub/Proxy generation, and runtime management are still typically built on top. |
| Domain-specific distributed buses | ROS 2, DDS, SOME-IP | Robotics, automotive, real-time control, data-distribution-heavy systems | These are powerful in their target domains but often come with stronger domain assumptions, QoS models, or ecosystem constraints. |
| Service mesh / cloud-native infrastructure | Istio, Linkerd, Envoy | Cloud-native traffic governance, observability, and security | These overlap with some distributed concerns but do not directly replace a unified process-level and service-level communication runtime. |
| Custom protocols | Socket + custom protocol | Fully custom communication chains with maximum control | Very flexible, but as the system evolves into a service-oriented architecture, discovery, interface management, broadcasts, and lifecycle signaling still need to be built separately. |

OmniBinder is especially suitable when:

- you want to unify **same-host process communication** and **cross-device service invocation** under one interface model
- you need more than just data transport, including **service registration/discovery, event broadcast, service online/offline watchs, and runtime debugging**
- you want **unified IDL, generated Stub/Proxy code, and a consistent integration model** to reduce repetitive protocol adaptation work
- your deployment targets embedded / resource-constrained systems and you want a relatively lightweight runtime with both **C and C++** support
- you want business code to focus on *which service to call*, not on transport details, connection state, or serialization plumbing

OmniBinder is designed to provide **service registration and discovery, service invocation, event broadcasting, and service state awareness** for distributed service systems while keeping **zero external dependencies, C++11 compatibility, same-host SHM high-speed communication, cross-board TCP communication, and dual C/C++ APIs**.

In short, OmniBinder solves **how services communicate efficiently, consistently, and in a manageable way**, not just how raw packets are transferred.

---

## Core capabilities

OmniBinder covers both **service management** and **service-to-service data paths**:

- **Service registration and discovery** — centralized ServiceManager for service lifecycle tracking
- **Remote method invocation (RPC)** — synchronous request/response and one-way calls
- **Unified keyed topic** — every topic is a `map<key,{version,value}>`; unkeyed topics use fixed key 0, IDL supports optional `keyed by uint32|uint64`. Subscribers receive reset + full snapshot + snapshot_end; Publish/Remove send single-key events; `publishes Topic period <ms>` refreshes the complete current table on a fixed cadence (keeping each key's version) and publish/remove never resets the period timer. Source identity is `(publisher_service, instance_id)`; `host_id` is endpoint metadata only
- **Service state watch** — automatic notification when a service exits unexpectedly
- **Automatic proxy connection** — proxies connect on first use; `disconnect()` remains available for explicit teardown
- **Auto-reconnect** — automatic reconnection on service recovery with configurable exponential backoff
- **Heartbeat detection** — periodic heartbeat for service liveness detection, auto-triggers reconnect on timeout
- **Multi-instance logical identity**: same-name services coexist with distinct `instance_id`; a cluster-wide logical instance is identified by `(service_name, instance_id)` and `host_id` is placement metadata only, with per-instance discovery, addressing, subscription, and watch
- **Automatic transport selection** — SHM for same-host communication, TCP for cross-host communication
- **Per-service SHM configuration** — default small SHM rings (`4KB / 4KB`) with optional per-service enlargement
- **IDL code generation** — generate Stub/Proxy code from `.bidl` files
- **Zero external dependencies** — platform abstraction layer shields OS differences, no third-party libraries required. Core library ~500KB (stripped), suitable for resource-constrained environments
- **CLI tooling** — `omni-cli` for service inspection, RPC calls, topic subscription, diagnostics, `pre-code` copyable call-command generation, and IDL-driven JSON I/O
- **All-frame integrity** — protocol v2 appends a CRC32C trailer to every control/data-plane frame; corrupted frames are discarded before dispatch
- **Optional fixed shared callback pool** — `setWorkerThreads(N)` runs service `onInvoke`/`onInvokeOneWay` callbacks concurrently on a fixed shared pool (no dynamic growth), so slow callbacks cannot block owner heartbeats/control plane/other services; callbacks for the same service/method and across services may run concurrently, and **implementers must ensure callback thread safety**; all RPC callbacks share one bounded global queue returning `ERR_BUSY` when full; default `0` keeps the original inline owner semantics

### Multi-instance services

A single board can run multiple services with the **same name** (for example two `SensorService` instances bound to `ttyUSB0` and `ttyUSB1`):

- Each instance must declare a cluster-wide **unique `instance_id`** (C++ `Service::setInstanceId()`, C `omni_service_set_instance_id()`). A logical instance is identified by `(service_name, instance_id)`; `host_id` is placement metadata. **The same logical identity registered from a different host is treated as an instance move/takeover (offline then online)**; an empty `instance_id` means the default instance.
- Clients enumerate all instances of a name with `listServiceInstances()` / `omni_runtime_list_instances()`, then bind to one with `connectServiceInstance(name, instance_id)` / `omni_runtime_connect_service_instance(name, NULL, instance_id)` / the generated proxy's `setInstance(instance_id)`. Business code does not need `host_id`.
- Every board should still have a **unique `host_id`**. Mass-produced images often clone `/etc/machine-id`, causing SHM to treat multiple boards as same-host. Set each device's unique id (MAC / chip id / serial) at startup via `OmniRuntime::setHostId()` / `omni_runtime_set_host_id()`; `host_id` is not part of business identity.
- Multiple same-name instances may publish under one topic: a service-level subscription receives data from all instances and can tell them apart by source identity, while an instance-level subscription receives only the selected instance.

> **Known boundary (same-logical-identity takeover churn)**: takeover applies to the same logical identity `(service_name, instance_id)`. If two **live** processes declare the same logical identity, even on different hosts, ServiceManager lets the newer one take over and closes the older control connection; the displaced live instance reconnects and re-registers automatically, so they may repeatedly take each other over (takeover churn). This is an **accepted boundary, not a defect**: operators must keep `instance_id` unique per service name across the cluster.

See the "Run two same-name service instances on one board" section of the [examples guide](docs/examples.en.md).

### Threading model notes

- `OmniRuntime` exposes thread-safe public APIs
- the internal runtime is serialized by a single owner event loop
- callbacks (such as topic callbacks and service state callbacks) run on the owner event-loop thread by default
- synchronous reply wait only processes fd/timer events, not new pending API functors
- see the [threading model document](docs/threading-model.md) for `init()` / `start()` / `stop()` concurrency details

### Heartbeat and session configuration

OmniBinder has two independent heartbeat layers:

- **Control plane (Runtime ↔ SM)**: one session heartbeat per runtime. Call
  `runtime.setHeartbeatPolicy(interval_ms, timeout_ms)` before `init()`. Defaults are
  `3000 / 10000ms`; `timeout=0` lets the SM decide; there is no fixed upper bound,
  so low-power clients can negotiate minute/hour-scale values.
- **Data plane (Client ↔ Service)**: one Session Hello per direct connection; the
  heartbeat starts automatically after negotiation. Use
  `proxy.startHeartbeat(interval, timeout)` for normal business code, or
  `runtime.startHeartbeat(name, interval, timeout)` for bare-runtime users. Both
  configure the same per-connection heartbeat; the Proxy is a thin wrapper.
- Same-process reconnect replays subscriptions automatically; after a process
  restart, the application must register/subscribe again.
- For low-power fast restart with immediate old-session replacement, set a stable
  `runtime.setRuntimeId("...")` before `init()`. The default `runtime_id` is
  `process_name#pid-<seq>`.

### Error handling model

- Buffer write APIs return `bool`
- Buffer read APIs use `tryReadXxx(out)` returning `bool`
- server-side `onInvoke()` returns `int` error codes
- parameter deserialization failure typically returns `ERR_DESERIALIZE`
- response serialization failure typically returns `ERR_SERIALIZE`
- the runtime main path no longer relies on C++ exceptions to propagate ordinary protocol errors

---

## Performance Snapshot

The following data highlights typical OmniBinder latency on the **same-host SHM path**.

**Test environment summary:**

- Transport: automatic TCP + SHM selection (SHM used for same-host traffic)
- RPC warmup rounds: 50; RPC measured rounds: 1000 per case
- Topic mode: server publishes rotating topics every 500us; client owner event loop receives them
- Test service SHM ring: 64KB / 64KB
- Topic warmup rounds: 100; topic measured rounds: 1000 per case
- event loop: `start(0, nullptr)` low-latency busy-poll mode

> **Test environment**: Windows WSL2 Ubuntu 20.04. Absolute values are for reference only — bare-metal Linux delivers lower, more stable latency. See the default [low-latency report](docs/performance-report.md).

| Test Item | Samples | Trimmed Mean | 95% Case | Notes |
|-----------|---------|-------------|----------|-------|
| RPC EchoBytes (0 bytes) | 1000 | 14.9 us | 49 us | Empty payload, protocol scheduling overhead |
| RPC EchoBytes (64 bytes) | 1000 | 16.6 us | 52 us | Common small payload RPC |
| RPC EchoBytes (256 bytes) | 1000 | 17.1 us | 51 us | Common small payload RPC |
| RPC EchoBytes (1024 bytes) | 1000 | 20.6 us | 53 us | 1KB payload |
| RPC EchoBytes (4096 bytes) | 1000 | 31.9 us | 62 us | 4KB payload, enlarged SHM ring |
| RPC EchoBytes (8192 bytes) | 1000 | 61.7 us | 82 us | 8KB payload, enlarged SHM ring |
| RPC EchoInt32 | 1000 | 8.6 us | 24 us | Small primitive RPC |
| RPC EchoStruct | 1000 | 11.4 us | 44 us | Struct RPC |
| RPC Add (2 x int32) | 1000 | 8.7 us | 22 us | Small compute RPC |
| Topic pub/sub (0 bytes) | 1000 | 12.5 us | 25 us | Empty broadcast payload |
| Topic pub/sub (64 bytes) | 1000 | 12.0 us | 24 us | Small broadcast data |
| Topic pub/sub (256 bytes) | 1000 | 13.0 us | 27 us | Common small broadcast data |
| Topic pub/sub (1024 bytes) | 1000 | 12.8 us | 27 us | 1KB broadcast data |
| Topic pub/sub (4096 bytes) | 1000 | 16.4 us | 33 us | 4KB broadcast data |
| Topic pub/sub (8192 bytes) | 1000 | 21.2 us | 43 us | 8KB broadcast data |

> **Performance note**: the table uses `start(0, nullptr)` (busy-poll, 100% CPU on the owner thread).
> Default `start()` blocks in the kernel event loop; on WSL2 each RPC/topic additionally pays a wakeup
> and scheduler hop (about 151 us RPC / 94 us topic — see the [blocking-mode report](docs/performance-report-blocking.md)).
> Use busy-poll only for latency-sensitive dedicated processes; prefer the default blocking mode otherwise.
> Data collected on WSL2, affected by virtualization jitter — absolute values are for reference only.

See the [default low-latency report](docs/performance-report.md) and [blocking-mode report](docs/performance-report-blocking.md) for full data.

---

## Typical use cases

| Scenario | Description |
|---|---|
| **Single-board multi-process systems** | Multiple services on one device communicate through a unified local service bus, automatically using SHM for low latency |
| **LAN-scale distributed service systems** | Multiple devices cooperate over Ethernet while preserving one unified service invocation and management model |
| **Embedded gateways / edge nodes** | A gateway aggregates multiple board or peripheral services, bridges internal services, and exposes unified capabilities outward |
| **Robotics / autonomous systems** | Sensors, perception, planning, and control modules run on different compute units and require stable RPC + event distribution |
| **Industrial control** | PLC, HMI, acquisition, and control strategy services need real-time communication and synchronized status updates |

If your system is fundamentally built from **multiple services that collaborate to complete one job**, and you need a consistent communication bridge between them, OmniBinder is designed for that purpose.

---

## Quick start

### Build

#### Linux

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

#### Windows (MinGW / MSVC)

```bash
# MinGW (recommended)
cmake -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j8

# MSVC
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release -j8
```

Requirements:
- Windows: MinGW 7.3+ (GCC) or MSVC 2017+
- CMake 3.12+
- No external dependencies

> **Note**: On Windows, SHM is implemented with Named Pipe + TCP loopback, functionally equivalent to Linux eventfd + AF_UNIX.
> Cross-process SHM is fully supported; in-process multi-EventLoop scenarios fall back to TCP automatically.

For a normal host-only build, no cross-compilation is needed:

```bash
cmake --install build
```

The install tree looks like:

```text
install/
├── bin_host/
├── include/
└── lib/
```

For cross-compilation, the recommended workflow is a dual-stage build script that produces both host tools and target runtime in one step:

```bash
CC=/path/to/target-gcc CXX=/path/to/target-g++ ./scripts/build_dual_stage_install.sh
```

If the toolchain requires an explicit toolchain file or sysroot, add:

```bash
CC=/path/to/target-gcc CXX=/path/to/target-g++ \
TOOLCHAIN_FILE=/path/to/toolchain.cmake \
./scripts/build_dual_stage_install.sh
```

> **Important**: pass the target compilers through `CC/CXX` when invoking the dual-stage script. The script clears them for its host stage and reuses them for the cross stage.
>
> For detailed toolchain configuration, environment variables, install layout, and manual build steps, see the [ARM Cross-Compilation Guide](docs/cross-compiling-arm.md).

Build options:

| Option | Default | Description |
|---|---|---|
| `OMNIBINDER_BUILD_TESTS` | ON | Build unit and integration tests |
| `OMNIBINDER_BUILD_EXAMPLES` | ON | Build example programs |
| `OMNIBINDER_BUILD_TOOLS` | ON | Build tool targets |
| `OMNIBINDER_BUILD_SHARED` | ON | Also build the shared library (`libomnibinder.so` / `.dll`); set OFF for static-only |
| `OMNIBINDER_BUILD_HOST_IDLC` | ON on host / OFF when cross-compiling | Build the host-side `omni-idlc` |

### Run the built-in example

The minimal quick-start example is `examples/simple_example/` (4 source files + 2 IDL files):

```text
common.bidl     # one input struct + one output struct
example.bidl    # one RPC + one publish topic
cpp_server.cpp
cpp_client.cpp
c_server.c
c_client.c
```

```bash
# 1. Start ServiceManager
./build/target/bin/service_manager

# 2. Start the simple C++ server
./build/target/example/simple_cpp_server

# 3. Start the simple C++ client
./build/target/example/simple_cpp_client
```

C versions:

```bash
./build/target/example/simple_c_server
./build/target/example/simple_c_client
```

The full type/capability matrix is in `examples/all_type_example/`:

```bash
./build/target/example/example_cpp_sensor_server
./build/target/example/example_cpp_sensor_client
```

If you want to verify **how a downstream business project consumes OmniBinder build artifacts**, use the downstream example:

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

That example provides both C and CPP versions.
It demonstrates service-to-service RPC calls, topic subscription, and service online/offline tracking when the sensor service exits.

The full example in `examples/all_type_example/` covers:

- primitive RPCs (`EchoBool` ~ `EchoFloat64`, `EchoString`, `EchoBytes`)
- custom / nested struct RPCs (`EchoStatus`, `EchoConfig`, `EchoEnvelope`)
- array RPCs (`EchoIdArray`, `EchoLabelArray`, `EchoSensorArray`, `EchoBundle`)
- regular service methods (`GetLatestData`, `SetThreshold`, `ResetSensor`, `GetSensorCount`)
- topic broadcast (`SensorUpdate`)
- async request + topic result push (`RequestLatestDataAsync` + `AsyncResultReady`)
- client-side service online/offline watch

For the full example flow, refer to [examples/](examples/) and the [Examples Guide](docs/examples.en.md).

### Use omni-cli for inspection and debugging

**Basic mode (hex I/O):**

```bash
./build/target/bin/omni-cli list
./build/target/bin/omni-cli info SensorService
./build/target/bin/omni-cli call SensorService GetLatestData
```

**IDL-aware mode (JSON I/O):**

```bash
./build/target/bin/omni-cli --idl examples/all_type_example/sensor_service.bidl info SensorService
# Generate a copyable, editable call command with an IDL-derived argument template
./build/target/bin/omni-cli --idl examples/all_type_example/sensor_service.bidl pre-code SensorService SetThreshold
./build/target/bin/omni-cli --idl examples/all_type_example/sensor_service.bidl call SensorService GetLatestData
./build/target/bin/omni-cli --idl examples/all_type_example/sensor_service.bidl call SensorService SetThreshold \
  '{"command_type":1,"target":"sensor1","value":100}'
```

See the full guide in [omni-cli Usage Guide](docs/omni-tool-usage.en.md).

**Output example:**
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

> `sm_host` in `runtime.init(sm_host, sm_port)` is the `ServiceManager` the current process connects to.
> `runtime.setRegisterHost(...)` or `service.setRegisterHost(...)` is the address written into
> `ServiceInfo.host` when the service registers with the `ServiceManager`, that is, the address other
> machines use to connect directly to that service later. In cross-machine deployments these two
> addresses usually differ and must not be mixed up.
>
> On the TCP path, the synchronous `invoke()` first writes the complete request to the socket within
> the timeout budget, and only enters the reply-wait phase after the request is actually sent.
> On a slow cross-device link, if sending itself takes long, the timeout shows up in the send phase
> first, rather than "queued locally but reply timed out early".

---

## Programming example

### Define an interface (IDL)

The complete, self-contained generation input is [`examples/all_type_example/sensor_service.bidl`](examples/all_type_example/sensor_service.bidl), together with its imported
[`examples/all_type_example/common_types.bidl`](examples/all_type_example/common_types.bidl). Run the command below from the repository root. Prefer these checked-in examples
over copying an abbreviated snippet that can drift from the generated API.

Generate C++ Stub/Proxy code with `omni-idlc`:

```bash
mkdir -p generated/
./build/target/bin/omni-idlc --lang=cpp --output=generated/ examples/all_type_example/sensor_service.bidl
```

### Server

```cpp
#include "sensor_service.bidl.h"

template <typename T>
T unwrap(omnibinder::Result<T> r) { return r.value(); } // error handling omitted for brevity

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
    std::thread owner([&runtime]() { runtime.start(); });
    while (running) {
        demo::SensorUpdate msg;
        ...
        service.PublishSensorUpdate(msg);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    runtime.stop();
    owner.join();
}
```

### Client

```cpp
#include "sensor_service.bidl.h"

int main() {
    omnibinder::OmniRuntime runtime;
    runtime.init("127.0.0.1", 9900);

    demo::SensorServiceProxy proxy(runtime);
    std::thread owner([&runtime]() { runtime.start(); });
    while (!proxy.isConnected()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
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
        // keyed latest-only update for this topic
    });

    proxy.SubscribeAsyncResultReady([](const demo::AsyncResultReadyUpdate& update) {
        if (update.reset || update.snapshot_end || update.removed) return;
        const demo::AsyncResultReady& msg = update.value;
        // async result pushed back through topic
    });

    demo::AsyncRequest req;
    req.request_id = 42;
    req.client_tag = "cpp-client";
    common::StatusResponse ack = unwrap(proxy.RequestLatestDataAsync(req));

    proxy.OnServiceDied([]() {
        // service service online/offline watch
    });

    while (running) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    runtime.stop();
    owner.join();
}
```

See the complete syntax in [IDL Specification](docs/idl-specification.en.md) and the full examples in [Examples Guide](docs/examples.en.md).

---

## Architecture overview

From a responsibility perspective, OmniBinder can be viewed as a **communication bridge middleware** between business services:

- **Upward**: exposes a unified service-oriented programming model
- **Downward**: hides the differences between same-host IPC and cross-host RPC
- **Sideways**: connects services into a discoverable, callable, and broadcast-capable distributed collaboration network

```text
┌─────────────────────────────────────────────────────┐
│                   ServiceManager                    │
│   (registration / discovery / heartbeat / topics)  │
└──────────┬──────────────────────────┬───────────────┘
           │ TCP control channel      │ TCP control channel
     ┌─────┴──────┐            ┌──────┴─────┐
     │ Service A   │◄──────────►│ Service B   │
     │ (provider)  │  SHM/TCP   │ (consumer)  │
     └─────────────┘  data path └─────────────┘
```

- **Control path**: all services talk to ServiceManager over TCP for registration, discovery, heartbeat, and control-plane operations
- **Data path**: services communicate directly; same-host traffic uses SHM automatically, cross-host traffic uses TCP
- **Automatic selection**: `host_id` is used to determine whether SHM can be used

See [Architecture Design](docs/architecture.md) for more details.

---

## Runtime and observability

Current runtime capabilities include:

- thread-safe access to `OmniRuntime` public APIs
- basic ServiceManager reconnect and control-plane recovery
- lightweight runtime statistics: `RuntimeStats / getStats / resetStats`
- standardized error-log keywords for easy grep and log-platform search

Useful log keywords include:

- `sm_connect_failed`
- `sm_connect_timeout`
- `sm_connection_lost`
- `sm_reconnect_begin`
- `sm_reconnect_success`
- `rpc_timeout`
- `data_connect_failed`
- `data_connect_fallback`

Related tests include:

- `test_threadsafe_client_and_reconnect`
- `test_runtime_stats`
- `test_error_logging`

---

## Documentation

| Document | Description |
|---|---|
| [Architecture Design](docs/architecture.md) | System architecture, component descriptions, communication flows, threading model |
| [Internal Architecture](docs/architecture-internals.md) | Internal runtime details for secondary developers, data flows, memory model |
| [Communication Protocol](docs/protocol.md) | Binary protocol format, message types, serialization rules, communication sequences |
| [API Reference](docs/api-reference.md) | Complete API for OmniRuntime / Service / Buffer and other core classes |
| [Memory Guide](docs/memory-guide.md) | C / C++ application-side allocation, lifetime, and cleanup rules (Chinese) |
| [IDL Specification](docs/idl-specification.md) | `.bidl` syntax, type system, and code-generation rules |
| [IDL Specification (EN)](docs/idl-specification.en.md) | English version of the IDL specification |
| [ARM Cross-Compilation Guide](docs/cross-compiling-arm.md) | Host/Target separated build, ARM toolchain, deployment recommendations |
| [omni-cli Usage Guide](docs/omni-tool-usage.md) | CLI usage, JSON mode, and service inspection examples |
| [omni-cli Usage Guide (EN)](docs/omni-tool-usage.en.md) | English version of the omni-cli guide |
| [Testing Guide](docs/testing-guide.md) | Test case descriptions, startup methods, recommended execution |
| [Examples Guide](docs/examples.md) | Complete server/client examples, cross-board communication examples |
| [Examples Guide (EN)](docs/examples.en.md) | English version of the examples guide |
| [Downstream Example](examples/artifact_examples/README.en.md) | Building downstream projects with installed OmniBinder artifacts |
| [Release Features](RELEASE_FEATURES.md) | Core capabilities, deliverables, and applicable scenarios of the current release |
| [Changelog](CHANGELOG.md) | Release history, 2.0.0 breaking changes, upgrade steps |
| [Performance Report (default low-latency)](docs/performance-report.md) | RPC/topic latency with `start(0, nullptr)` |
| [Performance Report (blocking)](docs/performance-report-blocking.md) | RPC/topic latency with the default blocking `start()` |

The Chinese documentation remains available in the original `.md` files.

---

## Project layout

```text
omnibinder/
├── include/omnibinder/            # Public headers
├── src/                           # Core library implementation
├── service_manager/               # ServiceManager process
├── tools/                         # omni-idlc and omni-cli sources
├── examples/
│   ├── simple_example/            # Minimal quick-start example (C/C++)
│   ├── all_type_example/          # Full type/capability matrix (C/C++)
│   └── artifact_examples/         # Downstream artifact-consumer example
├── tests/                         # Unit, integration, performance, and longevity tests
├── docs/                          # Project documentation
└── CMakeLists.txt
```

---

## Environment requirements

- **OS**: Linux / Windows / more platforms (see [Platform Porting Guide](docs/platform-porting.md))
- **Compiler**: GCC 4.8+, Clang 3.4+, MinGW 7.3+, or MSVC 2017+ with C++11 support
- **CMake**: 3.12+
- **External dependencies**: none

### Platform differences

| Feature | Linux | Windows |
|---------|-------|---------|
| I/O multiplexing | epoll | IOCP + select |
| Cross-process notification | eventfd | Named Pipe |
| Unix Domain Socket | AF_UNIX | TCP loopback (127.0.0.1) |
| Shared memory | POSIX SHM | Named File Mapping |
| Cross-process SHM | ✅ Fully supported | ✅ Fully supported |

---

## Running tests

```bash
cd build

ctest --output-on-failure

# Run the performance benchmark (default: low-latency busy-poll mode)
./target/test/test_performance -o ../docs/performance-report.md

# Blocking event-loop mode with lower CPU usage
./target/test/test_performance --poll-timeout-ms -1 -o ../docs/performance-report-blocking.md
```

> **Note**: the available tests depend on the platform and build configuration; Windows builds skip some tests that rely on POSIX/Linux behavior. Use the current output of `ctest -N` as the source of truth.

---

## License

MIT
