#include <gtest/gtest.h>
#include "test_common.h"
#include "lexer.h"
#include "parser.h"
#include "ast.h"
#include "codegen_cpp.h"
#include "codegen_c.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

using namespace omnibinder;
using namespace omnibinder::test;
using namespace omnic;

#ifndef OMNI_SOURCE_DIR
#define OMNI_SOURCE_DIR "."
#endif

#ifndef OMNI_BUILD_DIR
#define OMNI_BUILD_DIR "."
#endif

static bool parseFile(const std::string& file_path, AstFile& ast, ParseContext& ctx) {
    std::ifstream in(file_path.c_str());
    if (!in.good()) {
        fprintf(stderr, "parseFile: cannot open '%s'\n", file_path.c_str());
        return false;
    }
    std::string source((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    Lexer lexer(source);
    Parser parser(lexer, ctx, file_path);
    if (!parser.parse(ast) || parser.hasError()) {
        fprintf(stderr, "parseFile: parse failed for '%s'\n", file_path.c_str());
        return false;
    }
    return true;
}

static void writeFile(const std::string& path, const std::string& content) {
    std::ofstream out(path.c_str());
    if (!out.good()) {
        fprintf(stderr, "FAIL: writeFile failed for %s\n", path.c_str());
        abort();
    }
    out << content;
}

static std::string shellQuote(const std::string& value) {
    std::string quoted = "'";
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\'') {
            quoted += "'\\''";
        } else {
            quoted += value[i];
        }
    }
    quoted += "'";
    return quoted;
}

static bool runCommand(const std::string& command) {
    return system(command.c_str()) == 0;
}

// 下游 harness 必须用"构建同款编译器 + 标志"编译：否则在 sanitizer 构建下
// 缺少 -fsanitize 标志，链接 ASAN 版 libomnibinder.a 会因 __asan_*/__ubsan_*
// 未定义而失败。编译器与标志由 CMake 经环境变量注入。
static std::string toolchainValue(const char* env_name, const char* fallback) {
    const char* value = std::getenv(env_name);
    return (value != NULL && *value != '\0') ? std::string(value) : std::string(fallback);
}

static std::string cxxToolchain() {
    return toolchainValue("OMNI_TEST_CXX", "g++") + " -std=c++11 "
        + toolchainValue("OMNI_TEST_CXX_FLAGS", "") + " -UNDEBUG ";
}

static std::string cToolchain() {
    return toolchainValue("OMNI_TEST_CC", "cc") + " -std=c99 "
        + toolchainValue("OMNI_TEST_C_FLAGS", "") + " -UNDEBUG ";
}

static std::string replaceAll(std::string input, const std::string& from, const std::string& to) {
    size_t pos = 0;
    while ((pos = input.find(from, pos)) != std::string::npos) {
        input.replace(pos, from.size(), to);
        pos += to.size();
    }
    return input;
}

static const std::string kCppHarnessTemplate = R"CPP(
#include "guarded.h"
#include <omnibinder/omnibinder.h>
#include <omnibinder/message.h>
#include "transport/tcp_connection.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <chrono>
#include <string>

#include "platform/platform_test.h"
#include "tcp_test_server.h"

using namespace omnibinder;
using namespace omnibinder::test;

static const uint16_t SM_PORT_REQ = __CPP_REQ_PORT__;
static const uint16_t SM_PORT_REPLY = __CPP_REPLY_PORT__;
static const uint32_t METHOD_ECHO = fnv1a_32("echoItem");
static const uint32_t IFACE_ID = fnv1a_32("demo.ItemService");
static const uint32_t TOPIC_ID = fnv1a_32("ItemTopic");

static omnibinder::platform::TestProcess g_sm_pids[4] = {};
static int g_sm_count = 0;
static void cleanupSM() {
    for (int i = 0; i < g_sm_count; ++i) {
        if (g_sm_pids[i] > 0) {
            omnibinder::platform::terminateChildProcess(g_sm_pids[i]);
        }
    }
}

static bool connectTcp(TcpConnection& transport, const std::string& host, uint16_t port) {
    int ret = transport.connect(host, port);
    if (ret < 0) return false;
    if (ret == 1) {
        for (int i = 0; i < 100; ++i) {
            transport.checkConnectComplete();
            if (transport.state() == ConnectionState::CONNECTED) return true;
            std::this_thread::sleep_for(std::chrono::microseconds(10000));
        }
        return false;
    }
    return transport.state() == ConnectionState::CONNECTED;
}

static bool sendMessage(TcpConnection& transport, const Message& msg) {
    Buffer out;
    msg.serialize(out);
    return transport.send(out.data(), out.size()) == static_cast<int>(out.size());
}

static bool recvFullMessage(TcpConnection& transport, Message& msg, int timeout_ms) {
    Buffer input;
    uint8_t buf[2048];
    int loops = timeout_ms / 20;
    for (int i = 0; i < loops; ++i) {
        int ret = transport.recv(buf, sizeof(buf));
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

static bool sendDataHello(TcpConnection& transport, uint32_t seq) {
    SessionHello hello;
    hello.runtime_id = "raw-harness";
    hello.incarnation_id = 1;
    hello.heartbeat_interval_ms = 3000;
    hello.requested_timeout_ms = 10000;
    hello.host_id = "raw-harness";
    hello.process_name = "raw-harness";
    Message msg(MessageType::MSG_SESSION_HELLO, seq);
    if (!serializeSessionHello(hello, msg.payload) || !sendMessage(transport, msg)) {
        return false;
    }
    Message reply;
    if (!recvFullMessage(transport, reply, 2000)
        || reply.getType() != MessageType::MSG_SESSION_HELLO_ACK) {
        return false;
    }
    SessionHelloAck ack;
    BufferView view(reply.payload.data(), reply.payload.size());
    return deserializeSessionHelloAck(view, ack)
        && ack.status != SESSION_STATUS_REJECTED;
}

static bool sendControlHello(TcpConnection& transport, uint32_t seq) {
    RuntimeInfo info;
    info.pid = static_cast<uint32_t>(omnibinder::platform::getPid());
    info.process_name = "raw-ctrl";
    info.session_version = SESSION_PROTOCOL_VERSION;
    info.runtime_id = "raw-ctrl-" + std::to_string(transport.fd());
    info.incarnation_id = 1;
    info.heartbeat_interval_ms = 3000;
    info.requested_timeout_ms = 10000;
    info.host_id = "raw-harness";
    Message msg(MessageType::MSG_RUNTIME_HELLO, seq);
    if (!serializeRuntimeInfo(info, msg.payload) || !sendMessage(transport, msg)) {
        return false;
    }
    Message reply;
    if (!recvFullMessage(transport, reply, 2000)
        || reply.getType() != MessageType::MSG_RUNTIME_HELLO_REPLY) {
        return false;
    }
    SessionHelloAck ack;
    BufferView view(reply.payload.data(), reply.payload.size());
    return deserializeSessionHelloAck(view, ack)
        && ack.status != SESSION_STATUS_REJECTED;
}

static bool registerFakeService(TcpConnection& transport, uint32_t seq, const std::string& name, uint16_t port, const std::string& host_id) {
    if (!sendControlHello(transport, seq + 5000)) return false;
    Message msg(MessageType::MSG_REGISTER, seq);
    ServiceInfo info;
    info.name = name;
    info.host = "127.0.0.1";
    info.port = port;
    info.host_id = host_id;
    InterfaceInfo iface;
    iface.interface_id = IFACE_ID;
    iface.name = name;
    iface.methods.push_back(MethodInfo(METHOD_ECHO, "echoItem"));
    info.interfaces.push_back(iface);
    serializeServiceInfo(info, msg.payload);
    if (!sendMessage(transport, msg)) return false;
    Message reply;
    if (!recvFullMessage(transport, reply, 2000)) return false;
    if (reply.getType() != MessageType::MSG_REGISTER_REPLY) return false;
    Buffer payload(reply.payload.data(), reply.payload.size());
    bool value = false;
    return payload.tryReadBool(value) && value;
}

static omnibinder::platform::TestProcess startSM(uint16_t port) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", port);
    omnibinder::platform::TestProcess pid = omnibinder::platform::spawnChildProcess(
        "__SERVICE_MANAGER__", "--port", port_str, "--log-level", "3");
    if (pid > 0 && g_sm_count < 4) g_sm_pids[g_sm_count++] = pid;
    return pid;
}

static void stopSM(omnibinder::platform::TestProcess pid) {
    if (pid > 0) {
        omnibinder::platform::terminateChildProcess(pid);
        for (int i = 0; i < g_sm_count; ++i) {
            if (g_sm_pids[i] == pid) g_sm_pids[i] = 0;
        }
    }
}

static bool waitSM(uint16_t port) {
    for (int i = 0; i < 100; ++i) {
        TcpConnection probe;
        if (connectTcp(probe, "127.0.0.1", port)) {
            probe.close();
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
}


class ItemServiceImpl : public demo::ItemServiceStub {
public:
    ItemServiceImpl() : echo_count_(0) {}
    demo::Item echoItem(const demo::Item& item) override {
        echo_count_++;
        return item;
    }
    int echoCount() const { return echo_count_; }
private:
    std::atomic<int> echo_count_;
};

struct ServerCtx {
    OmniRuntime runtime;
    ItemServiceImpl service;
    ServerCtx() {}
};

enum RawReplyMode {
    RAW_REPLY_EMPTY_SUCCESS = 0,
    RAW_REPLY_TRUNCATED_STATUS,
    RAW_REPLY_TRUNCATED_LENGTH
};

struct RawReplyCtx {
    TcpTestServer server;
    uint16_t port;
    std::atomic<bool> ready;
    std::atomic<bool> done;
    RawReplyMode mode;
    RawReplyCtx() : port(0), ready(false), done(false), mode(RAW_REPLY_EMPTY_SUCCESS) {}
};

static void rawReplyThread(void* arg) {
    RawReplyCtx* ctx = static_cast<RawReplyCtx*>(arg);
    if (!ctx->server.start()) return;
    ctx->port = ctx->server.port();
    ctx->ready = true;
    IMessageConnection* accepted = ctx->server.waitAccept();
    if (!accepted) { ctx->done = true; return; }
    uint8_t buf[4096];
    for (int i = 0; i < 100; ++i) {
        int ret = accepted->recv(buf, sizeof(buf));
        if (ret > 0) {
            Buffer input(buf, static_cast<size_t>(ret));
            MessageHeader hdr;
            assert(Message::parseHeader(input.data(), input.size(), hdr));
            if (hdr.type == static_cast<uint16_t>(MessageType::MSG_SESSION_HELLO)) {
                SessionHelloAck ack;
                ack.status = SESSION_STATUS_OK;
                ack.accepted_interval_ms = 3000;
                ack.effective_timeout_ms = 10000;
                ack.peer_incarnation_id = 1;
                Message ack_msg(MessageType::MSG_SESSION_HELLO_ACK, hdr.sequence);
                serializeSessionHelloAck(ack, ack_msg.payload);
                Buffer ack_out;
                ack_msg.serialize(ack_out);
                accepted->send(ack_out.data(), ack_out.size());
                continue;
            }
            Message reply(MessageType::MSG_INVOKE_REPLY, hdr.sequence);
            if (ctx->mode == RAW_REPLY_TRUNCATED_STATUS) {
                reply.payload.writeUint16(0);
            } else if (ctx->mode == RAW_REPLY_TRUNCATED_LENGTH) {
                reply.payload.writeInt32(0);
                reply.payload.writeUint16(0);
            } else {
                reply.payload.writeInt32(0);
                reply.payload.writeUint32(0);
            }
            Buffer out;
            reply.serialize(out);
            accepted->send(out.data(), out.size());
            break;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(20000));
    }
    ctx->server.releaseAccepted();
    ctx->done = true;
}

int main() {
    atexit(cleanupSM);
    omnibinder::platform::TestProcess sm_req = startSM(SM_PORT_REQ);
    assert(sm_req > 0);
    assert(waitSM(SM_PORT_REQ));

    ServerCtx server;
    assert(server.runtime.init("127.0.0.1", SM_PORT_REQ) == 0);
    assert(server.runtime.registerService(&server.service) == 0);
    std::thread server_tid([&server]() { server.runtime.start(); });
    for (int i = 0; i < 200 && server.service.port() == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(server.service.port() != 0);

    TcpConnection rogue;
    assert(connectTcp(rogue, "127.0.0.1", server.service.port()));
    assert(sendDataHello(rogue, 9000));
    Message bad_invoke(MessageType::MSG_INVOKE, 9001);
    bad_invoke.payload.writeUint32(IFACE_ID);
    bad_invoke.payload.writeUint32(METHOD_ECHO);
    bad_invoke.payload.writeUint32(0);
    assert(sendMessage(rogue, bad_invoke));
    Message invoke_reply;
    assert(recvFullMessage(rogue, invoke_reply, 2000));
    Buffer invoke_payload(invoke_reply.payload.data(), invoke_reply.payload.size());
    int32_t status = 0;
    assert(invoke_payload.tryReadInt32(status));
    assert(status == static_cast<int32_t>(ErrorCode::ERR_DESERIALIZE));
    assert(server.service.echoCount() == 0);
    rogue.close();

    OmniRuntime sub_runtime;
    assert(sub_runtime.init("127.0.0.1", SM_PORT_REQ) == 0);
    demo::ItemServiceProxy proxy(sub_runtime);
    std::thread sub_tid([&sub_runtime]() { sub_runtime.start(); });
    for (int i = 0; i < 200 && !proxy.isConnected(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(proxy.isConnected());
    std::atomic<int> topic_hits(0);
    proxy.SubscribeItemTopic([&topic_hits](const demo::ItemTopicUpdate& update) {
        if (update.reset || update.snapshot || update.snapshot_end || update.removed) return;
        topic_hits++;
    });
    TcpConnection broadcast_rogue;
    assert(connectTcp(broadcast_rogue, "127.0.0.1", server.service.port()));
    Message bad_broadcast(MessageType::MSG_BROADCAST, 9002);
    bad_broadcast.payload.writeUint32(TOPIC_ID);
    assert(sendMessage(broadcast_rogue, bad_broadcast));
    for (int i = 0; i < 30; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(topic_hits.load() == 0);
    broadcast_rogue.close();

    demo::ItemState item_state;
    item_state.count = 20;
    item_state.level = 2;
    assert(server.service.PublishItemState(2u, item_state) == 0);
    item_state.count = 10;
    item_state.level = 1;
    assert(server.service.PublishItemState(1u, item_state) == 0);

    std::mutex keyed_mu;
    std::map<uint32_t, int> keyed_values;
    std::map<uint32_t, uint64_t> keyed_versions;
    std::atomic<int> keyed_deltas(0);
    std::atomic<int> keyed_snapshots(0);
    std::atomic<int> keyed_removals(0);
    proxy.SubscribeItemState([&](const demo::ItemStateUpdate& update) {
        std::lock_guard<std::mutex> lock(keyed_mu);
        if (update.reset) {
            keyed_values.clear();
            keyed_versions.clear();
            return;
        }
        if (update.snapshot_end) return;
        if (update.removed) {
            keyed_values.erase(update.item_id);
            keyed_versions.erase(update.item_id);
            keyed_removals.fetch_add(1);
            return;
        }
        keyed_values[update.item_id] = update.value.count;
        keyed_versions[update.item_id] = update.version;
        if (update.snapshot) keyed_snapshots.fetch_add(1);
        else keyed_deltas.fetch_add(1);
    });
    auto wait_keyed = [&](const std::function<bool()>& predicate, int timeout_ms) {
        for (int waited = 0; waited < timeout_ms; waited += 10) {
            {
                std::lock_guard<std::mutex> lock(keyed_mu);
                if (predicate()) return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::lock_guard<std::mutex> lock(keyed_mu);
        return predicate();
    };
    assert(wait_keyed([&]() {
        return keyed_values.size() == 2u && keyed_values[1] == 10 && keyed_values[2] == 20;
    }, 5000));
    assert(keyed_snapshots.load() >= 2);
    assert(keyed_deltas.load() == 0);

    item_state.count = 11;
    assert(server.service.PublishItemState(1u, item_state) == 0);
    assert(wait_keyed([&]() {
        return keyed_values[1] == 11 && keyed_values[2] == 20;
    }, 3000));
    assert(keyed_deltas.load() == 1);

    assert(server.service.RemoveItemState(2u) == 0);
    assert(wait_keyed([&]() { return keyed_values.find(2) == keyed_values.end(); }, 3000));
    {
        std::lock_guard<std::mutex> lock(keyed_mu);
        assert(keyed_values[1] == 11);
    }
    assert(keyed_removals.load() == 1);

    item_state.count = 30;
    assert(server.service.PublishItemState(3u, item_state) == 0);
    assert(wait_keyed([&]() {
        return keyed_values.size() == 2u && keyed_values[3] == 30;
    }, 3000));
    assert(keyed_deltas.load() == 2);

    const int snapshots_before_period = keyed_snapshots.load();
    uint64_t key1_version = 0;
    uint64_t key3_version = 0;
    {
        std::lock_guard<std::mutex> lock(keyed_mu);
        key1_version = keyed_versions[1];
        key3_version = keyed_versions[3];
    }
    for (int i = 0; i < 200 && keyed_snapshots.load() < snapshots_before_period + 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(keyed_snapshots.load() >= snapshots_before_period + 2);
    {
        std::lock_guard<std::mutex> lock(keyed_mu);
        assert(keyed_values[1] == 11);
        assert(keyed_values[3] == 30);
        assert(keyed_values.find(2) == keyed_values.end());
        assert(keyed_versions[1] == key1_version);
        assert(keyed_versions[3] == key3_version);
    }

    proxy.UnsubscribeItemState();
    const int deltas_after_unsubscribe = keyed_deltas.load();
    const int snapshots_after_unsubscribe = keyed_snapshots.load();
    item_state.count = 12;
    assert(server.service.PublishItemState(1u, item_state) == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    {
        std::lock_guard<std::mutex> lock(keyed_mu);
        assert(keyed_values[1] == 11);
        assert(keyed_deltas.load() == deltas_after_unsubscribe);
        assert(keyed_snapshots.load() == snapshots_after_unsubscribe);
    }

    sub_runtime.stop();
    sub_tid.join();

    server.runtime.stop();
    server_tid.join();
    stopSM(sm_req);

    omnibinder::platform::TestProcess sm_reply = startSM(SM_PORT_REPLY);
    assert(sm_reply > 0);
    assert(waitSM(SM_PORT_REPLY));

    RawReplyCtx raw_ctx;
    raw_ctx.mode = RAW_REPLY_EMPTY_SUCCESS;
    std::thread raw_tid;
    raw_tid = std::thread(rawReplyThread, &raw_ctx);
    for (int i = 0; i < 50 && !raw_ctx.ready; ++i) std::this_thread::sleep_for(std::chrono::microseconds(100000));
    assert(raw_ctx.ready);

    TcpConnection sm_conn;
    assert(connectTcp(sm_conn, "127.0.0.1", SM_PORT_REPLY));
    assert(registerFakeService(sm_conn, 9101, "ItemService", raw_ctx.port, "remote-raw-node"));

    OmniRuntime client_runtime;
    assert(client_runtime.init("127.0.0.1", SM_PORT_REPLY) == 0);
    demo::ItemServiceProxy reply_proxy(client_runtime);
    std::thread client_tid([&client_runtime]() { client_runtime.start(); });
    for (int i = 0; i < 200 && !reply_proxy.isConnected(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(reply_proxy.isConnected());
    demo::Item input;
    input.id = 77;
    auto result = reply_proxy.echoItem(input);
    assert(!result);
    assert(result.error() == static_cast<int>(ErrorCode::ERR_DESERIALIZE));
    client_runtime.stop();
    client_tid.join();
    sm_conn.close();

    raw_tid.join();
    stopSM(sm_reply);

    omnibinder::platform::TestProcess sm_reply_truncated_status = startSM(SM_PORT_REPLY);
    assert(sm_reply_truncated_status > 0);
    assert(waitSM(SM_PORT_REPLY));

    RawReplyCtx raw_status_ctx;
    raw_status_ctx.mode = RAW_REPLY_TRUNCATED_STATUS;
    std::thread raw_status_tid;
    raw_status_tid = std::thread(rawReplyThread, &raw_status_ctx);
    for (int i = 0; i < 50 && !raw_status_ctx.ready; ++i) std::this_thread::sleep_for(std::chrono::microseconds(100000));
    assert(raw_status_ctx.ready);

    TcpConnection sm_status_conn;
    assert(connectTcp(sm_status_conn, "127.0.0.1", SM_PORT_REPLY));
    assert(registerFakeService(sm_status_conn, 9102, "ItemService", raw_status_ctx.port, "remote-raw-node"));

    OmniRuntime client_status_runtime;
    assert(client_status_runtime.init("127.0.0.1", SM_PORT_REPLY) == 0);
    demo::ItemServiceProxy status_proxy(client_status_runtime);
    std::thread status_client_tid([&client_status_runtime]() { client_status_runtime.start(); });
    for (int i = 0; i < 200 && !status_proxy.isConnected(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(status_proxy.isConnected());
    demo::Item status_input;
    status_input.id = 78;
    auto status_result = status_proxy.echoItem(status_input);
    assert(!status_result);
    assert(status_result.error() == static_cast<int>(ErrorCode::ERR_DESERIALIZE));
    client_status_runtime.stop();
    status_client_tid.join();
    sm_status_conn.close();

    raw_status_tid.join();
    stopSM(sm_reply_truncated_status);

    omnibinder::platform::TestProcess sm_reply_truncated_length = startSM(SM_PORT_REPLY);
    assert(sm_reply_truncated_length > 0);
    assert(waitSM(SM_PORT_REPLY));

    RawReplyCtx raw_length_ctx;
    raw_length_ctx.mode = RAW_REPLY_TRUNCATED_LENGTH;
    std::thread raw_length_tid;
    raw_length_tid = std::thread(rawReplyThread, &raw_length_ctx);
    for (int i = 0; i < 50 && !raw_length_ctx.ready; ++i) std::this_thread::sleep_for(std::chrono::microseconds(100000));
    assert(raw_length_ctx.ready);

    TcpConnection sm_length_conn;
    assert(connectTcp(sm_length_conn, "127.0.0.1", SM_PORT_REPLY));
    assert(registerFakeService(sm_length_conn, 9103, "ItemService", raw_length_ctx.port, "remote-raw-node"));

    OmniRuntime client_length_runtime;
    assert(client_length_runtime.init("127.0.0.1", SM_PORT_REPLY) == 0);
    demo::ItemServiceProxy length_proxy(client_length_runtime);
    std::thread length_client_tid([&client_length_runtime]() { client_length_runtime.start(); });
    for (int i = 0; i < 200 && !length_proxy.isConnected(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(length_proxy.isConnected());
    demo::Item length_input;
    length_input.id = 79;
    auto length_result = length_proxy.echoItem(length_input);
    assert(!length_result);
    assert(length_result.error() == static_cast<int>(ErrorCode::ERR_DESERIALIZE));
    client_length_runtime.stop();
    length_client_tid.join();
    sm_length_conn.close();

    raw_length_tid.join();
    stopSM(sm_reply_truncated_length);
    return 0;
}
)CPP";

static const std::string kCHarnessTemplate = R"CPP(
#include "guarded_c.h"
#include <omnibinder/omnibinder.h>
#include <omnibinder/message.h>
#include "transport/tcp_connection.h"
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <thread>
#include <chrono>
#include <string>

#include "platform/platform_test.h"
#include "tcp_test_server.h"
using namespace omnibinder::test;

static const uint16_t SM_PORT_REQ = __C_REQ_PORT__;
static const uint16_t SM_PORT_REPLY = __C_REPLY_PORT__;
static const uint32_t METHOD_ECHO = omni_fnv1a_32("echoItem");
static const uint32_t IFACE_ID = omni_fnv1a_32("demo.ItemService");
static const uint32_t TOPIC_ID = omni_fnv1a_32("ItemTopic");

static omnibinder::platform::TestProcess g_sm_pids[4] = {};
static int g_sm_count = 0;
static void cleanupSM() {
    for (int i = 0; i < g_sm_count; ++i) {
        if (g_sm_pids[i] > 0) {
            omnibinder::platform::terminateChildProcess(g_sm_pids[i]);
        }
    }
}

static bool connectTcp(omnibinder::TcpConnection& transport, const std::string& host, uint16_t port) {
    int ret = transport.connect(host, port);
    if (ret < 0) return false;
    if (ret == 1) {
        for (int i = 0; i < 100; ++i) {
            transport.checkConnectComplete();
            if (transport.state() == omnibinder::ConnectionState::CONNECTED) return true;
            std::this_thread::sleep_for(std::chrono::microseconds(10000));
        }
        return false;
    }
    return transport.state() == omnibinder::ConnectionState::CONNECTED;
}

static bool sendMessage(omnibinder::TcpConnection& transport, const omnibinder::Message& msg) {
    omnibinder::Buffer out;
    msg.serialize(out);
    return transport.send(out.data(), out.size()) == static_cast<int>(out.size());
}

static bool recvFullMessage(omnibinder::TcpConnection& transport, omnibinder::Message& msg, int timeout_ms) {
    omnibinder::Buffer input;
    uint8_t buf[2048];
    int loops = timeout_ms / 20;
    for (int i = 0; i < loops; ++i) {
        int ret = transport.recv(buf, sizeof(buf));
        if (ret > 0) {
            input.writeRaw(buf, static_cast<size_t>(ret));
            if (input.size() >= omnibinder::MESSAGE_HEADER_SIZE) {
                omnibinder::MessageHeader hdr;
                if (!omnibinder::Message::parseHeader(input.data(), input.size(), hdr)) return false;
                size_t total = omnibinder::MESSAGE_HEADER_SIZE + hdr.length + omnibinder::MESSAGE_CRC_SIZE;
                if (input.size() >= total) {
                    msg.header = hdr;
                    if (hdr.length > 0) msg.payload.assign(input.data() + omnibinder::MESSAGE_HEADER_SIZE, hdr.length);
                    return true;
                }
            }
        }
        std::this_thread::sleep_for(std::chrono::microseconds(20000));
    }
    return false;
}

static bool sendDataHello(omnibinder::TcpConnection& transport, uint32_t seq) {
    omnibinder::SessionHello hello;
    hello.runtime_id = "raw-c-harness";
    hello.incarnation_id = 1;
    hello.heartbeat_interval_ms = 3000;
    hello.requested_timeout_ms = 10000;
    hello.host_id = "raw-harness";
    hello.process_name = "raw-c-harness";
    omnibinder::Message msg(omnibinder::MessageType::MSG_SESSION_HELLO, seq);
    if (!omnibinder::serializeSessionHello(hello, msg.payload) || !sendMessage(transport, msg)) {
        return false;
    }
    omnibinder::Message reply;
    if (!recvFullMessage(transport, reply, 2000)
        || reply.getType() != omnibinder::MessageType::MSG_SESSION_HELLO_ACK) {
        return false;
    }
    omnibinder::SessionHelloAck ack;
    omnibinder::BufferView view(reply.payload.data(), reply.payload.size());
    return omnibinder::deserializeSessionHelloAck(view, ack)
        && ack.status != omnibinder::SESSION_STATUS_REJECTED;
}

static bool sendControlHello(omnibinder::TcpConnection& transport, uint32_t seq) {
    omnibinder::RuntimeInfo info;
    info.pid = static_cast<uint32_t>(omnibinder::platform::getPid());
    info.process_name = "raw-c-ctrl";
    info.session_version = omnibinder::SESSION_PROTOCOL_VERSION;
    info.runtime_id = "raw-c-ctrl-" + std::to_string(transport.fd());
    info.incarnation_id = 1;
    info.heartbeat_interval_ms = 3000;
    info.requested_timeout_ms = 10000;
    info.host_id = "raw-harness";
    omnibinder::Message msg(omnibinder::MessageType::MSG_RUNTIME_HELLO, seq);
    if (!omnibinder::serializeRuntimeInfo(info, msg.payload) || !sendMessage(transport, msg)) {
        return false;
    }
    omnibinder::Message reply;
    if (!recvFullMessage(transport, reply, 2000)
        || reply.getType() != omnibinder::MessageType::MSG_RUNTIME_HELLO_REPLY) {
        return false;
    }
    omnibinder::SessionHelloAck ack;
    omnibinder::BufferView view(reply.payload.data(), reply.payload.size());
    return omnibinder::deserializeSessionHelloAck(view, ack)
        && ack.status != omnibinder::SESSION_STATUS_REJECTED;
}

static bool registerFakeService(omnibinder::TcpConnection& transport, uint32_t seq, const std::string& name, uint16_t port, const std::string& host_id) {
    if (!sendControlHello(transport, seq + 5000)) return false;
    omnibinder::Message msg(omnibinder::MessageType::MSG_REGISTER, seq);
    omnibinder::ServiceInfo info;
    info.name = name;
    info.host = "127.0.0.1";
    info.port = port;
    info.host_id = host_id;
    omnibinder::InterfaceInfo iface;
    iface.interface_id = IFACE_ID;
    iface.name = name;
    iface.methods.push_back(omnibinder::MethodInfo(METHOD_ECHO, "echoItem"));
    info.interfaces.push_back(iface);
    omnibinder::serializeServiceInfo(info, msg.payload);
    if (!sendMessage(transport, msg)) return false;
    omnibinder::Message reply;
    if (!recvFullMessage(transport, reply, 2000)) return false;
    if (reply.getType() != omnibinder::MessageType::MSG_REGISTER_REPLY) return false;
    omnibinder::Buffer payload(reply.payload.data(), reply.payload.size());
    bool value = false;
    return payload.tryReadBool(value) && value;
}

static omnibinder::platform::TestProcess startSM(uint16_t port) {
    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", port);
    omnibinder::platform::TestProcess pid = omnibinder::platform::spawnChildProcess(
        "__SERVICE_MANAGER__", "--port", port_str, "--log-level", "3");
    if (pid > 0 && g_sm_count < 4) g_sm_pids[g_sm_count++] = pid;
    return pid;
}

static void stopSM(omnibinder::platform::TestProcess pid) {
    if (pid > 0) {
        omnibinder::platform::terminateChildProcess(pid);
        for (int i = 0; i < g_sm_count; ++i) {
            if (g_sm_pids[i] == pid) g_sm_pids[i] = 0;
        }
    }
}

static bool waitSM(uint16_t port) {
    for (int i = 0; i < 100; ++i) {
        omnibinder::TcpConnection probe;
        if (connectTcp(probe, "127.0.0.1", port)) {
            probe.close();
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return false;
}


struct ServerCtx {
    omni_runtime_t* runtime;
    omni_service_t* service;
    std::atomic<int> echo_count;
    ServerCtx() : runtime(NULL), service(NULL), echo_count(0) {}
};

static void cEchoItem(const struct demo_Item* item, struct demo_Item* result, void* user_data) {
    ServerCtx* ctx = static_cast<ServerCtx*>(user_data);
    ctx->echo_count++;
    result->id = item->id;
}

enum RawReplyMode {
    RAW_REPLY_EMPTY_SUCCESS = 0,
    RAW_REPLY_TRUNCATED_STATUS,
    RAW_REPLY_TRUNCATED_LENGTH
};

struct RawReplyCtx {
    TcpTestServer server;
    uint16_t port;
    std::atomic<bool> ready;
    std::atomic<bool> done;
    RawReplyMode mode;
    RawReplyCtx() : port(0), ready(false), done(false), mode(RAW_REPLY_EMPTY_SUCCESS) {}
};

static void rawReplyThread(void* arg) {
    RawReplyCtx* ctx = static_cast<RawReplyCtx*>(arg);
    if (!ctx->server.start()) return;
    ctx->port = ctx->server.port();
    ctx->ready = true;
    omnibinder::IMessageConnection* accepted = ctx->server.waitAccept();
    if (!accepted) { ctx->done = true; return; }
    uint8_t buf[4096];
    for (int i = 0; i < 100; ++i) {
        int ret = accepted->recv(buf, sizeof(buf));
        if (ret > 0) {
            omnibinder::Buffer input(buf, static_cast<size_t>(ret));
            omnibinder::MessageHeader hdr;
            assert(omnibinder::Message::parseHeader(input.data(), input.size(), hdr));
            if (hdr.type == static_cast<uint16_t>(omnibinder::MessageType::MSG_SESSION_HELLO)) {
                omnibinder::SessionHelloAck ack;
                ack.status = omnibinder::SESSION_STATUS_OK;
                ack.accepted_interval_ms = 3000;
                ack.effective_timeout_ms = 10000;
                ack.peer_incarnation_id = 1;
                omnibinder::Message ack_msg(omnibinder::MessageType::MSG_SESSION_HELLO_ACK,
                                            hdr.sequence);
                omnibinder::serializeSessionHelloAck(ack, ack_msg.payload);
                omnibinder::Buffer ack_out;
                ack_msg.serialize(ack_out);
                accepted->send(ack_out.data(), ack_out.size());
                continue;
            }
            omnibinder::Message reply(omnibinder::MessageType::MSG_INVOKE_REPLY, hdr.sequence);
            if (ctx->mode == RAW_REPLY_TRUNCATED_STATUS) {
                reply.payload.writeUint16(0);
            } else if (ctx->mode == RAW_REPLY_TRUNCATED_LENGTH) {
                reply.payload.writeInt32(0);
                reply.payload.writeUint16(0);
            } else {
                reply.payload.writeInt32(0);
                reply.payload.writeUint32(0);
            }
            omnibinder::Buffer out;
            reply.serialize(out);
            accepted->send(out.data(), out.size());
            break;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(20000));
    }
    ctx->server.releaseAccepted();
    ctx->done = true;
}

static void topicCallback(const demo_ItemTopicUpdate* update, void* user_data) {
    if (update->flags & (OMNI_TOPIC_FLAG_RESET | OMNI_TOPIC_FLAG_SNAPSHOT
                         | OMNI_TOPIC_FLAG_SNAPSHOT_END | OMNI_TOPIC_FLAG_REMOVED)) return;
    std::atomic<int>* hits = static_cast<std::atomic<int>*>(user_data);
    (*hits)++;
}

struct CKeyedCtx {
    std::mutex mu;
    std::map<uint32_t, int> values;
    std::map<uint32_t, uint64_t> versions;
    std::atomic<int> deltas;
    std::atomic<int> snapshots;
    std::atomic<int> removals;
    CKeyedCtx() : deltas(0), snapshots(0), removals(0) {}
};

static void keyedCallback(const demo_ItemStateUpdate* update, void* user_data) {
    CKeyedCtx* ctx = static_cast<CKeyedCtx*>(user_data);
    if (!ctx || !update) return;
    std::lock_guard<std::mutex> lock(ctx->mu);
    if (update->flags & OMNI_TOPIC_FLAG_RESET) {
        ctx->values.clear();
        ctx->versions.clear();
        return;
    }
    if (update->flags & OMNI_TOPIC_FLAG_SNAPSHOT_END) return;
    if (update->flags & OMNI_TOPIC_FLAG_REMOVED) {
        ctx->values.erase(update->item_id);
        ctx->versions.erase(update->item_id);
        ctx->removals.fetch_add(1);
        return;
    }
    ctx->values[update->item_id] = update->value.count;
    ctx->versions[update->item_id] = update->version;
    if (update->flags & OMNI_TOPIC_FLAG_SNAPSHOT) ctx->snapshots.fetch_add(1);
    else ctx->deltas.fetch_add(1);
}

int main() {
    atexit(cleanupSM);
    omnibinder::platform::TestProcess sm_req = startSM(SM_PORT_REQ);
    assert(sm_req > 0);
    assert(waitSM(SM_PORT_REQ));

    ServerCtx server;
    server.runtime = omni_runtime_create();
    assert(server.runtime != NULL);
    assert(omni_runtime_init(server.runtime, "127.0.0.1", SM_PORT_REQ) == 0);
    demo_ItemService_callbacks cbs;
    memset(&cbs, 0, sizeof(cbs));
    cbs.echoItem = cEchoItem;
    cbs.user_data = &server;
    server.service = demo_ItemService_stub_create_from_callbacks(&cbs);
    assert(server.service != NULL);
    assert(omni_runtime_register_service(server.runtime, server.service) == 0);
    std::thread server_tid([&server]() { omni_runtime_start(server.runtime); });
    for (int i = 0; i < 200 && omni_service_port(server.service) == 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(omni_service_port(server.service) != 0);

    omnibinder::TcpConnection rogue;
    assert(connectTcp(rogue, "127.0.0.1", omni_service_port(server.service)));
    assert(sendDataHello(rogue, 9200));
    omnibinder::Message bad_invoke(omnibinder::MessageType::MSG_INVOKE, 9201);
    bad_invoke.payload.writeUint32(IFACE_ID);
    bad_invoke.payload.writeUint32(METHOD_ECHO);
    bad_invoke.payload.writeUint32(0);
    assert(sendMessage(rogue, bad_invoke));
    omnibinder::Message invoke_reply;
    assert(recvFullMessage(rogue, invoke_reply, 2000));
    omnibinder::Buffer invoke_payload(invoke_reply.payload.data(), invoke_reply.payload.size());
    int32_t status = 0;
    assert(invoke_payload.tryReadInt32(status));
    assert(status == static_cast<int32_t>(omnibinder::ErrorCode::ERR_DESERIALIZE));
    assert(server.echo_count.load() == 0);
    rogue.close();

    omni_runtime_t* sub_runtime = omni_runtime_create();
    assert(omni_runtime_init(sub_runtime, "127.0.0.1", SM_PORT_REQ) == 0);
    demo_ItemService_proxy proxy;
    demo_ItemService_proxy_init(&proxy, sub_runtime);
    std::thread sub_tid([sub_runtime]() { omni_runtime_start(sub_runtime); });
    for (int i = 0; i < 200 && !omni_runtime_is_ready(sub_runtime); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(omni_runtime_is_ready(sub_runtime));
    std::atomic<int> topic_hits(0);
    demo_ItemService_proxy_subscribe_item_topic(&proxy, topicCallback, &topic_hits);
    omnibinder::TcpConnection broadcast_rogue;
    assert(connectTcp(broadcast_rogue, "127.0.0.1", omni_service_port(server.service)));
    omnibinder::Message bad_broadcast(omnibinder::MessageType::MSG_BROADCAST, 9202);
    bad_broadcast.payload.writeUint32(TOPIC_ID);
    assert(sendMessage(broadcast_rogue, bad_broadcast));
    for (int i = 0; i < 30; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(topic_hits.load() == 0);
    broadcast_rogue.close();

    demo_ItemState item_state;
    demo_ItemState_init(&item_state);
    item_state.count = 20;
    item_state.level = 2;
    assert(demo_ItemService_publish_item_state(server.runtime, 2u, &item_state) == 0);
    item_state.count = 10;
    item_state.level = 1;
    assert(demo_ItemService_publish_item_state(server.runtime, 1u, &item_state) == 0);

    CKeyedCtx keyed_ctx;
    assert(demo_ItemService_proxy_subscribe_item_state(
        &proxy, keyedCallback, &keyed_ctx) == 0);
    auto wait_c_keyed = [&](const std::function<bool()>& predicate, int timeout_ms) {
        for (int waited = 0; waited < timeout_ms; waited += 10) {
            {
                std::lock_guard<std::mutex> lock(keyed_ctx.mu);
                if (predicate()) return true;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        std::lock_guard<std::mutex> lock(keyed_ctx.mu);
        return predicate();
    };
    assert(wait_c_keyed([&]() {
        return keyed_ctx.values.size() == 2u
            && keyed_ctx.values[1] == 10 && keyed_ctx.values[2] == 20;
    }, 5000));
    assert(keyed_ctx.snapshots.load() >= 2);
    assert(keyed_ctx.deltas.load() == 0);

    item_state.count = 11;
    assert(demo_ItemService_publish_item_state(server.runtime, 1u, &item_state) == 0);
    assert(wait_c_keyed([&]() {
        return keyed_ctx.values[1] == 11 && keyed_ctx.values[2] == 20;
    }, 3000));
    assert(keyed_ctx.deltas.load() == 1);

    assert(demo_ItemService_remove_item_state(server.runtime, 2u) == 0);
    assert(wait_c_keyed([&]() {
        return keyed_ctx.values.find(2) == keyed_ctx.values.end();
    }, 3000));
    {
        std::lock_guard<std::mutex> lock(keyed_ctx.mu);
        assert(keyed_ctx.values[1] == 11);
    }
    assert(keyed_ctx.removals.load() == 1);

    item_state.count = 30;
    assert(demo_ItemService_publish_item_state(server.runtime, 3u, &item_state) == 0);
    assert(wait_c_keyed([&]() {
        return keyed_ctx.values.size() == 2u && keyed_ctx.values[3] == 30;
    }, 3000));
    assert(keyed_ctx.deltas.load() == 2);

    const int c_snapshots_before = keyed_ctx.snapshots.load();
    uint64_t c_key1_version = 0;
    uint64_t c_key3_version = 0;
    {
        std::lock_guard<std::mutex> lock(keyed_ctx.mu);
        c_key1_version = keyed_ctx.versions[1];
        c_key3_version = keyed_ctx.versions[3];
    }
    for (int i = 0; i < 200 && keyed_ctx.snapshots.load() < c_snapshots_before + 2; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    assert(keyed_ctx.snapshots.load() >= c_snapshots_before + 2);
    {
        std::lock_guard<std::mutex> lock(keyed_ctx.mu);
        assert(keyed_ctx.values[1] == 11);
        assert(keyed_ctx.values[3] == 30);
        assert(keyed_ctx.values.find(2) == keyed_ctx.values.end());
        assert(keyed_ctx.versions[1] == c_key1_version);
        assert(keyed_ctx.versions[3] == c_key3_version);
    }

    assert(demo_ItemService_proxy_unsubscribe_item_state(&proxy) == 0);
    const int c_deltas_after_unsubscribe = keyed_ctx.deltas.load();
    const int c_snapshots_after_unsubscribe = keyed_ctx.snapshots.load();
    item_state.count = 12;
    assert(demo_ItemService_publish_item_state(server.runtime, 1u, &item_state) == 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    {
        std::lock_guard<std::mutex> lock(keyed_ctx.mu);
        assert(keyed_ctx.values[1] == 11);
        assert(keyed_ctx.deltas.load() == c_deltas_after_unsubscribe);
        assert(keyed_ctx.snapshots.load() == c_snapshots_after_unsubscribe);
    }
    demo_ItemState_destroy(&item_state);

    demo_ItemService_proxy_destroy(&proxy);
    omni_runtime_stop(sub_runtime);
    sub_tid.join();
    omni_runtime_destroy(sub_runtime);

    omni_runtime_stop(server.runtime);
    server_tid.join();
    demo_ItemService_stub_destroy(server.service);
    omni_runtime_destroy(server.runtime);
    stopSM(sm_req);

    omnibinder::platform::TestProcess sm_reply = startSM(SM_PORT_REPLY);
    assert(sm_reply > 0);
    assert(waitSM(SM_PORT_REPLY));

    RawReplyCtx raw_ctx;
    raw_ctx.mode = RAW_REPLY_EMPTY_SUCCESS;
    std::thread raw_tid;
    raw_tid = std::thread(rawReplyThread, &raw_ctx);
    for (int i = 0; i < 50 && !raw_ctx.ready; ++i) std::this_thread::sleep_for(std::chrono::microseconds(100000));
    assert(raw_ctx.ready);

    omnibinder::TcpConnection sm_conn;
    assert(connectTcp(sm_conn, "127.0.0.1", SM_PORT_REPLY));
    assert(registerFakeService(sm_conn, 9301, "ItemService", raw_ctx.port, std::string()));

    omni_runtime_t* client_runtime = omni_runtime_create();
    assert(omni_runtime_init(client_runtime, "127.0.0.1", SM_PORT_REPLY) == 0);
    demo_ItemService_proxy reply_proxy;
    demo_ItemService_proxy_init(&reply_proxy, client_runtime);
    std::thread client_tid([client_runtime]() { omni_runtime_start(client_runtime); });
    for (int i = 0; i < 200 && !omni_runtime_is_ready(client_runtime); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(omni_runtime_is_ready(client_runtime));
    struct demo_Item input;
    demo_Item_init(&input);
    input.id = 88;
    struct demo_Item result;
    demo_Item_init(&result);
    int ret = demo_ItemService_proxy_echo_item(&reply_proxy, &input, &result);
    assert(ret == OMNI_ERR_DESERIALIZE);
    demo_Item_destroy(&input);
    demo_Item_destroy(&result);
    omni_runtime_stop(client_runtime);
    client_tid.join();
    omni_runtime_destroy(client_runtime);
    sm_conn.close();

    raw_tid.join();
    stopSM(sm_reply);

    omnibinder::platform::TestProcess sm_reply_truncated_status = startSM(SM_PORT_REPLY);
    assert(sm_reply_truncated_status > 0);
    assert(waitSM(SM_PORT_REPLY));

    RawReplyCtx raw_status_ctx;
    raw_status_ctx.mode = RAW_REPLY_TRUNCATED_STATUS;
    std::thread raw_status_tid;
    raw_status_tid = std::thread(rawReplyThread, &raw_status_ctx);
    for (int i = 0; i < 50 && !raw_status_ctx.ready; ++i) std::this_thread::sleep_for(std::chrono::microseconds(100000));
    assert(raw_status_ctx.ready);

    omnibinder::TcpConnection sm_status_conn;
    assert(connectTcp(sm_status_conn, "127.0.0.1", SM_PORT_REPLY));
    assert(registerFakeService(sm_status_conn, 9302, "ItemService", raw_status_ctx.port, std::string()));

    omni_runtime_t* client_status_runtime = omni_runtime_create();
    assert(omni_runtime_init(client_status_runtime, "127.0.0.1", SM_PORT_REPLY) == 0);
    demo_ItemService_proxy status_proxy;
    demo_ItemService_proxy_init(&status_proxy, client_status_runtime);
    std::thread status_client_tid([client_status_runtime]() { omni_runtime_start(client_status_runtime); });
    for (int i = 0; i < 200 && !omni_runtime_is_ready(client_status_runtime); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(omni_runtime_is_ready(client_status_runtime));
    struct demo_Item status_input;
    demo_Item_init(&status_input);
    status_input.id = 89;
    struct demo_Item status_result;
    demo_Item_init(&status_result);
    ret = demo_ItemService_proxy_echo_item(&status_proxy, &status_input, &status_result);
    assert(ret == OMNI_ERR_DESERIALIZE);
    demo_Item_destroy(&status_input);
    demo_Item_destroy(&status_result);
    omni_runtime_stop(client_status_runtime);
    status_client_tid.join();
    omni_runtime_destroy(client_status_runtime);
    sm_status_conn.close();

    raw_status_tid.join();
    stopSM(sm_reply_truncated_status);

    omnibinder::platform::TestProcess sm_reply_truncated_length = startSM(SM_PORT_REPLY);
    assert(sm_reply_truncated_length > 0);
    assert(waitSM(SM_PORT_REPLY));

    RawReplyCtx raw_length_ctx;
    raw_length_ctx.mode = RAW_REPLY_TRUNCATED_LENGTH;
    std::thread raw_length_tid;
    raw_length_tid = std::thread(rawReplyThread, &raw_length_ctx);
    for (int i = 0; i < 50 && !raw_length_ctx.ready; ++i) std::this_thread::sleep_for(std::chrono::microseconds(100000));
    assert(raw_length_ctx.ready);

    omnibinder::TcpConnection sm_length_conn;
    assert(connectTcp(sm_length_conn, "127.0.0.1", SM_PORT_REPLY));
    assert(registerFakeService(sm_length_conn, 9303, "ItemService", raw_length_ctx.port, std::string()));

    omni_runtime_t* client_length_runtime = omni_runtime_create();
    assert(omni_runtime_init(client_length_runtime, "127.0.0.1", SM_PORT_REPLY) == 0);
    demo_ItemService_proxy length_proxy;
    demo_ItemService_proxy_init(&length_proxy, client_length_runtime);
    std::thread length_client_tid([client_length_runtime]() { omni_runtime_start(client_length_runtime); });
    for (int i = 0; i < 200 && !omni_runtime_is_ready(client_length_runtime); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    assert(omni_runtime_is_ready(client_length_runtime));
    struct demo_Item length_input;
    demo_Item_init(&length_input);
    length_input.id = 90;
    struct demo_Item length_result;
    demo_Item_init(&length_result);
    ret = demo_ItemService_proxy_echo_item(&length_proxy, &length_input, &length_result);
    assert(ret == OMNI_ERR_DESERIALIZE);
    demo_Item_destroy(&length_input);
    demo_Item_destroy(&length_result);
    omni_runtime_stop(client_length_runtime);
    length_client_tid.join();
    omni_runtime_destroy(client_length_runtime);
    sm_length_conn.close();

    raw_length_tid.join();
    stopSM(sm_reply_truncated_length);
    return 0;
}
)CPP";

class GeneratedRuntimeTest : public ::testing::Test {
protected:
    static std::string dir_;
    static std::string idl_path_;
    static std::string cpp_harness_path_;
    static std::string c_harness_path_;

    static std::string getIncludeFlags() {
        return std::string("-DOMNIBINDER_LINUX") +
               " -D'OMNIBINDER_VERSION=\"" + std::string(OMNI_VERSION_FULL) + "\"'" +
               " -D'OMNIBINDER_VERSION_MAJOR=" + std::string(OMNI_VERSION_MAJOR) + "'" +
               " -D'OMNIBINDER_VERSION_MINOR=" + std::string(OMNI_VERSION_MINOR) + "'" +
               " -D'OMNIBINDER_VERSION_PATCH=" + std::string(OMNI_VERSION_PATCH) + "'" +
               " -I" + shellQuote(std::string(OMNI_SOURCE_DIR) + "/include") +
               " -I" + shellQuote(std::string(OMNI_SOURCE_DIR) + "/src") +
               " -I" + shellQuote(std::string(OMNI_SOURCE_DIR) + "/tests") +
               " -I" + shellQuote(dir_);
    }

    static std::string getLibPath() {
        return std::string(OMNI_BUILD_DIR) + "/target/lib/libomnibinder.a";
    }

    static void compileCppHarness() {
        std::string cmd = cxxToolchain() + getIncludeFlags() +
            " " + shellQuote(cpp_harness_path_) +
            " " + shellQuote(dir_ + "/guarded.cpp") +
            " " + shellQuote(getLibPath()) +
            " -lpthread -lrt -o " + shellQuote(dir_ + "/generated_cpp_harness");
        ASSERT_TRUE(runCommand(cmd));
    }

    static void compileCHarness() {
        std::string c_object = dir_ + "/guarded_c99.o";
        std::string compile_c = cToolchain() + getIncludeFlags() +
            " -c " + shellQuote(dir_ + "/guarded.c") + " -o " + shellQuote(c_object);
        ASSERT_TRUE(runCommand(compile_c));
        std::string cmd = cxxToolchain() + getIncludeFlags() +
            " " + shellQuote(c_harness_path_) +
            " " + shellQuote(c_object) +
            " " + shellQuote(getLibPath()) +
            " -lpthread -lrt -o " + shellQuote(dir_ + "/generated_c_harness");
        ASSERT_TRUE(runCommand(cmd));
    }

    static void compileArrayGuards() {
        const std::string cpp_source =
            "#include \"guarded.h\"\n"
            "static int rejected(const uint8_t* data, size_t size) {\n"
            "  omnibinder::Buffer buf(data, size); demo::ArrayPayload value;\n"
            "  return value.deserialize(buf) ? 0 : 1;\n"
            "}\n"
            "int main() {\n"
            "  const uint8_t huge[] = {0xff,0xff,0xff,0xff};\n"
            "  const uint8_t tiny[] = {2,0,0,0,1,0,0,0};\n"
            "  return (rejected(huge, sizeof(huge)) && rejected(tiny, sizeof(tiny))) ? 0 : 1;\n"
            "}\n";
        const std::string cpp_path = dir_ + "/array_guard_cpp.cpp";
        writeFile(cpp_path, cpp_source);
        std::string cpp_cmd = cxxToolchain() + getIncludeFlags() +
            " " + shellQuote(cpp_path) + " " + shellQuote(dir_ + "/guarded.cpp") +
            " " + shellQuote(getLibPath()) + " -lpthread -lrt -o " +
            shellQuote(dir_ + "/array_guard_cpp");
        ASSERT_TRUE(runCommand(cpp_cmd));

        const std::string c_source =
            "#include \"guarded_c.h\"\n"
            "static int rejected(const uint8_t* data, size_t size) {\n"
            "  omni_buffer_t* buf = omni_buffer_create_from(data, size);\n"
            "  demo_ArrayPayload value; int ok; demo_ArrayPayload_init(&value);\n"
            "  ok = demo_ArrayPayload_deserialize(&value, buf);\n"
            "  demo_ArrayPayload_destroy(&value); omni_buffer_destroy(buf); return !ok;\n"
            "}\n"
            "int main(void) {\n"
            "  const uint8_t huge[] = {0xff,0xff,0xff,0xff};\n"
            "  const uint8_t tiny[] = {2,0,0,0,1,0,0,0};\n"
            "  return (rejected(huge, sizeof(huge)) && rejected(tiny, sizeof(tiny))) ? 0 : 1;\n"
            "}\n";
        const std::string c_path = dir_ + "/array_guard_c.c";
        writeFile(c_path, c_source);
        std::string compile_guard_c = cToolchain() + getIncludeFlags() +
            " -c " + shellQuote(c_path) + " -o " + shellQuote(dir_ + "/array_guard_c.o");
        ASSERT_TRUE(runCommand(compile_guard_c));
        std::string c_cmd = cxxToolchain() + shellQuote(dir_ + "/array_guard_c.o") +
            " " + shellQuote(dir_ + "/guarded_c99.o") + " " + shellQuote(getLibPath()) +
            " -lpthread -lrt -o " + shellQuote(dir_ + "/array_guard_c");
        ASSERT_TRUE(runCommand(c_cmd));
    }

    static void SetUpTestSuite() {
        // 只清理本测试使用的 19961-19964 端口：原模式 '--port 1996' 会误杀
        // 并发的 test_heartbeat_reconnect 生命周期 SM（19966），导致 -j4 下必然失败
        int pkill_rc = system("pkill -f 'service_manager --port 1996[1-4]' 2>/dev/null || true");
        (void)pkill_rc;
        std::this_thread::sleep_for(std::chrono::microseconds(200000));

        char dir_template[] = "/tmp/omnibinder_generated_runtime_XXXXXX";
        char* dir_path = mkdtemp(dir_template);
        ASSERT_TRUE(dir_path != NULL);
        dir_ = dir_path;

        const std::string idl =
            "package demo;\n"
            "struct Item {\n"
            "    int32 id;\n"
            "}\n"
            "struct ArrayPayload {\n"
            "    array<int32> values;\n"
            "    array<array<int32>> nested;\n"
            "}\n"
            "topic ItemTopic {\n"
            "    Item item;\n"
            "}\n"
            "topic ItemState keyed by uint32 item_id {\n"
            "    int32 count;\n"
            "    int32 level;\n"
            "}\n"
            "service ItemService {\n"
            "    Item echoItem(Item item);\n"
            "    publishes ItemTopic period 0;\n"
            "    publishes ItemState period 100;\n"
            "}";

        idl_path_ = dir_ + "/guarded.bidl";
        writeFile(idl_path_, idl);

        AstFile ast;
        ParseContext ctx;
        ASSERT_TRUE(parseFile(idl_path_, ast, ctx));
        ASSERT_EQ(ctx.loaded_packages.count("demo"), 1u);

        CppCodeGen cpp_gen;
        CCodeGen c_gen;
        ASSERT_TRUE(cpp_gen.generate(ast, dir_, "guarded", ctx));
        ASSERT_TRUE(c_gen.generate(ast, dir_, "guarded", ctx));

        std::string cpp_harness = kCppHarnessTemplate;
        cpp_harness = replaceAll(cpp_harness, "__CPP_REQ_PORT__", "19961");
        cpp_harness = replaceAll(cpp_harness, "__CPP_REPLY_PORT__", "19962");
        cpp_harness = replaceAll(cpp_harness, "__SERVICE_MANAGER__", std::string(OMNI_BUILD_DIR) + "/target/bin/service_manager");

        std::string c_harness = kCHarnessTemplate;
        c_harness = replaceAll(c_harness, "__C_REQ_PORT__", "19963");
        c_harness = replaceAll(c_harness, "__C_REPLY_PORT__", "19964");
        c_harness = replaceAll(c_harness, "__SERVICE_MANAGER__", std::string(OMNI_BUILD_DIR) + "/target/bin/service_manager");

        cpp_harness_path_ = dir_ + "/generated_cpp_harness.cpp";
        c_harness_path_ = dir_ + "/generated_c_harness.cpp";
        writeFile(cpp_harness_path_, cpp_harness);
        writeFile(c_harness_path_, c_harness);

        // 所有编译在 SetUpTestSuite 内一次性完成，用例只负责运行：
        // 消除"Run* 依赖同二进制前一个 Compile* 产物"的顺序耦合，
        // 使 --gtest_shuffle / 单用例 filter 也能独立通过。
        compileCppHarness();
        compileCHarness();
        compileArrayGuards();
    }

    static void TearDownTestSuite() {
        if (!dir_.empty()) {
            int cleanup_rc = system(("rm -rf " + dir_).c_str());
            (void)cleanup_rc;
        }
    }
};

std::string GeneratedRuntimeTest::dir_;
std::string GeneratedRuntimeTest::idl_path_;
std::string GeneratedRuntimeTest::cpp_harness_path_;
std::string GeneratedRuntimeTest::c_harness_path_;

TEST_F(GeneratedRuntimeTest, RunGeneratedCppRuntimeHarness) {
    ASSERT_TRUE(runCommand(shellQuote(dir_ + "/generated_cpp_harness")));
}

TEST_F(GeneratedRuntimeTest, RunGeneratedCRuntimeHarness) {
    ASSERT_TRUE(runCommand(shellQuote(dir_ + "/generated_c_harness")));
}

TEST_F(GeneratedRuntimeTest, GeneratedArrayDeserializersRejectHostileCounts) {
    ASSERT_TRUE(runCommand(shellQuote(dir_ + "/array_guard_cpp")));
    ASSERT_TRUE(runCommand(shellQuote(dir_ + "/array_guard_c")));
}
