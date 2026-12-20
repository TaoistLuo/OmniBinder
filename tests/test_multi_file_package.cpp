// 多文件同 package IDL 生成的多个服务在同一个 OmniRuntime 中注册与调用
#include <gtest/gtest.h>
#include "test_common.h"
#include "runtime_thread.h"
#include "demomf.bidl.h"
#include <omnibinder/omnibinder.h>
#include <atomic>
#include <chrono>
#include <thread>

using namespace omnibinder;
using namespace omnibinder::test;

namespace {

const uint16_t kSmPort = 19993;

class SensorImpl : public demomf::SensorServiceStub {
public:
    demomf::SensorData GetLatestData() override {
        demomf::SensorData data;
        data.sensor_id = 7;
        data.temperature = 25.5;
        return data;
    }
    demomf::Status Calibrate(const demomf::SensorData& input) override {
        demomf::Status status;
        status.code = input.sensor_id;
        status.message = "calibrated";
        return status;
    }
};

class ControlImpl : public demomf::ControlServiceStub {
public:
    ControlImpl() : last_reset(-1) {}
    void ResetSensor(int32_t sensor_id) override {
        last_reset.store(sensor_id);
    }
    demomf::Status ResetSensorAndReport(int32_t sensor_id) override {
        last_reset.store(sensor_id);
        demomf::Status status;
        status.code = 0;
        status.message = "reset";
        return status;
    }
    std::atomic<int32_t> last_reset;
};

bool waitUntilReady(OmniRuntime& runtime, int timeout_ms) {
    for (int waited = 0; waited < timeout_ms; waited += 20) {
        if (runtime.isReady()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return runtime.isReady();
}

} // namespace

TEST(MultiFilePackageIntegration, SameRuntimeRegistersServicesFromSamePackageFiles) {
    TestPid sm_pid = startProcess("./target/bin/service_manager", "--port", "19993",
                                  "--log-level", "3");
    ASSERT_GT(sm_pid, 0);
    struct SmGuard {
        TestPid pid;
        explicit SmGuard(TestPid p) : pid(p) {}
        ~SmGuard() { if (pid > 0) stopProcess(pid); }
    } sm_guard(sm_pid);
    ASSERT_TRUE(waitPortReady(kSmPort, 30));

    OmniRuntime server;
    ASSERT_EQ(server.init("127.0.0.1", kSmPort), 0);
    SensorImpl sensor;
    ControlImpl control;
    ASSERT_EQ(server.registerService(&sensor), 0);
    ASSERT_EQ(server.registerService(&control), 0);
    test::RuntimeThread server_owner(server);
    ASSERT_TRUE(waitUntilReady(server, 5000));

    OmniRuntime client;
    ASSERT_EQ(client.init("127.0.0.1", kSmPort), 0);
    demomf::SensorServiceProxy sensor_proxy(client);
    demomf::ControlServiceProxy control_proxy(client);
    test::RuntimeThread client_owner(client);
    for (int waited = 0; waited < 5000 && !(sensor_proxy.isConnected()
                                             && control_proxy.isConnected());
         waited += 20) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_TRUE(sensor_proxy.isConnected());
    ASSERT_TRUE(control_proxy.isConnected());

    auto latest = sensor_proxy.GetLatestData();
    ASSERT_TRUE(latest.ok()) << latest.error();
    EXPECT_EQ(latest.value().sensor_id, 7);
    EXPECT_DOUBLE_EQ(latest.value().temperature, 25.5);

    demomf::SensorData input;
    input.sensor_id = 42;
    input.temperature = 20.0;
    auto calibrated = sensor_proxy.Calibrate(input);
    ASSERT_TRUE(calibrated.ok()) << calibrated.error();
    EXPECT_EQ(calibrated.value().code, 42);
    EXPECT_EQ(calibrated.value().message, "calibrated");

    EXPECT_EQ(control_proxy.ResetSensor(1234), 0);
    for (int waited = 0; waited < 2000 && control.last_reset.load() != 1234; waited += 10) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(control.last_reset.load(), 1234);
}


TEST(MultiFilePackageIntegration, SameRuntimeHostsServicesAndConnectsGeneratedProxies) {
    TestPid sm_pid = startProcess("./target/bin/service_manager", "--port", "19993",
                                  "--log-level", "3");
    ASSERT_GT(sm_pid, 0);
    struct SmGuard {
        TestPid pid;
        explicit SmGuard(TestPid p) : pid(p) {}
        ~SmGuard() { if (pid > 0) stopProcess(pid); }
    } sm_guard(sm_pid);
    ASSERT_TRUE(waitPortReady(kSmPort, 30));

    OmniRuntime runtime;
    ASSERT_EQ(runtime.init("127.0.0.1", kSmPort), 0);
    SensorImpl sensor;
    ControlImpl control;
    ASSERT_EQ(runtime.registerService(&sensor), 0);
    ASSERT_EQ(runtime.registerService(&control), 0);

    // 同一 runtime 既托管本地服务，也挂载指向这些服务的生成 Proxy
    demomf::SensorServiceProxy sensor_proxy(runtime);
    demomf::ControlServiceProxy control_proxy(runtime);
    test::RuntimeThread owner(runtime);
    for (int waited = 0; waited < 5000
         && !(runtime.isReady() && sensor_proxy.isConnected() && control_proxy.isConnected());
         waited += 20) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_TRUE(runtime.isReady());
    ASSERT_TRUE(sensor_proxy.isConnected());
    ASSERT_TRUE(control_proxy.isConnected());

    auto latest = sensor_proxy.GetLatestData();
    ASSERT_TRUE(latest.ok()) << latest.error();
    EXPECT_EQ(latest.value().sensor_id, 7);
    EXPECT_DOUBLE_EQ(latest.value().temperature, 25.5);

    demomf::SensorData input;
    input.sensor_id = 55;
    input.temperature = 21.0;
    auto calibrated = sensor_proxy.Calibrate(input);
    ASSERT_TRUE(calibrated.ok()) << calibrated.error();
    EXPECT_EQ(calibrated.value().code, 55);
    EXPECT_EQ(calibrated.value().message, "calibrated");

    EXPECT_EQ(control_proxy.ResetSensor(4321), 0);
    for (int waited = 0; waited < 2000 && control.last_reset.load() != 4321; waited += 10) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(control.last_reset.load(), 4321);
}
