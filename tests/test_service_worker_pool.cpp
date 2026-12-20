// 固定共享 worker 线程池：慢回调隔离、嵌套跨服务调用、背压、注销保护
#include <gtest/gtest.h>
#include "test_common.h"
#include "runtime_thread.h"
#include "demomf.bidl.h"
#include <omnibinder/omnibinder.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>
#include <vector>

using namespace omnibinder;
using namespace omnibinder::test;

namespace {

const uint16_t kWorkerSmPort = 19995;

typedef std::chrono::steady_clock Clock;
typedef std::chrono::milliseconds Ms;

bool waitPredicate(const std::function<bool()>& pred, int timeout_ms) {
    for (int waited = 0; waited < timeout_ms; waited += 10) {
        if (pred()) return true;
        std::this_thread::sleep_for(Ms(10));
    }
    return pred();
}

class WorkerSensorImpl : public demomf::SensorServiceStub {
public:
    WorkerSensorImpl()
        : delay_ms(0), in_flight(0), max_in_flight(0), calls(0),
          nested_target(0), nested_result(0), control_proxy(NULL) {}

    demomf::SensorData GetLatestData() override {
        int cur = in_flight.fetch_add(1) + 1;
        int prev = max_in_flight.load();
        while (cur > prev && !max_in_flight.compare_exchange_weak(prev, cur)) {}
        calls.fetch_add(1);
        int d = delay_ms.load();
        if (d > 0) std::this_thread::sleep_for(Ms(d));

        int target = nested_target.load();
        int nested = 0;
        if (target != 0 && control_proxy) {
            auto r = control_proxy->ResetSensorAndReport(target);
            nested = r.ok() ? r.value().code : r.error();
        }
        nested_result.store(nested);
        demomf::SensorData data;
        data.sensor_id = target > 0 ? (nested == 0 ? target : -1) : 7;
        data.temperature = 25.5;
        in_flight.fetch_sub(1);
        return data;
    }

    demomf::Status Calibrate(const demomf::SensorData& input) override {
        demomf::Status status;
        status.code = input.sensor_id;
        status.message = "calibrated";
        return status;
    }

    std::atomic<int> delay_ms;
    std::atomic<int> in_flight;
    std::atomic<int> max_in_flight;
    std::atomic<int> calls;
    std::atomic<int> nested_target;
    std::atomic<int> nested_result;
    demomf::ControlServiceProxy* control_proxy;
};

class WorkerControlImpl : public demomf::ControlServiceStub {
public:
    WorkerControlImpl()
        : last_reset(-1), calls(0), in_flight(0), delay_ms(0),
          nested_status(-1), sensor_proxy(NULL) {}
    void ResetSensor(int32_t sensor_id) override {
        in_flight.fetch_add(1);
        calls.fetch_add(1);
        int d = delay_ms.load();
        if (d > 0) std::this_thread::sleep_for(Ms(d));
        last_reset.store(sensor_id);
        in_flight.fetch_sub(1);
    }
    demomf::Status ResetSensorAndReport(int32_t sensor_id) override {
        ResetSensor(sensor_id);
        int nested = 0;
        if (sensor_proxy) {
            demomf::SensorData data;
            data.sensor_id = sensor_id;
            auto r = sensor_proxy->Calibrate(data);
            if (!r.ok()) nested = r.error();
            else if (r.value().code != sensor_id) nested = r.value().code;
        }
        nested_status.store(nested);
        demomf::Status status;
        status.code = nested;
        status.message = "reset";
        return status;
    }
    std::atomic<int> last_reset;
    std::atomic<int> calls;
    std::atomic<int> in_flight;
    std::atomic<int> delay_ms;
    std::atomic<int> nested_status;
    demomf::SensorServiceProxy* sensor_proxy;
};

class WorkerPoolSmFixture : public ::testing::Test {
protected:
    WorkerPoolSmFixture() : sm_pid_(0) {}
    void SetUp() override {
        sm_pid_ = startProcess("./target/bin/service_manager", "--port", "19995",
                               "--log-level", "3");
        ASSERT_GT(sm_pid_, 0);
        ASSERT_TRUE(waitPortReady(kWorkerSmPort, 30));
    }
    void TearDown() override {
        if (sm_pid_ > 0) {
            stopProcess(sm_pid_);
            sm_pid_ = 0;
        }
    }
    TestPid sm_pid_;
};

class ClientCtx {
public:
    ClientCtx() : runtime(), sensor_proxy(runtime), control_proxy(runtime) {}
    ~ClientCtx() { stop(); }

    int start() {
        int ret = runtime.init("127.0.0.1", kWorkerSmPort);
        if (ret != 0) return ret;
        owner.reset(new RuntimeThread(runtime));
        return 0;
    }

    bool waitConnected(int timeout_ms) {
        return waitPredicate([this]() {
            return sensor_proxy.isConnected() && control_proxy.isConnected();
        }, timeout_ms);
    }

    void stop() {
        owner.reset();
    }

    OmniRuntime runtime;
    demomf::SensorServiceProxy sensor_proxy;
    demomf::ControlServiceProxy control_proxy;
    std::unique_ptr<RuntimeThread> owner;
};

class ServerCtx {
public:
    ServerCtx() : runtime(), sensor(), control(), owner() {}
    ~ServerCtx() { stop(); }

    int start(uint32_t workers, uint32_t queue_limit) {
        int ret = runtime.init("127.0.0.1", kWorkerSmPort);
        if (ret != 0) return ret;
        runtime.setWorkerThreads(workers);
        runtime.setWorkerQueueLimit(queue_limit);
        ret = runtime.registerService(&sensor);
        if (ret != 0) return ret;
        ret = runtime.registerService(&control);
        if (ret != 0) return ret;
        owner.reset(new RuntimeThread(runtime));
        waitPredicate([this]() { return runtime.isReady(); }, 3000);
        return 0;
    }

    void stop() { owner.reset(); }

    OmniRuntime runtime;
    WorkerSensorImpl sensor;
    WorkerControlImpl control;
    std::unique_ptr<RuntimeThread> owner;
};

TEST_F(WorkerPoolSmFixture, SlowHandlerDoesNotBlockOtherServiceRpc) {
    ServerCtx server;
    server.sensor.delay_ms.store(350);
    ASSERT_EQ(server.start(2, 64), 0);

    // 同步 API 在单个 runtime 内串行；用第二个客户端 runtime 发起并发 RPC
    ClientCtx slow_client;
    ClientCtx fast_client;
    ASSERT_EQ(slow_client.start(), 0);
    ASSERT_EQ(fast_client.start(), 0);
    ASSERT_TRUE(slow_client.waitConnected(5000));
    ASSERT_TRUE(fast_client.waitConnected(5000));

    std::atomic<int> slow_result(-999);
    std::thread slow_call([&slow_client, &slow_result]() {
        auto r = slow_client.sensor_proxy.GetLatestData();
        slow_result.store(r.ok() ? r.value().sensor_id : r.error());
    });
    ASSERT_TRUE(waitPredicate([&server]() { return server.sensor.in_flight.load() == 1; }, 1500));

    Clock::time_point start = Clock::now();
    auto reset_result = fast_client.control_proxy.ResetSensorAndReport(77);
    long long elapsed = std::chrono::duration_cast<Ms>(Clock::now() - start).count();
    ASSERT_TRUE(reset_result.ok()) << reset_result.error();
    EXPECT_EQ(reset_result.value().code, 0);
    EXPECT_EQ(server.control.last_reset.load(), 77);
    EXPECT_LT(elapsed, 150) << "other service RPC must not wait for the slow callback";

    slow_call.join();
    EXPECT_EQ(slow_result.load(), 7);
    EXPECT_EQ(server.sensor.max_in_flight.load(), 1);
    slow_client.stop();
    fast_client.stop();
    server.stop();
}

TEST_F(WorkerPoolSmFixture, WorkerCallbackCanSynchronouslyInvokeOtherService) {
    OmniRuntime runtime;
    ASSERT_EQ(runtime.init("127.0.0.1", kWorkerSmPort), 0);
    // A.a (Sensor.GetLatestData) -> B.a (Control.ResetSensorAndReport)
    //   -> A.b (Sensor.Calibrate)：需要至少 3 个 worker，回调完全并发
    runtime.setWorkerThreads(4);
    WorkerSensorImpl sensor;
    WorkerControlImpl control;
    ASSERT_EQ(runtime.registerService(&sensor), 0);
    ASSERT_EQ(runtime.registerService(&control), 0);

    // 同一 runtime 上的两个本地 Proxy，组成跨服务、跨方法的嵌套同步调用链
    demomf::ControlServiceProxy local_control(runtime);
    demomf::SensorServiceProxy local_sensor(runtime);
    sensor.control_proxy = &local_control;
    control.sensor_proxy = &local_sensor;
    sensor.nested_target.store(91);
    std::unique_ptr<RuntimeThread> server_owner(new RuntimeThread(runtime));
    ASSERT_TRUE(waitPredicate([&runtime, &local_control, &local_sensor]() {
        return runtime.isReady() && local_control.isConnected() && local_sensor.isConnected();
    }, 5000));

    ClientCtx client;
    ASSERT_EQ(client.start(), 0);
    ASSERT_TRUE(client.waitConnected(5000));
    auto result = client.sensor_proxy.GetLatestData();
    ASSERT_TRUE(result.ok()) << result.error();
    EXPECT_EQ(result.value().sensor_id, 91);
    EXPECT_EQ(sensor.nested_result.load(), 0);
    EXPECT_EQ(control.last_reset.load(), 91);
    EXPECT_EQ(control.nested_status.load(), 0);

    client.stop();
    server_owner.reset();
    EXPECT_EQ(local_control.ResetSensor(1), static_cast<int>(ErrorCode::ERR_NOT_RUNNING));
}

TEST_F(WorkerPoolSmFixture, GlobalQueueIsBoundedAndReturnsBusy) {
    ServerCtx server;
    server.sensor.delay_ms.store(600);
    // 2 worker + 等待队列上限 1：第 1、2 个并行执行，第 3 个排队，第 4 个立即 ERR_BUSY
    ASSERT_EQ(server.start(2, 1), 0);

    const int kClients = 4;
    std::vector<std::unique_ptr<ClientCtx> > clients;
    for (int i = 0; i < kClients; ++i) {
        clients.push_back(std::unique_ptr<ClientCtx>(new ClientCtx()));
        ASSERT_EQ(clients.back()->start(), 0);
    }
    for (int i = 0; i < kClients; ++i) {
        ASSERT_TRUE(clients[i]->waitConnected(5000));
    }

    std::atomic<bool> go(false);
    std::vector<int> results(kClients, 0);
    std::vector<std::thread> callers;
    for (int i = 0; i < kClients; ++i) {
        callers.push_back(std::thread([&, i]() {
            while (!go.load()) std::this_thread::yield();
            auto r = clients[i]->sensor_proxy.GetLatestData();
            results[i] = r.ok() ? 0 : r.error();
        }));
    }
    go.store(true);
    for (size_t i = 0; i < callers.size(); ++i) callers[i].join();

    int success = 0;
    int busy = 0;
    for (size_t i = 0; i < results.size(); ++i) {
        if (results[i] == 0) success++;
        if (results[i] == static_cast<int>(ErrorCode::ERR_BUSY)) busy++;
    }
    EXPECT_EQ(success, 3);
    EXPECT_EQ(busy, 1);
    EXPECT_EQ(server.sensor.max_in_flight.load(), 2);

    for (int i = 0; i < kClients; ++i) clients[i]->stop();
    server.stop();
}

TEST_F(WorkerPoolSmFixture, UnregisterRejectsWhileWorkerCallbackInFlight) {
    ServerCtx server;
    server.sensor.delay_ms.store(300);
    ASSERT_EQ(server.start(2, 16), 0);

    ClientCtx client;
    ASSERT_EQ(client.start(), 0);
    ASSERT_TRUE(client.waitConnected(5000));
    std::atomic<int> result(-999);
    std::thread call([&client, &result]() {
        auto r = client.sensor_proxy.GetLatestData();
        result.store(r.ok() ? r.value().sensor_id : r.error());
    });
    ASSERT_TRUE(waitPredicate([&server]() { return server.sensor.in_flight.load() == 1; }, 1500));

    EXPECT_EQ(server.runtime.unregisterService(&server.sensor),
              static_cast<int>(ErrorCode::ERR_BUSY));
    call.join();
    EXPECT_EQ(result.load(), 7);
    ASSERT_TRUE(waitPredicate([&server]() { return server.sensor.in_flight.load() == 0; }, 1500));
    EXPECT_EQ(server.runtime.unregisterService(&server.sensor), 0);

    client.stop();
    server.stop();
}

TEST_F(WorkerPoolSmFixture, ZeroQueueLimitUsesOnlyWorkerCapacity) {
    ServerCtx server;
    server.sensor.delay_ms.store(400);
    ASSERT_EQ(server.start(2, 0), 0); // 2 个 worker 执行，不排队

    const int kClients = 3;
    std::vector<std::unique_ptr<ClientCtx> > clients;
    for (int i = 0; i < kClients; ++i) {
        clients.push_back(std::unique_ptr<ClientCtx>(new ClientCtx()));
        ASSERT_EQ(clients.back()->start(), 0);
    }
    for (int i = 0; i < kClients; ++i) ASSERT_TRUE(clients[i]->waitConnected(5000));

    std::atomic<bool> go(false);
    std::vector<int> results(kClients, -999);
    std::vector<std::thread> callers;
    for (int i = 0; i < kClients; ++i) {
        callers.push_back(std::thread([&, i]() {
            while (!go.load()) std::this_thread::yield();
            auto r = clients[i]->sensor_proxy.GetLatestData();
            results[i] = r.ok() ? 0 : r.error();
        }));
    }
    go.store(true);
    for (size_t i = 0; i < callers.size(); ++i) callers[i].join();

    int success = 0;
    int busy = 0;
    for (size_t i = 0; i < results.size(); ++i) {
        if (results[i] == 0) success++;
        if (results[i] == static_cast<int>(ErrorCode::ERR_BUSY)) busy++;
    }
    EXPECT_EQ(success, 2);
    EXPECT_EQ(busy, 1);
    EXPECT_EQ(server.sensor.max_in_flight.load(), 2);

    for (int i = 0; i < kClients; ++i) clients[i]->stop();
    server.stop();
}

TEST_F(WorkerPoolSmFixture, SlowOneWayHandlerDoesNotBlockOtherServiceRpc) {
    ServerCtx server;
    server.control.delay_ms.store(350);
    ASSERT_EQ(server.start(2, 64), 0);

    ClientCtx sensor_client;
    ClientCtx control_client;
    ASSERT_EQ(sensor_client.start(), 0);
    ASSERT_EQ(control_client.start(), 0);
    ASSERT_TRUE(sensor_client.waitConnected(5000));
    ASSERT_TRUE(control_client.waitConnected(5000));

    Clock::time_point send_start = Clock::now();
    ASSERT_EQ(control_client.control_proxy.ResetSensor(55), 0);
    long long send_elapsed = std::chrono::duration_cast<Ms>(Clock::now() - send_start).count();
    EXPECT_LT(send_elapsed, 150);
    ASSERT_TRUE(waitPredicate([&server]() { return server.control.in_flight.load() == 1; }, 1500));

    Clock::time_point call_start = Clock::now();
    auto r = sensor_client.sensor_proxy.GetLatestData();
    long long elapsed = std::chrono::duration_cast<Ms>(Clock::now() - call_start).count();
    ASSERT_TRUE(r.ok()) << r.error();
    EXPECT_EQ(r.value().sensor_id, 7);
    EXPECT_LT(elapsed, 150);
    EXPECT_TRUE(waitPredicate([&server]() { return server.control.last_reset.load() == 55; }, 1500));

    sensor_client.stop();
    control_client.stop();
    server.stop();
}

TEST_F(WorkerPoolSmFixture, SameServiceCallbacksExecuteConcurrently) {
    ServerCtx server;
    server.sensor.delay_ms.store(300);
    ASSERT_EQ(server.start(2, 64), 0);

    ClientCtx client1;
    ClientCtx client2;
    ASSERT_EQ(client1.start(), 0);
    ASSERT_EQ(client2.start(), 0);
    ASSERT_TRUE(client1.waitConnected(5000));
    ASSERT_TRUE(client2.waitConnected(5000));

    std::atomic<int> r1(-999);
    std::atomic<int> r2(-999);
    std::thread t1([&]() {
        auto r = client1.sensor_proxy.GetLatestData();
        r1.store(r.ok() ? r.value().sensor_id : r.error());
    });
    std::thread t2([&]() {
        auto r = client2.sensor_proxy.GetLatestData();
        r2.store(r.ok() ? r.value().sensor_id : r.error());
    });
    // 同一服务的同一方法被两个 worker 同时执行（回调实现者必须线程安全）
    ASSERT_TRUE(waitPredicate([&server]() { return server.sensor.max_in_flight.load() >= 2; }, 2000));
    t1.join();
    t2.join();
    EXPECT_EQ(r1.load(), 7);
    EXPECT_EQ(r2.load(), 7);
    EXPECT_GE(server.sensor.max_in_flight.load(), 2);

    client1.stop();
    client2.stop();
    server.stop();
}

TEST_F(WorkerPoolSmFixture, StopWaitsForRunningWorkerCallback) {
    OmniRuntime runtime;
    ASSERT_EQ(runtime.init("127.0.0.1", kWorkerSmPort), 0);
    runtime.setWorkerThreads(2);
    WorkerSensorImpl sensor;
    WorkerControlImpl control;
    sensor.delay_ms.store(250);
    ASSERT_EQ(runtime.registerService(&sensor), 0);
    ASSERT_EQ(runtime.registerService(&control), 0);
    std::unique_ptr<RuntimeThread> server_owner(new RuntimeThread(runtime));
    ASSERT_TRUE(waitPredicate([&runtime]() { return runtime.isReady(); }, 3000));

    ClientCtx client;
    ASSERT_EQ(client.start(), 0);
    ASSERT_TRUE(client.waitConnected(5000));
    std::atomic<int> result(-999);
    std::thread call([&client, &result]() {
        auto r = client.sensor_proxy.GetLatestData();
        result.store(r.ok() ? r.value().sensor_id : r.error());
    });
    ASSERT_TRUE(waitPredicate([&sensor]() { return sensor.in_flight.load() == 1; }, 1500));

    Clock::time_point start = Clock::now();
    server_owner.reset();
    long long elapsed = std::chrono::duration_cast<Ms>(Clock::now() - start).count();
    EXPECT_GE(elapsed, 180);
    call.join();
    EXPECT_EQ(sensor.in_flight.load(), 0);
    client.stop();
}

} // namespace
