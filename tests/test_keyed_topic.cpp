// Keyed topic 运行时：独立 key latest-only、订阅快照、更新/删除/退订
#include <gtest/gtest.h>
#include "test_common.h"
#include "runtime_thread.h"
#include <omnibinder/omnibinder.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <thread>

using namespace omnibinder;
using namespace omnibinder::test;

namespace {

const uint16_t kTopicSmPort = 19994;

class TopicHostService : public Service {
public:
    TopicHostService() : Service("TopicHostService") {
        iface_.interface_id = fnv1a_32("TopicHostService");
        iface_.name = "TopicHostService";
    }
    const InterfaceInfo& interfaceInfo() const override { return iface_; }
protected:
    int onInvoke(uint32_t, const Buffer&, Buffer&) override { return 0; }
private:
    InterfaceInfo iface_;
};

bool waitUntilReady(OmniRuntime& runtime, int timeout_ms) {
    for (int waited = 0; waited < timeout_ms; waited += 20) {
        if (runtime.isReady()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return runtime.isReady();
}

Buffer makeTopicValue(const std::string& text) {
    Buffer buf;
    buf.writeString(text);
    return buf;
}

} // namespace

TEST(KeyedTopicIntegration, IndependentKeysSnapshotUpdatesRemovalAndUnsubscribe) {
    TestPid sm_pid = startProcess("./target/bin/service_manager", "--port", "19994",
                                  "--log-level", "3");
    ASSERT_GT(sm_pid, 0);
    struct SmGuard {
        TestPid pid;
        explicit SmGuard(TestPid p) : pid(p) {}
        ~SmGuard() { if (pid > 0) stopProcess(pid); }
    } sm_guard(sm_pid);
    ASSERT_TRUE(waitPortReady(kTopicSmPort, 30));

    OmniRuntime server;
    ASSERT_EQ(server.init("127.0.0.1", kTopicSmPort), 0);
    TopicHostService host;
    ASSERT_EQ(server.registerService(&host), 0);
    test::RuntimeThread server_owner(server);
    ASSERT_TRUE(waitUntilReady(server, 5000));

    ASSERT_EQ(server.publishTopicKey("GunStatus", 0x1234u, 1, makeTopicValue("idle")), 0);
    ASSERT_EQ(server.publishTopicKey("GunStatus", 0x1234u, 2, makeTopicValue("charging")), 0);

    OmniRuntime client;
    ASSERT_EQ(client.init("127.0.0.1", kTopicSmPort), 0);
    test::RuntimeThread client_owner(client);
    ASSERT_TRUE(waitUntilReady(client, 5000));

    std::mutex mu;
    std::map<uint64_t, std::string> values;
    std::string last_host;
    std::string last_instance;
    uint64_t last_epoch = 0;
    int reset_count = 0;
    int snapshot_count = 0;
    int update_count = 0;
    int remove_count = 0;
    int error_count = 0;
    TopicKeyedCallback callback = [&](const TopicKeyedUpdate& event, const Buffer& data) {
        std::lock_guard<std::mutex> lock(mu);
        if (event.reset) {
            values.clear();
            ++reset_count;
            return;
        }
        if (event.snapshot_end) return;
        last_host = event.host_id;
        last_instance = event.instance_id;
        last_epoch = event.epoch;
        if (event.removed) {
            values.erase(event.key);
            ++remove_count;
            return;
        }
        std::string text;
        if (data.size() > 0) {
            BufferView view(data.data(), data.size());
            ASSERT_TRUE(view.tryReadString(text));
        }
        if (event.snapshot) ++snapshot_count;
        else ++update_count;
        values[event.key] = text;
    };
    ASSERT_EQ(client.subscribeTopicKey("GunStatus", 0x1234u, callback,
        [&](uint32_t, ErrorCode, const Buffer&) {
            std::lock_guard<std::mutex> lock(mu);
            ++error_count;
        }), 0);

    auto waitFor = [&](const std::function<bool()>& predicate, int timeout_ms) {
        for (int waited = 0; waited < timeout_ms; waited += 20) {
            {
                std::lock_guard<std::mutex> lock(mu);
                if (predicate()) return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        std::lock_guard<std::mutex> lock(mu);
        return predicate();
    };

    ASSERT_TRUE(waitFor([&]() {
        return values.size() == 2u && values[1] == "idle" && values[2] == "charging";
    }, 3000));
    {
        std::lock_guard<std::mutex> lock(mu);
        EXPECT_EQ(reset_count, 1);
        EXPECT_EQ(snapshot_count, 2);
        EXPECT_EQ(update_count, 0);
        EXPECT_GE(last_epoch, 1u);
        EXPECT_FALSE(last_host.empty());
    }

    // 更新 key 1 不得影响 key 2。
    ASSERT_EQ(server.publishTopicKey("GunStatus", 0x1234u, 1, makeTopicValue("fault")), 0);
    ASSERT_TRUE(waitFor([&]() { return values[1] == "fault"; }, 2000));
    {
        std::lock_guard<std::mutex> lock(mu);
        EXPECT_EQ(values[2], "charging");
        EXPECT_EQ(update_count, 1);
    }

    // 删除 key 2，保留 key 1；之后新增 key 3。
    ASSERT_EQ(server.removeTopicKey("GunStatus", 2), 0);
    ASSERT_TRUE(waitFor([&]() { return values.find(2) == values.end(); }, 2000));
    ASSERT_EQ(server.publishTopicKey("GunStatus", 0x1234u, 3, makeTopicValue("ready")), 0);
    ASSERT_TRUE(waitFor([&]() { return values[3] == "ready"; }, 2000));
    {
        std::lock_guard<std::mutex> lock(mu);
        EXPECT_EQ(values[1], "fault");
        EXPECT_EQ(values.size(), 2u);
        EXPECT_EQ(remove_count, 1);
    }

    // 退订后不再收到后续更新。
    ASSERT_EQ(client.unsubscribeTopicKey("GunStatus"), 0);
    ASSERT_EQ(server.publishTopicKey("GunStatus", 0x1234u, 1, makeTopicValue("offline")), 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    {
        std::lock_guard<std::mutex> lock(mu);
        EXPECT_EQ(values[1], "fault");
        EXPECT_EQ(error_count, 0);
    }

    // 重新订阅：reset 清空旧表，再以当前 key 表（不含已删除 key2）重建快照。
    std::mutex mu2;
    std::map<uint64_t, std::string> values2;
    int reset2 = 0;
    int snapshot2 = 0;
    TopicKeyedCallback callback2 = [&](const TopicKeyedUpdate& event, const Buffer& data) {
        std::lock_guard<std::mutex> lock(mu2);
        if (event.reset) { values2.clear(); ++reset2; return; }
        if (event.snapshot_end) return;
        if (event.removed) { values2.erase(event.key); return; }
        std::string text;
        if (data.size() > 0) {
            BufferView view(data.data(), data.size());
            EXPECT_TRUE(view.tryReadString(text));
        }
        if (event.snapshot) ++snapshot2;
        values2[event.key] = text;
    };
    ASSERT_EQ(client.subscribeTopicKey("GunStatus", 0x1234u, callback2, nullptr), 0);
    for (int waited = 0; waited < 2000; ++waited) {
        {
            std::lock_guard<std::mutex> lock(mu2);
            if (values2.size() == 2u && values2[1] == "offline" && values2[3] == "ready")
                break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    {
        std::lock_guard<std::mutex> lock(mu2);
        EXPECT_EQ(reset2, 1);
        EXPECT_EQ(snapshot2, 2);
        ASSERT_EQ(values2.size(), 2u);
        EXPECT_EQ(values2[1], "offline");
        EXPECT_EQ(values2[3], "ready");
        EXPECT_EQ(values2.find(2), values2.end());
    }
    ASSERT_EQ(client.unsubscribeTopicKey("GunStatus"), 0);

    client_owner.stop();
    server_owner.stop();
}
