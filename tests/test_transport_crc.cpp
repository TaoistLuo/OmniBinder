// test_transport_crc.cpp — 真实 TCP/控制面/数据面 CRC 丢帧恢复集成测试
#include <gtest/gtest.h>
#include "test_common.h"
#include "runtime_thread.h"
#include "transport/tcp_connection.h"
#include "omnibinder/omnibinder.h"
#include "omnibinder/message.h"
#include "core/runtime_helpers.h"

#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

using namespace omnibinder;
using namespace omnibinder::test;

namespace {

const uint16_t kSmPort = 19985;
const uint32_t kIfaceId = fnv1a_32("CrcService");
const uint32_t kMethodEcho = fnv1a_32("Echo");

class CrcEchoService : public Service {
public:
    CrcEchoService() : Service("CrcService"), calls(0) {
        iface_.interface_id = kIfaceId;
        iface_.name = "CrcService";
        iface_.methods.push_back(MethodInfo(kMethodEcho, "Echo"));
    }
    const InterfaceInfo& interfaceInfo() const override { return iface_; }
    std::atomic<int> calls;
protected:
    int onInvoke(uint32_t method_id, const Buffer& request, Buffer& response) override {
        if (method_id != kMethodEcho) {
            return static_cast<int>(ErrorCode::ERR_METHOD_NOT_FOUND);
        }
        calls.fetch_add(1);
        if (request.size() > 0 && !response.writeRaw(request.data(), request.size())) {
            return static_cast<int>(ErrorCode::ERR_SERIALIZE);
        }
        return 0;
    }
private:
    InterfaceInfo iface_;
};

bool connectTcp(TcpConnection& transport, uint16_t port) {
    int ret = transport.connect("127.0.0.1", port);
    if (ret < 0) return false;
    if (ret == 1) {
        for (int i = 0; i < 200; ++i) {
            transport.checkConnectComplete();
            if (transport.state() == ConnectionState::CONNECTED) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }
    return transport.state() == ConnectionState::CONNECTED;
}

bool sendAllBytes(TcpConnection& transport, const Buffer& data) {
    return transport.sendAll(data.data(), data.size(), 2000, NULL) == 0;
}

bool sendMessage(TcpConnection& transport, const Message& msg) {
    Buffer wire;
    if (!msg.serialize(wire)) return false;
    return sendAllBytes(transport, wire);
}

bool recvMessage(TcpConnection& transport, Message& out, int timeout_ms) {
    Buffer input;
    uint8_t buf[2048];
    const int loops = timeout_ms / 10 > 0 ? timeout_ms / 10 : 1;
    for (int i = 0; i < loops; ++i) {
        int ret = transport.recv(buf, sizeof(buf));
        if (ret > 0) {
            input.writeRaw(buf, static_cast<size_t>(ret));
        }
        while (input.remaining() > 0) {
            const size_t pos = input.readPosition();
            MessageHeader header;
            size_t frame_size = 0;
            FrameStatus status = tryExtractFrame(input.data() + pos, input.remaining(),
                                                 header, frame_size);
            if (status == FrameStatus::Complete) {
                out.header = header;
                out.payload.clear();
                if (header.length > 0) {
                    out.payload.assign(input.data() + pos + MESSAGE_HEADER_SIZE, header.length);
                }
                input.trySetReadPosition(pos + frame_size);
                input.compact();
                return true;
            }
            if (status == FrameStatus::BadCrc) {
                input.trySetReadPosition(pos + frame_size);
                input.compact();
                continue;
            }
            if (status == FrameStatus::Corrupt) {
                return false;
            }
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

Buffer flipProtectedByte(const Message& msg, size_t offset_from_frame_start) {
    Buffer wire;
    EXPECT_TRUE(msg.serialize(wire));
    EXPECT_LT(offset_from_frame_start, wire.size() - MESSAGE_CRC_SIZE);
    wire.mutableData()[offset_from_frame_start] ^= 0x20u;
    EXPECT_FALSE(Message::verifyFrameCrc(wire.data(), wire.size()));
    return wire;
}

void appendInvoke(Message& msg, uint32_t seq, uint32_t iface, uint32_t method,
                  const std::string& payload) {
    msg = Message(MessageType::MSG_INVOKE, seq);
    ASSERT_TRUE(msg.payload.writeUint32(iface));
    ASSERT_TRUE(msg.payload.writeUint32(0));
    ASSERT_TRUE(msg.payload.writeUint32(method));
    ASSERT_TRUE(msg.payload.writeUint32(static_cast<uint32_t>(payload.size())));
    ASSERT_TRUE(msg.payload.writeRaw(payload.data(), payload.size()));
}

} // namespace

TEST(TransportCrcIntegration, ServiceDropsCorruptTcpFrameAndProcessesFollowingValidFrame) {
    TestPid sm = startProcess("./target/bin/service_manager", "--port", "19985", "--log-level", "3");
    ASSERT_GT(sm, 0);
    struct SmGuard {
        TestPid pid;
        explicit SmGuard(TestPid p) : pid(p) {}
        ~SmGuard() { if (pid > 0) stopProcess(pid); }
    } sm_guard(sm);
    ASSERT_TRUE(waitPortReady(kSmPort, 30));

    OmniRuntime runtime;
    CrcEchoService service;
    ASSERT_EQ(runtime.init("127.0.0.1", kSmPort), 0);
    ASSERT_EQ(runtime.registerService(&service), 0);
    test::RuntimeThread owner(runtime);
    for (int i = 0; i < 200 && !runtime.isReady(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ASSERT_TRUE(runtime.isReady());

    ServiceInfo info;
    ASSERT_EQ(runtime.lookupService("CrcService", info), 0);
    ASSERT_GT(info.port, 0);

    TcpConnection rogue;
    ASSERT_TRUE(connectTcp(rogue, info.port));

    // Complete the mandatory data-plane Session Hello handshake.
    SessionHello hello;
    hello.runtime_id = "crc-rogue";
    hello.incarnation_id = 77;
    hello.heartbeat_interval_ms = 3000;
    hello.requested_timeout_ms = 10000;
    hello.host_id = "crc-host";
    hello.process_name = "crc-rogue";
    hello.pid = static_cast<uint32_t>(platform::getPid());
    Message hello_msg(MessageType::MSG_SESSION_HELLO, 1);
    ASSERT_TRUE(serializeSessionHello(hello, hello_msg.payload));
    ASSERT_TRUE(sendMessage(rogue, hello_msg));
    Message ack;
    ASSERT_TRUE(recvMessage(rogue, ack, 2000));
    EXPECT_EQ(ack.getType(), MessageType::MSG_SESSION_HELLO_ACK);

    // Corrupted INVOKE followed in the same TCP burst by a valid INVOKE.
    Message bad_msg;
    appendInvoke(bad_msg, 10, kIfaceId, kMethodEcho, "BAD!");
    // Payload starts at 16-byte header + 16 bytes invoke metadata.
    Buffer bad_wire = flipProtectedByte(bad_msg, MESSAGE_HEADER_SIZE + 16);

    Message good_msg;
    appendInvoke(good_msg, 11, kIfaceId, kMethodEcho, "PING!");
    Buffer good_wire;
    ASSERT_TRUE(good_msg.serialize(good_wire));

    Buffer burst;
    ASSERT_TRUE(burst.writeRaw(bad_wire.data(), bad_wire.size()));
    ASSERT_TRUE(burst.writeRaw(good_wire.data(), good_wire.size()));
    ASSERT_TRUE(sendAllBytes(rogue, burst));

    Message reply;
    ASSERT_TRUE(recvMessage(rogue, reply, 3000));
    EXPECT_EQ(reply.getType(), MessageType::MSG_INVOKE_REPLY);
    EXPECT_EQ(reply.getSequence(), 11u) << "reply must correspond to valid frame only";

    int32_t status = -1;
    Buffer response;
    ASSERT_TRUE(decodeInvokeReplyPayload(reply, status, response));
    EXPECT_EQ(status, 0);
    ASSERT_EQ(response.size(), 5u);
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(response.data()), response.size()),
              "PING!");
    EXPECT_EQ(service.calls.load(), 1) << "corrupted INVOKE must never reach service";
    rogue.close();
}

TEST(TransportCrcIntegration, SmDropsCorruptControlFrameAndAnswersFollowingValidRequest) {
    TestPid sm = startProcess("./target/bin/service_manager", "--port", "19985", "--log-level", "3");
    ASSERT_GT(sm, 0);
    struct SmGuard {
        TestPid pid;
        explicit SmGuard(TestPid p) : pid(p) {}
        ~SmGuard() { if (pid > 0) stopProcess(pid); }
    } sm_guard(sm);
    ASSERT_TRUE(waitPortReady(kSmPort, 30));

    TcpConnection rogue;
    ASSERT_TRUE(connectTcp(rogue, kSmPort));

    Message bad_lookup(MessageType::MSG_LOOKUP, 10);
    ASSERT_TRUE(bad_lookup.payload.writeString("NoSuchService"));
    Buffer bad_wire = flipProtectedByte(bad_lookup, MESSAGE_HEADER_SIZE + 2);

    Message valid_list(MessageType::MSG_LIST_SERVICES, 11);
    Buffer valid_wire;
    ASSERT_TRUE(valid_list.serialize(valid_wire));

    Buffer burst;
    ASSERT_TRUE(burst.writeRaw(bad_wire.data(), bad_wire.size()));
    ASSERT_TRUE(burst.writeRaw(valid_wire.data(), valid_wire.size()));
    ASSERT_TRUE(sendAllBytes(rogue, burst));

    Message reply;
    ASSERT_TRUE(recvMessage(rogue, reply, 3000));
    EXPECT_EQ(reply.getType(), MessageType::MSG_LIST_SERVICES_REPLY);
    EXPECT_EQ(reply.getSequence(), 11u) << "corrupted lookup must be discarded";
    EXPECT_EQ(reply.header.version, OMNI_VERSION);
    rogue.close();
}
