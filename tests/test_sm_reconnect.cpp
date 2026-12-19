#include <gtest/gtest.h>
#include "test_common.h"
#include "runtime_thread.h"
#include <omnibinder/runtime.h>
#include <omnibinder/service.h>
#include <thread>
#include <chrono>

using namespace omnibinder;
using namespace omnibinder::test;

static const uint16_t SM_PORT = 19916;
static const uint32_t METHOD_ECHO = fnv1a_32("Echo");
static const uint32_t METHOD_SLOW_ECHO = fnv1a_32("SlowEcho");
static const uint32_t IFACE_ID = fnv1a_32("ReconnectService");

class ReconnectService : public Service {
public:
    ReconnectService() : Service("ReconnectService") {
        iface_.interface_id = IFACE_ID;
        iface_.name = "ReconnectService";
        iface_.methods.push_back(MethodInfo(METHOD_ECHO, "Echo"));
        iface_.methods.push_back(MethodInfo(METHOD_SLOW_ECHO, "SlowEcho"));
        // start() 激活服务阶段统一向 SM 发布，避免测试线程提前驱动 runtime
        declarePublishedTopic("reconnect/topic", 0, 0);
    }
    const char* serviceName() const override { return "ReconnectService"; }
    const InterfaceInfo& interfaceInfo() const override { return iface_; }
protected:
    int onInvoke(uint32_t method_id, const Buffer& request, Buffer& response) override {
        if (method_id == METHOD_SLOW_ECHO) {
            // 阻塞服务端 owner loop，制造"请求已到达、回复晚于 SM 重连尝试"的时序
            platform::sleepMs(4000);
        }
        if ((method_id == METHOD_ECHO || method_id == METHOD_SLOW_ECHO) && request.size() > 0) {
            if (!response.writeRaw(request.data(), request.size())) return static_cast<int>(ErrorCode::ERR_SERIALIZE);
        }
        return 0;
    }
private:
    InterfaceInfo iface_;
};

struct SmReconnectServerCtx {
    OmniRuntime runtime;
    ReconnectService service;
    std::atomic<bool> registered;
    SmReconnectServerCtx() : registered(false) {}
};

static bool waitReady(OmniRuntime& runtime, int attempts = 100) {
    for (int i = 0; i < attempts; ++i) {
        if (runtime.isReady()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return runtime.isReady();
}

static void smReconnectServerThread(void* arg) {
    SmReconnectServerCtx* ctx = static_cast<SmReconnectServerCtx*>(arg);
    if (ctx->runtime.init("127.0.0.1", SM_PORT) != 0) return;
    if (ctx->runtime.registerService(&ctx->service) != 0) return;
    // start() 阻塞驱动 owner event-loop，直到主线程 stop()
    ctx->runtime.start();
}

class SmReconnectTest : public ::testing::Test {
protected:
    static TestPid sm_pid_;
    static SmReconnectServerCtx* server_ctx_;
    static std::thread server_tid_;

    static void SetUpTestSuite() {
        sm_pid_ = startProcess("./target/bin/service_manager", "--port", "19916", "--log-level", "3");
        ASSERT_GT(sm_pid_, 0);
        ASSERT_TRUE(waitPortReady(SM_PORT, 30));

        server_ctx_ = new SmReconnectServerCtx();
        server_tid_ = std::thread(smReconnectServerThread, server_ctx_);
        for (int i = 0; i < 100 && !server_ctx_->registered.load(); ++i) {
            ServiceInfo info;
            if (waitReady(server_ctx_->runtime)
                && server_ctx_->runtime.lookupService("ReconnectService", info) == 0) {
                std::vector<std::string> topics;
                if (server_ctx_->runtime.queryPublishedTopics("ReconnectService", topics) == 0
                    && topics.size() == 1 && topics[0] == "reconnect/topic") {
                    server_ctx_->registered.store(true);
                }
            }
            if (!server_ctx_->registered.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
        ASSERT_TRUE(server_ctx_->registered.load());
    }

    static void TearDownTestSuite() {
        if (server_ctx_) {
            server_ctx_->runtime.stop();
        }
        if (server_tid_.joinable()) {
            server_tid_.join();
        }
        delete server_ctx_;
        server_ctx_ = nullptr;
        stopProcess(sm_pid_);
        sm_pid_ = 0;
    }
};

TestPid SmReconnectTest::sm_pid_ = 0;
SmReconnectServerCtx* SmReconnectTest::server_ctx_ = nullptr;
std::thread SmReconnectTest::server_tid_;

TEST_F(SmReconnectTest, InitialLookupAndInvoke) {
    OmniRuntime runtime;
    ASSERT_EQ(runtime.init("127.0.0.1", SM_PORT), 0);
    test::RuntimeThread owner(runtime);
    ASSERT_TRUE(waitReady(runtime));

    Buffer req, resp;
    const char* msg = "before-restart";
    req.writeRaw(msg, strlen(msg));
        ASSERT_EQ(runtime.connectService("ReconnectService"), 0);
        ASSERT_EQ(runtime.invoke("ReconnectService", IFACE_ID, METHOD_ECHO, 0, req, resp, 3000), 0);
    EXPECT_EQ(resp.size(), strlen(msg));
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(resp.data()), resp.size()),
              std::string(msg));
    std::vector<std::string> topics;
    ASSERT_EQ(runtime.queryPublishedTopics("ReconnectService", topics), 0);
    ASSERT_EQ(topics.size(), 1u);
    EXPECT_EQ(topics[0], "reconnect/topic");

    owner.stop();
}

TEST_F(SmReconnectTest, SmRestartRecovery) {
    OmniRuntime runtime;
    ASSERT_EQ(runtime.init("127.0.0.1", SM_PORT), 0);
    test::RuntimeThread owner(runtime);
    ASSERT_TRUE(waitReady(runtime));

    stopProcess(sm_pid_);
    std::this_thread::sleep_for(std::chrono::microseconds(300000));
    sm_pid_ = startProcess("./target/bin/service_manager", "--port", "19916", "--log-level", "3");
    ASSERT_GT(sm_pid_, 0);
    ASSERT_TRUE(waitPortReady(SM_PORT, 30));

    bool recovered = false;
    for (int i = 0; i < 80 && !recovered; ++i) {
        ServiceInfo info;
        if (runtime.lookupService("ReconnectService", info) == 0) {
            std::vector<std::string> topics;
            if (runtime.queryPublishedTopics("ReconnectService", topics) != 0
                || topics.size() != 1 || topics[0] != "reconnect/topic") {
                std::this_thread::sleep_for(std::chrono::microseconds(100000));
                continue;
            }
            Buffer req, resp;
            const char* msg = "after-restart";
            req.writeRaw(msg, strlen(msg));
            ASSERT_EQ(runtime.connectService("ReconnectService"), 0);
            if (runtime.invoke("ReconnectService", IFACE_ID, METHOD_ECHO, 0, req, resp, 3000) == 0) {
                std::string echoed(reinterpret_cast<const char*>(resp.data()), resp.size());
                if (echoed == msg) {
                    recovered = true;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::microseconds(100000));
    }
    EXPECT_TRUE(recovered);
    owner.stop();
}

/* @brief 数据面在途 RPC 不得被 SM 重连误伤
 * @details SM 在等待回复期间死亡，客户端心跳触发的重连尝试会失败并清理控制面等待槽；
 *          数据面槽独立，RPC 必须继续等待服务端回复。 */
TEST_F(SmReconnectTest, DataPlaneRpcSurvivesFailedSmReconnect) {
    OmniRuntime runtime;
    ASSERT_EQ(runtime.init("127.0.0.1", SM_PORT), 0);
    test::RuntimeThread owner(runtime);
    ASSERT_TRUE(waitReady(runtime));
    ASSERT_EQ(runtime.connectService("ReconnectService"), 0);

    Buffer req, resp;
    const char* payload = "slow-rpc-after-sm-dead";
    req.writeRaw(payload, strlen(payload));

    // 请求发出后立即杀掉 SM：服务端回复要 4s，客户端心跳在 ~3s 触发失败重连
    std::thread sm_killer([this]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        stopProcess(sm_pid_);
    });
    int ret = runtime.invoke("ReconnectService", IFACE_ID, METHOD_SLOW_ECHO, 0, req, resp, 8000);
    sm_killer.join();

    EXPECT_EQ(ret, 0);
    if (ret == 0) {
        EXPECT_EQ(std::string(reinterpret_cast<const char*>(resp.data()), resp.size()),
                  std::string(payload));
    }

    // 后续用例依赖 SM 存活：恢复 SM 后再结束
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    sm_pid_ = startProcess("./target/bin/service_manager", "--port", "19916", "--log-level", "3");
    ASSERT_GT(sm_pid_, 0);
    ASSERT_TRUE(waitPortReady(SM_PORT, 30));
    owner.stop();
}
