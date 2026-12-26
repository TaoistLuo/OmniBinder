// Keyed topic 多实例来源隔离：同服务名 + 不同 instance_id 各自维护 version/key 表
#include <gtest/gtest.h>
#include "test_common.h"
#include "runtime_thread.h"
#include <omnibinder/omnibinder.h>
#include "keyed_topic_multi_instance.bidl.h"
#include "keyed_topic_multi_instance.bidl_c.h"

#include <atomic>
#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace omnibinder;
using namespace omnibinder::test;

namespace {

const uint16_t kMultiSmPort = 19997;

class ChargerService : public keyedmi::ChargerStub {
public:
    ChargerService() {}
    int32_t Ping() override { return 0; }
};

bool waitReadyFor(OmniRuntime& runtime, int timeout_ms) {
    for (int waited = 0; waited < timeout_ms; waited += 20) {
        if (runtime.isReady()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return runtime.isReady();
}

bool waitForPredicate(const std::function<bool()>& predicate, int timeout_ms) {
    for (int waited = 0; waited < timeout_ms; waited += 20) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return predicate();
}

struct CCollector {
    std::mutex mu;
    std::map<std::pair<std::string, uint32_t>, int32_t> values;
    std::map<std::pair<std::string, uint32_t>, uint64_t> versions;
    std::map<std::pair<std::string, uint32_t>, std::string> services;
};

void onCUpdate(const keyedmi_GunStatusUpdate* update, void* user_data) {
    if (!update || !user_data) return;
    CCollector* collector = static_cast<CCollector*>(user_data);
    std::lock_guard<std::mutex> lock(collector->mu);
    const std::string instance = update->instance_id ? update->instance_id : "";
    const std::pair<std::string, uint32_t> id(instance, update->gun_id);
    if (update->flags & OMNI_TOPIC_FLAG_RESET) {
        for (std::map<std::pair<std::string, uint32_t>, int32_t>::iterator it =
                 collector->values.begin(); it != collector->values.end();) {
            if (it->first.first == instance) {
                collector->values.erase(it++);
            } else {
                ++it;
            }
        }
        for (std::map<std::pair<std::string, uint32_t>, uint64_t>::iterator it =
                 collector->versions.begin(); it != collector->versions.end();) {
            if (it->first.first == instance) {
                collector->versions.erase(it++);
            } else {
                ++it;
            }
        }
        return;
    }
    if (update->flags & OMNI_TOPIC_FLAG_SNAPSHOT_END) return;
    if (update->flags & OMNI_TOPIC_FLAG_REMOVED) {
        collector->values.erase(id);
        collector->versions.erase(id);
        return;
    }
    collector->values[id] = update->value.power_w;
    collector->versions[id] = update->version;
    collector->services[id] = update->publisher_service ? update->publisher_service : "";
}

} // namespace

TEST(KeyedTopicMultiInstance, GeneratedCppAndCProxiesIsolateSources) {
    TestPid sm_pid = startProcess("./target/bin/service_manager", "--port", "19997",
                                  "--log-level", "3");
    ASSERT_GT(sm_pid, 0);
    struct SmGuard {
        TestPid pid;
        explicit SmGuard(TestPid p) : pid(p) {}
        ~SmGuard() { if (pid > 0) stopProcess(pid); }
    } sm_guard(sm_pid);
    ASSERT_TRUE(waitPortReady(kMultiSmPort, 30));

    OmniRuntime server_a;
    ASSERT_EQ(server_a.init("127.0.0.1", kMultiSmPort), 0);
    ChargerService service_a;
    service_a.setInstanceId("inst-a");
    ASSERT_EQ(server_a.registerService(&service_a), 0);
    test::RuntimeThread owner_a(server_a);
    ASSERT_TRUE(waitReadyFor(server_a, 5000));

    OmniRuntime server_b;
    ASSERT_EQ(server_b.init("127.0.0.1", kMultiSmPort), 0);
    ChargerService service_b;
    service_b.setInstanceId("inst-b");
    ASSERT_EQ(server_b.registerService(&service_b), 0);
    test::RuntimeThread owner_b(server_b);
    ASSERT_TRUE(waitReadyFor(server_b, 5000));

    keyedmi::GunStatus status;
    status.power_w = 11;
    ASSERT_EQ(service_a.PublishGunStatus(1u, status), 0);
    status.power_w = 22;
    ASSERT_EQ(service_b.PublishGunStatus(1u, status), 0);

    OmniRuntime client;
    ASSERT_EQ(client.init("127.0.0.1", kMultiSmPort), 0);
    keyedmi::ChargerProxy proxy(client);
    test::RuntimeThread client_owner(client);
    ASSERT_TRUE(waitReadyFor(client, 5000));

    std::mutex mu;
    std::map<std::pair<std::string, uint32_t>, int32_t> values;
    std::map<std::pair<std::string, uint32_t>, uint64_t> versions;
    std::map<std::pair<std::string, uint32_t>, std::string> services;
    proxy.SubscribeGunStatus([&](const keyedmi::GunStatusUpdate& update) {
        std::lock_guard<std::mutex> lock(mu);
        const std::pair<std::string, uint32_t> id(update.instance_id, update.gun_id);
        if (update.reset) {
            for (std::map<std::pair<std::string, uint32_t>, int32_t>::iterator it =
                     values.begin(); it != values.end();) {
                if (it->first.first == update.instance_id) values.erase(it++);
                else ++it;
            }
            for (std::map<std::pair<std::string, uint32_t>, uint64_t>::iterator it =
                     versions.begin(); it != versions.end();) {
                if (it->first.first == update.instance_id) versions.erase(it++);
                else ++it;
            }
            return;
        }
        if (update.snapshot_end) return;
        if (update.removed) {
            values.erase(id);
            versions.erase(id);
            return;
        }
        values[id] = update.value.power_w;
        versions[id] = update.version;
        services[id] = update.publisher_service;
    });

    CCollector c_collector;
    omni_runtime_t* c_runtime = omni_runtime_create();
    ASSERT_NE(c_runtime, nullptr);
    ASSERT_EQ(omni_runtime_init(c_runtime, "127.0.0.1", kMultiSmPort), 0);
    keyedmi_Charger_proxy c_proxy;
    keyedmi_Charger_proxy_init(&c_proxy, c_runtime);
    std::thread c_thread([&]() { omni_runtime_start(c_runtime); });
    ASSERT_EQ(keyedmi_Charger_proxy_subscribe_gun_status(&c_proxy, onCUpdate, &c_collector), 0);

    // 两个实例的 key=1/version=1 都是独立合法的；同 version 不得互相吞掉。
    ASSERT_TRUE(waitForPredicate([&]() {
        std::lock_guard<std::mutex> lock(mu);
        return values.size() == 2u
            && values[std::make_pair(std::string("inst-a"), 1u)] == 11
            && values[std::make_pair(std::string("inst-b"), 1u)] == 22;
    }, 5000));
    ASSERT_TRUE(waitForPredicate([&]() {
        std::lock_guard<std::mutex> lock(c_collector.mu);
        return c_collector.values.size() == 2u
            && c_collector.values[std::make_pair(std::string("inst-a"), 1u)] == 11
            && c_collector.values[std::make_pair(std::string("inst-b"), 1u)] == 22;
    }, 5000));
    {
        std::lock_guard<std::mutex> lock(mu);
        EXPECT_EQ(services[std::make_pair(std::string("inst-a"), 1u)], "Charger");
        EXPECT_EQ(services[std::make_pair(std::string("inst-b"), 1u)], "Charger");
        EXPECT_EQ(versions[std::make_pair(std::string("inst-a"), 1u)], 1u);
        EXPECT_EQ(versions[std::make_pair(std::string("inst-b"), 1u)], 1u);
    }
    {
        std::lock_guard<std::mutex> lock(c_collector.mu);
        EXPECT_EQ(c_collector.versions[std::make_pair(std::string("inst-a"), 1u)], 1u);
        EXPECT_EQ(c_collector.versions[std::make_pair(std::string("inst-b"), 1u)], 1u);
        EXPECT_EQ(c_collector.services[std::make_pair(std::string("inst-a"), 1u)], "Charger");
        EXPECT_EQ(c_collector.services[std::make_pair(std::string("inst-b"), 1u)], "Charger");
    }

    // A 更新同 key，B 原值保持不变；B 的同一 version 不会被 A 的 seen 状态过滤。
    status.power_w = 12;
    ASSERT_EQ(service_a.PublishGunStatus(1u, status), 0);
    ASSERT_TRUE(waitForPredicate([&]() {
        std::lock_guard<std::mutex> lock(mu);
        return values[std::make_pair(std::string("inst-a"), 1u)] == 12
            && values[std::make_pair(std::string("inst-b"), 1u)] == 22;
    }, 3000));
    ASSERT_TRUE(waitForPredicate([&]() {
        std::lock_guard<std::mutex> lock(c_collector.mu);
        return c_collector.values[std::make_pair(std::string("inst-a"), 1u)] == 12
            && c_collector.values[std::make_pair(std::string("inst-b"), 1u)] == 22;
    }, 3000));

    // A 删除 key 不得删除 B 的同名 key。
    ASSERT_EQ(service_a.RemoveGunStatus(1u), 0);
    ASSERT_TRUE(waitForPredicate([&]() {
        std::lock_guard<std::mutex> lock(mu);
        return values.find(std::make_pair(std::string("inst-a"), 1u)) == values.end()
            && values[std::make_pair(std::string("inst-b"), 1u)] == 22;
    }, 3000));
    ASSERT_TRUE(waitForPredicate([&]() {
        std::lock_guard<std::mutex> lock(c_collector.mu);
        return c_collector.values.find(std::make_pair(std::string("inst-a"), 1u))
                   == c_collector.values.end()
            && c_collector.values[std::make_pair(std::string("inst-b"), 1u)] == 22;
    }, 3000));

    EXPECT_EQ(keyedmi_Charger_proxy_unsubscribe_gun_status(&c_proxy), 0);
    keyedmi_Charger_proxy_destroy(&c_proxy);
    omni_runtime_stop(c_runtime);
    c_thread.join();
    omni_runtime_destroy(c_runtime);

    proxy.UnsubscribeGunStatus();
    client_owner.stop();
    owner_b.stop();
    owner_a.stop();
}
