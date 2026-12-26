// test_idl_mismatch.cpp - IDL 不匹配检测测试
#include <gtest/gtest.h>
#include "test_common.h"
#include "runtime_thread.h"
#include "platform/platform_test.h"
#include <omnibinder/omnibinder.h>
#include <omnibinder/omnibinder_c.h>
#include <omnibinder/service.h>
#include <omnibinder/message.h>
#include "transport/tcp_connection.h"
#include <cstdio>
#include <fstream>
#include <thread>
#include <chrono>
#include <cstring>
#include <atomic>
#include <functional>

using namespace omnibinder;
using namespace omnibinder::test;

static const uint16_t SM_PORT = 19998;
static const uint32_t METHOD_ECHO  = fnv1a_32("echo");
static const uint32_t IFACE_ID     = fnv1a_32("IdlTestService");
static const uint32_t SERVER_HASH  = 0xABCD0001u;
static const uint32_t WRONG_HASH   = 0xDEAD0001u;

static bool connectTcp(TcpConnection& t, const char* host, uint16_t port) {
    int ret = t.connect(host, port);
    if (ret < 0) return false;
    if (ret == 1) {
        for (int i = 0; i < 100; ++i) {
            t.checkConnectComplete();
            if (t.state() == ConnectionState::CONNECTED) return true;
            std::this_thread::sleep_for(std::chrono::microseconds(10000));
        }
        return false;
    }
    return t.state() == ConnectionState::CONNECTED;
}

static bool sendMsg(TcpConnection& t, const Message& msg) {
    Buffer out; msg.serialize(out);
    return t.send(out.data(), out.size()) == static_cast<int>(out.size());
}

static bool recvMsg(TcpConnection& t, Message& msg, int timeout_ms) {
    Buffer input; uint8_t buf[2048];
    for (int i = 0; i < timeout_ms / 20; ++i) {
        int ret = t.recv(buf, sizeof(buf));
        if (ret > 0) {
            input.writeRaw(buf, static_cast<size_t>(ret));
            if (input.size() >= MESSAGE_HEADER_SIZE) {
                MessageHeader hdr;
                if (!Message::parseHeader(input.data(), input.size(), hdr)) return false;
                size_t total = MESSAGE_HEADER_SIZE + hdr.length + MESSAGE_CRC_SIZE;
                if (input.size() >= total) {
                    msg.header = hdr;
                    if (hdr.length > 0) msg.payload.assign(input.data() + MESSAGE_HEADER_SIZE, hdr.length);
                    return true;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::microseconds(20000));
    }
    return false;
}

static bool sendDataSessionHello(TcpConnection& t, uint32_t seq) {
    SessionHello hello;
    hello.runtime_id = "raw-idl";
    hello.incarnation_id = 1;
    hello.heartbeat_interval_ms = 3000;
    hello.requested_timeout_ms = 10000;
    hello.host_id = "raw-idl-host";
    hello.process_name = "raw-idl";
    hello.pid = static_cast<uint32_t>(platform::getPid());
    Message msg(MessageType::MSG_SESSION_HELLO, seq);
    if (!serializeSessionHello(hello, msg.payload) || !sendMsg(t, msg)) return false;
    Message reply;
    if (!recvMsg(t, reply, 2000)
        || reply.getType() != MessageType::MSG_SESSION_HELLO_ACK) {
        return false;
    }
    SessionHelloAck ack;
    BufferView view(reply.payload.data(), reply.payload.size());
    return deserializeSessionHelloAck(view, ack)
        && ack.status != SESSION_STATUS_REJECTED;
}

static bool sendControlSessionHello(TcpConnection& t, uint32_t seq,
                                    const std::string& runtime_id) {
    Message msg(MessageType::MSG_RUNTIME_HELLO, seq);
    RuntimeInfo info;
    info.pid = static_cast<uint32_t>(platform::getPid());
    info.process_name = runtime_id;
    info.session_version = SESSION_PROTOCOL_VERSION;
    info.runtime_id = runtime_id;
    info.incarnation_id = 1;
    info.heartbeat_interval_ms = 3000;
    info.requested_timeout_ms = 10000;
    info.host_id = "raw-idl-host";
    if (!serializeRuntimeInfo(info, msg.payload) || !sendMsg(t, msg)) return false;
    Message reply;
    if (!recvMsg(t, reply, 2000)
        || reply.getType() != MessageType::MSG_RUNTIME_HELLO_REPLY) {
        return false;
    }
    SessionHelloAck ack;
    BufferView view(reply.payload.data(), reply.payload.size());
    return deserializeSessionHelloAck(view, ack)
        && ack.status != SESSION_STATUS_REJECTED;
}

class EchoService : public Service {
public:
    EchoService() : Service("IdlTestService") {
        iface_.interface_id = IFACE_ID;
        iface_.name = "IdlTestService";
        MethodInfo mi(METHOD_ECHO, "echo", "uint32_t", "uint32_t");
        mi.idl_hash = SERVER_HASH;
        iface_.methods.push_back(mi);
    }
    const char* serviceName() const override { return "IdlTestService"; }
    const InterfaceInfo& interfaceInfo() const override { return iface_; }
    int onInvoke(uint32_t method_id, const Buffer& request, Buffer& response) override {
        if (method_id != METHOD_ECHO) return static_cast<int>(ErrorCode::ERR_METHOD_NOT_FOUND);
        uint32_t v = 0;
        BufferView(request.data(), request.size()).tryReadUint32(v);
        response.writeUint32(v + 1);
        return 0;
    }
protected:
    void onClientConnected(const std::string&) override {}
    void onClientDisconnected(const std::string&) override {}
    InterfaceInfo iface_;
};

static bool waitUntil(const std::function<bool()>& predicate, int attempts,
                      int sleep_ms = 100) {
    for (int i = 0; i < attempts; ++i) {
        if (predicate()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(sleep_ms));
    }
    return predicate();
}

static bool waitServiceRegistered(OmniRuntime& runtime, const char* name) {
    for (int i = 0; i < 200; ++i) {
        ServiceInfo info;
        if (runtime.lookupService(name, info) == 0) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

class IdlMismatchTest : public ::testing::Test {
protected:
    void SetUp() override {
        platform::netInit();
        sm_pid_ = startProcess("./target/bin/service_manager", "--port",
                               std::to_string(SM_PORT).c_str(), "--log-level", "3");
        ASSERT_GT(sm_pid_, 0);
        ASSERT_TRUE(waitPortReady(SM_PORT, 30));
    }
    void TearDown() override { stopProcess(sm_pid_); }
    TestPid sm_pid_;

    // 经线程安全的运行时查询获取已注册服务端口。Service::port() 由 owner 线程在
    // registerService 内写入，测试主线程直读会与 owner 线程构成数据竞争（TSan 可捕获）。
    static uint16_t lookupRegisteredPort(const char* service_name) {
        OmniRuntime probe;
        if (probe.init("127.0.0.1", SM_PORT) != 0) return 0;
        ServiceInfo info;
        uint16_t port = (probe.lookupService(service_name, info) == 0) ? info.port : 0;
        probe.stop();
        return port;
    }
};

TEST_F(IdlMismatchTest, InvokeWrongIdlHashReturnsMismatch) {
    OmniRuntime server;
    ASSERT_EQ(server.init("127.0.0.1", SM_PORT), 0);
    EchoService svc;
    ASSERT_EQ(server.registerService(&svc), 0);
    RuntimeThread server_owner(server);
    ASSERT_TRUE(waitServiceRegistered(server, "IdlTestService"));
    const uint16_t svc_port = lookupRegisteredPort("IdlTestService");
    ASSERT_TRUE(waitPortReady(svc_port, 10));

    TcpConnection rogue;
    ASSERT_TRUE(connectTcp(rogue, "127.0.0.1", svc_port));
    ASSERT_TRUE(sendDataSessionHello(rogue, 10));

    Message msg(MessageType::MSG_INVOKE, 1);
    msg.payload.writeUint32(IFACE_ID);
    msg.payload.writeUint32(WRONG_HASH);
    msg.payload.writeUint32(METHOD_ECHO);
    msg.payload.writeUint32(4);
    msg.payload.writeUint32(42);
    ASSERT_TRUE(sendMsg(rogue, msg));

    Message reply;
    ASSERT_TRUE(recvMsg(rogue, reply, 2000));

    int32_t status = 0;
    ASSERT_TRUE(BufferView(reply.payload.data(), reply.payload.size()).tryReadInt32(status));
    EXPECT_EQ(status, static_cast<int32_t>(ErrorCode::ERR_IDL_MISMATCH));
    rogue.close();
    server_owner.stop();
}

TEST_F(IdlMismatchTest, InvokeCorrectIdlHashSucceeds) {
    OmniRuntime server;
    ASSERT_EQ(server.init("127.0.0.1", SM_PORT), 0);
    EchoService svc;
    ASSERT_EQ(server.registerService(&svc), 0);
    RuntimeThread server_owner(server);
    ASSERT_TRUE(waitServiceRegistered(server, "IdlTestService"));
    const uint16_t svc_port = lookupRegisteredPort("IdlTestService");
    ASSERT_TRUE(waitPortReady(svc_port, 10));

    TcpConnection rogue;
    ASSERT_TRUE(connectTcp(rogue, "127.0.0.1", svc_port));
    ASSERT_TRUE(sendDataSessionHello(rogue, 11));

    Message msg(MessageType::MSG_INVOKE, 2);
    msg.payload.writeUint32(IFACE_ID);
    msg.payload.writeUint32(SERVER_HASH);
    msg.payload.writeUint32(METHOD_ECHO);
    msg.payload.writeUint32(4);
    msg.payload.writeUint32(42);
    ASSERT_TRUE(sendMsg(rogue, msg));

    Message reply;
    ASSERT_TRUE(recvMsg(rogue, reply, 2000));

    int32_t status = 0;
    ASSERT_TRUE(BufferView(reply.payload.data(), reply.payload.size()).tryReadInt32(status));
    EXPECT_EQ(status, 0);
    rogue.close();
    server_owner.stop();
}

TEST_F(IdlMismatchTest, InvokeWrongHashErrorLog) {
    OmniRuntime server;
    ASSERT_EQ(server.init("127.0.0.1", SM_PORT), 0);
    EchoService svc;
    ASSERT_EQ(server.registerService(&svc), 0);

    // stderr 重定向必须在 owner 线程启动之前完成、在其 join 之后恢复：
    // freopen/setbuf 会改写全局 stderr 的 FILE 缓冲，与 owner 线程并发 fprintf
    // 构成数据竞争（TSan 可捕获）
    const char* log_path = "/tmp/omni_idl_oneway_test.log";
    FILE* saved = stderr;
    FILE* cap = freopen(log_path, "w", stderr);
    ASSERT_NE(cap, nullptr);
    setbuf(stderr, NULL);

    {
        RuntimeThread server_owner(server);
        ASSERT_TRUE(waitServiceRegistered(server, "IdlTestService"));

        OmniRuntime client;
        ASSERT_EQ(client.init("127.0.0.1", SM_PORT), 0);
        RuntimeThread client_owner(client);
        ASSERT_TRUE(waitUntil([&client]() { return client.isReady(); }, 100));
        ASSERT_EQ(client.connectService("IdlTestService"), 0);

        // 用错误 hash 的阻塞 invoke：分发路径与 oneway 相同，且能保证服务端已处理该消息
        Buffer req, resp;
        req.writeUint32(99);
        int ret = client.invoke("IdlTestService", IFACE_ID, METHOD_ECHO, WRONG_HASH, req, resp, 5000);
        EXPECT_EQ(ret, static_cast<int>(ErrorCode::ERR_IDL_MISMATCH));

        client_owner.stop();
        server_owner.stop();
    }

    fflush(stderr);
    fclose(cap);
    stderr = saved;

    std::ifstream log(log_path);
    std::string content((std::istreambuf_iterator<char>(log)), {});
    EXPECT_NE(content.find("idl_mismatch"), std::string::npos);

    server.stop();
    platform::removeFile(log_path);
}

TEST_F(IdlMismatchTest, TopicSubscribeReturnsPublisherIdlHash) {
    TcpConnection sm_conn;
    ASSERT_TRUE(connectTcp(sm_conn, "127.0.0.1", SM_PORT));
    ASSERT_TRUE(sendControlSessionHello(sm_conn, 50, "raw-idl-sm"));

    {
        Message reg(MessageType::MSG_REGISTER, 100);
        ServiceInfo info;
        info.name = "TopicPub"; info.host = "127.0.0.1";
        info.port = 0; info.host_id = "t";
        InterfaceInfo iface; iface.interface_id = 0; iface.name = "TopicPub";
        info.interfaces.push_back(iface);
        serializeServiceInfo(info, reg.payload);
        ASSERT_TRUE(sendMsg(sm_conn, reg));
        Message reply; ASSERT_TRUE(recvMsg(sm_conn, reply, 2000));
        ASSERT_EQ(reply.getType(), MessageType::MSG_REGISTER_REPLY);
        bool reg_ok = false;
        ASSERT_TRUE(BufferView(reply.payload.data(), reply.payload.size()).tryReadBool(reg_ok));
        ASSERT_TRUE(reg_ok);
    }

    {
        Message pub(MessageType::MSG_PUBLISH_TOPIC, 200);
        ServiceInfo pub_info;
        pub_info.name = "TopicPub"; pub_info.host = "127.0.0.1";
        pub_info.port = 0; pub_info.host_id = "t";
        pub.payload.writeString("TestTopic");
        serializeServiceInfo(pub_info, pub.payload);
        pub.payload.writeUint32(SERVER_HASH);
        ASSERT_TRUE(sendMsg(sm_conn, pub));
        Message reply; ASSERT_TRUE(recvMsg(sm_conn, reply, 2000));
        ASSERT_EQ(reply.getType(), MessageType::MSG_PUBLISH_TOPIC_REPLY);
        bool pub_ok = false;
        ASSERT_TRUE(BufferView(reply.payload.data(), reply.payload.size()).tryReadBool(pub_ok));
        ASSERT_TRUE(pub_ok);
    }

    {
        Message sub(MessageType::MSG_SUBSCRIBE_TOPIC, 300);
        sub.payload.writeString("TestTopic");
        ASSERT_TRUE(sendMsg(sm_conn, sub));
        Message reply;
        ASSERT_TRUE(recvMsg(sm_conn, reply, 2000));
        ASSERT_EQ(reply.getType(), MessageType::MSG_SUBSCRIBE_TOPIC_REPLY);

        BufferView rv(reply.payload.data(), reply.payload.size());
        bool accepted = false;
        ASSERT_TRUE(rv.tryReadBool(accepted));
        ASSERT_TRUE(accepted);

        // 发布者已在线，SM 必须回带其 IDL hash；缺失即视为协议缺陷而非"跳过断言"
        ASSERT_GE(rv.remaining(), sizeof(uint32_t)) << "subscribe reply 必须携带 publisher idl hash";
        uint32_t hash = 0;
        ASSERT_TRUE(rv.tryReadUint32(hash));
        EXPECT_EQ(hash, SERVER_HASH);
    }
    sm_conn.close();
}

class NoHashService : public Service {
public:
    NoHashService() : Service("NoHashService") {
        iface_.interface_id = fnv1a_32("NoHashService");
        iface_.name = "NoHashService";
        iface_.methods.push_back(MethodInfo(METHOD_ECHO, "echo", "uint32_t", "uint32_t"));
    }
    const char* serviceName() const override { return "NoHashService"; }
    const InterfaceInfo& interfaceInfo() const override { return iface_; }
    int onInvoke(uint32_t method_id, const Buffer& request, Buffer& response) override {
        if (method_id != METHOD_ECHO) return static_cast<int>(ErrorCode::ERR_METHOD_NOT_FOUND);
        uint32_t v = 0;
        BufferView(request.data(), request.size()).tryReadUint32(v);
        response.writeUint32(v + 1);
        return 0;
    }
protected:
    InterfaceInfo iface_;
};

static int cEchoInvoke(uint32_t method_id, const omni_buffer_t* request,
                       omni_buffer_t* response, void* user_data) {
    (void)user_data;
    if (method_id != METHOD_ECHO) return static_cast<int>(ErrorCode::ERR_METHOD_NOT_FOUND);
    uint32_t value = omni_buffer_read_uint32(const_cast<omni_buffer_t*>(request));
    omni_buffer_write_uint32(response, value + 1);
    return 0;
}

TEST_F(IdlMismatchTest, ClientHashAgainstUndeclaredServerHashReturnsMismatch) {
    OmniRuntime server;
    ASSERT_EQ(server.init("127.0.0.1", SM_PORT), 0);
    NoHashService svc;
    ASSERT_EQ(server.registerService(&svc), 0);
    RuntimeThread server_owner(server);
    ASSERT_TRUE(waitServiceRegistered(server, "NoHashService"));
    ASSERT_TRUE(waitPortReady(lookupRegisteredPort("NoHashService"), 10));

    OmniRuntime client;
    ASSERT_EQ(client.init("127.0.0.1", SM_PORT), 0);
    RuntimeThread client_owner(client);
    ASSERT_TRUE(waitUntil([&client]() { return client.isReady(); }, 100));
    ASSERT_EQ(client.connectService("NoHashService"), 0);
    Buffer req, resp;
    req.writeUint32(7);
    int ret = client.invoke("NoHashService", fnv1a_32("NoHashService"), METHOD_ECHO,
                            SERVER_HASH, req, resp, 3000);
    EXPECT_EQ(ret, static_cast<int>(ErrorCode::ERR_IDL_MISMATCH));

    client_owner.stop();
    server_owner.stop();
}

TEST_F(IdlMismatchTest, CServiceDeclaredHashEnforcedEndToEnd) {
    omni_runtime_t* server = omni_runtime_create();
    ASSERT_NE(server, nullptr);
    ASSERT_EQ(omni_runtime_init(server, "127.0.0.1", SM_PORT), 0);
    omni_service_t* svc = omni_service_create("CIdlService", IFACE_ID, cEchoInvoke, nullptr);
    ASSERT_NE(svc, nullptr);
    omni_service_add_method_ex(svc, METHOD_ECHO, "echo", "uint32_t", "uint32_t", SERVER_HASH);
    ASSERT_EQ(omni_runtime_register_service(server, svc), 0);

    {
        std::thread server_thread([server]() { omni_runtime_start(server); });
        ScopedThreadJoiner server_join(server_thread, [server]() { omni_runtime_stop(server); });
        for (int i = 0; i < 200 && !omni_runtime_is_ready(server); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        ASSERT_TRUE(omni_runtime_is_ready(server));

        // 经线程安全的实例枚举获取端口：omni_service_port(svc) 与 C++ Service::port() 同源，
        // 由 owner 线程写入，主线程直读会与 owner 线程构成数据竞争（TSan 可捕获）
        struct CPortProbe { uint16_t port; };
        CPortProbe cport = {0};
        ASSERT_EQ(omni_runtime_list_instances(server, "CIdlService",
            [](const omni_service_instance_t* info, void* ud) {
                static_cast<CPortProbe*>(ud)->port = info->port;
            }, &cport), 0);
        ASSERT_TRUE(waitPortReady(cport.port, 10));

        omni_runtime_t* client = omni_runtime_create();
        ASSERT_NE(client, nullptr);
        ASSERT_EQ(omni_runtime_init(client, "127.0.0.1", SM_PORT), 0);
        {
            std::thread client_thread([client]() { omni_runtime_start(client); });
            ScopedThreadJoiner client_join(client_thread, [client]() { omni_runtime_stop(client); });
            for (int i = 0; i < 200 && !omni_runtime_is_ready(client); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
            }
            ASSERT_TRUE(omni_runtime_is_ready(client));
            ASSERT_EQ(omni_runtime_connect_service(client, "CIdlService"), 0);

            omni_buffer_t* req = omni_buffer_create();
            omni_buffer_t* resp = omni_buffer_create();
            ASSERT_NE(req, nullptr);
            ASSERT_NE(resp, nullptr);
            omni_buffer_write_uint32(req, 42);

            int ret = omni_runtime_invoke(client, "CIdlService", IFACE_ID, METHOD_ECHO,
                                          SERVER_HASH, req, resp, 3000);
            EXPECT_EQ(ret, 0);
            EXPECT_EQ(omni_buffer_read_uint32(resp), 43u);

            ret = omni_runtime_invoke(client, "CIdlService", IFACE_ID, METHOD_ECHO,
                                      WRONG_HASH, req, resp, 3000);
            EXPECT_EQ(ret, static_cast<int>(ErrorCode::ERR_IDL_MISMATCH));

            omni_buffer_destroy(req);
            omni_buffer_destroy(resp);
        }
        omni_runtime_destroy(client);
    }

    omni_service_destroy(svc);
    omni_runtime_destroy(server);
}

TEST_F(IdlMismatchTest, TopicSubscribeWithWrongExpectedHashReturnsMismatch) {
    OmniRuntime pub;
    ASSERT_EQ(pub.init("127.0.0.1", SM_PORT), 0);
    EchoService svc;
    ASSERT_EQ(pub.registerService(&svc), 0);
    RuntimeThread pub_owner(pub);
    ASSERT_TRUE(waitUntil([&pub]() { return pub.isReady(); }, 100));
    ASSERT_EQ(pub.publishTopic("HashTopic", SERVER_HASH, 0), 0);

    OmniRuntime sub;
    ASSERT_EQ(sub.init("127.0.0.1", SM_PORT), 0);
    RuntimeThread sub_owner(sub);
    ASSERT_TRUE(waitUntil([&sub]() { return sub.isReady(); }, 100));
    std::atomic<int> hits{0};
    int ret = sub.subscribeTopicKey("HashTopic", WRONG_HASH,
        [&hits](const TopicKeyedUpdate&, const Buffer&) { hits++; },
        nullptr);
    EXPECT_EQ(ret, static_cast<int>(ErrorCode::ERR_IDL_MISMATCH));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    EXPECT_EQ(hits.load(), 0);

    // 失败订阅不得残留可投递的数据面绑定：后续更新仍不可见。
    Buffer payload;
    ASSERT_TRUE(payload.writeInt32(7));
    ASSERT_EQ(pub.publishTopicKey("HashTopic", SERVER_HASH, 0, payload), 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    EXPECT_EQ(hits.load(), 0);

    sub_owner.stop();
    pub_owner.stop();
}

TEST_F(IdlMismatchTest, TopicFailedResubscribePreservesExistingSubscription) {
    static const char* kTopic = "ResubHashTopic";
    OmniRuntime pub;
    ASSERT_EQ(pub.init("127.0.0.1", SM_PORT), 0);
    EchoService svc;
    ASSERT_EQ(pub.registerService(&svc), 0);
    RuntimeThread pub_owner(pub);
    ASSERT_TRUE(waitUntil([&pub]() { return pub.isReady(); }, 100));
    ASSERT_EQ(pub.publishTopic(kTopic, SERVER_HASH, 0), 0);

    OmniRuntime sub;
    ASSERT_EQ(sub.init("127.0.0.1", SM_PORT), 0);
    RuntimeThread sub_owner(sub);
    ASSERT_TRUE(waitUntil([&sub]() { return sub.isReady(); }, 100));

    std::atomic<int> old_hits{0};
    std::atomic<int> new_hits{0};
    ASSERT_EQ(sub.subscribeTopicKey(kTopic, SERVER_HASH,
        [&old_hits](const TopicKeyedUpdate& update, const Buffer&) {
            if (update.reset || update.snapshot || update.snapshot_end || update.removed) return;
            old_hits.fetch_add(1);
        }, nullptr), 0);

    Buffer first;
    ASSERT_TRUE(first.writeInt32(1));
    for (int i = 0; i < 100 && old_hits.load() == 0; ++i) {
        ASSERT_EQ(pub.publishTopicKey(kTopic, SERVER_HASH, 0, first), 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_GT(old_hits.load(), 0);

    // 同 selector 再次订阅：SM 拒绝重复订阅（ERR_REGISTER_FAILED），原订阅必须保持有效。
    int ret = sub.subscribeTopicKey(kTopic, WRONG_HASH,
        [&new_hits](const TopicKeyedUpdate& update, const Buffer&) {
            if (update.reset || update.snapshot || update.snapshot_end || update.removed) return;
            new_hits.fetch_add(1);
        }, nullptr);
    EXPECT_EQ(ret, static_cast<int>(ErrorCode::ERR_REGISTER_FAILED));

    const int old_before = old_hits.load();
    Buffer second;
    ASSERT_TRUE(second.writeInt32(2));
    for (int i = 0; i < 100 && old_hits.load() == old_before; ++i) {
        ASSERT_EQ(pub.publishTopicKey(kTopic, SERVER_HASH, 0, second), 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_GT(old_hits.load(), old_before);
    EXPECT_EQ(new_hits.load(), 0);

    sub_owner.stop();
    pub_owner.stop();
}

TEST_F(IdlMismatchTest, TopicPublisherNotifyWrongHashNotifiesError) {
    OmniRuntime sub;
    ASSERT_EQ(sub.init("127.0.0.1", SM_PORT), 0);
    RuntimeThread sub_owner(sub);
    ASSERT_TRUE(waitUntil([&sub]() { return sub.isReady(); }, 100));
    std::atomic<int> hits{0};
    std::atomic<int> err_code{0};
    ASSERT_EQ(sub.subscribeTopicKey("LateHashTopic", SERVER_HASH,
        [&hits](const TopicKeyedUpdate&, const Buffer&) { hits++; },
        [&err_code](uint32_t, ErrorCode err, const Buffer&) {
            err_code = static_cast<int>(err);
        }), 0);

    OmniRuntime pub;
    ASSERT_EQ(pub.init("127.0.0.1", SM_PORT), 0);
    EchoService svc;
    ASSERT_EQ(pub.registerService(&svc), 0);
    RuntimeThread pub_owner(pub);
    ASSERT_TRUE(waitUntil([&pub]() { return pub.isReady(); }, 100));
    ASSERT_EQ(pub.publishTopic("LateHashTopic", WRONG_HASH, 0), 0);

    for (int i = 0; i < 250 && err_code.load() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_EQ(err_code.load(), static_cast<int>(ErrorCode::ERR_IDL_MISMATCH));
    EXPECT_EQ(hits.load(), 0);

    pub_owner.stop();
    sub_owner.stop();
}
