#include <gtest/gtest.h>
#include "core/message_reader.h"
#include "omnibinder/message.h"

#include <cstring>
#include <vector>

using namespace omnibinder;

namespace {

class FakeTransport : public IMessageConnection {
public:
    explicit FakeTransport(bool framed) : framed_(framed), pos_(0) {}

    void appendFrame(const Message& msg) {
        Buffer out;
        EXPECT_TRUE(msg.serialize(out));
        if (framed_) {
            imported_frames_.push_back(std::vector<uint8_t>(out.data(), out.data() + out.size()));
        } else {
            stream_.insert(stream_.end(), out.data(), out.data() + out.size());
        }
    }

    void appendRawStream(const uint8_t* data, size_t len) {
        stream_.insert(stream_.end(), data, data + len);
    }

    void appendFramedRaw(const std::vector<uint8_t>& frame) {
        imported_frames_.push_back(frame);
    }

    std::vector<uint8_t> lastFrame() const { return last_frame_; }

    int send(const uint8_t*, size_t) override { return 0; }
    int sendAll(const uint8_t*, size_t, uint32_t, uint32_t*) override { return 0; }

    int recv(uint8_t* buf, size_t buf_size) override {
        if (framed_) {
            if (imported_frames_.empty()) return 0;
            const std::vector<uint8_t>& frame = imported_frames_.front();
            if (buf_size < frame.size()) return -1;
            std::memcpy(buf, frame.data(), frame.size());
            last_frame_ = frame;
            imported_frames_.erase(imported_frames_.begin());
            return static_cast<int>(frame.size());
        }
        if (pos_ >= stream_.size()) return 0;
        size_t n = stream_.size() - pos_;
        if (n > buf_size) n = buf_size;
        std::memcpy(buf, stream_.data() + pos_, n);
        pos_ += n;
        return static_cast<int>(n);
    }

    void consumeReadiness() override {}
    bool isFramed() const override { return framed_; }

    int peekFrameSize(size_t& out_length) override {
        if (!framed_) {
            out_length = 0;
            return 0;
        }
        if (imported_frames_.empty()) {
            out_length = 0;
            return 0;
        }
        out_length = imported_frames_.front().size();
        return 1;
    }

    void close() override {}
    ConnectionState state() const override { return ConnectionState::CONNECTED; }
    int fd() const override { return -1; }
    TransportType type() const override {
        return framed_ ? TransportType::SHM : TransportType::TCP;
    }

private:
    bool framed_;
    size_t pos_;
    std::vector<uint8_t> stream_;
    std::vector<std::vector<uint8_t> > imported_frames_;
    std::vector<uint8_t> last_frame_;
};

std::vector<uint8_t> serializedBytes(const Message& msg) {
    Buffer out;
    EXPECT_TRUE(msg.serialize(out));
    return std::vector<uint8_t>(out.data(), out.data() + out.size());
}

Message makeMessage(MessageType type, uint32_t seq, const char* payload) {
    Message msg(type, seq);
    if (payload) {
        EXPECT_TRUE(msg.payload.writeString(payload));
    }
    return msg;
}

std::vector<uint8_t> corruptedCopy(std::vector<uint8_t> bytes) {
    // Flip a payload bit while keeping header/length/framing valid.
    bytes[MESSAGE_HEADER_SIZE + 1] ^= 0x40u;
    return bytes;
}

} // namespace

TEST(FrameIntegrity, RepresentativeControlAndDataFramesCarryCrc) {
    const MessageType types[] = {
        MessageType::MSG_REGISTER,
        MessageType::MSG_REGISTER_REPLY,
        MessageType::MSG_LOOKUP,
        MessageType::MSG_LOOKUP_REPLY,
        MessageType::MSG_LIST_SERVICES,
        MessageType::MSG_LIST_SERVICES_REPLY,
        MessageType::MSG_QUERY_INTERFACES,
        MessageType::MSG_QUERY_INTERFACES_REPLY,
        MessageType::MSG_SUBSCRIBE_SERVICE_WATCH,
        MessageType::MSG_SERVICE_WATCH_NOTIFY,
        MessageType::MSG_PUBLISH_TOPIC,
        MessageType::MSG_SUBSCRIBE_TOPIC,
        MessageType::MSG_TOPIC_PUBLISHER_NOTIFY,
        MessageType::MSG_RUNTIME_HELLO,
        MessageType::MSG_RUNTIME_HELLO_REPLY,
        MessageType::MSG_CONTROL_HEARTBEAT,
        MessageType::MSG_CONTROL_HEARTBEAT_ACK,
        MessageType::MSG_DIAG_SET_LOG_LEVEL,
        MessageType::MSG_DIAG_WATCH_START,
        MessageType::MSG_DIAG_WATCH_START_REPLY,
        MessageType::MSG_INVOKE,
        MessageType::MSG_INVOKE_REPLY,
        MessageType::MSG_INVOKE_ONEWAY,
        MessageType::MSG_BROADCAST,
        MessageType::MSG_SUBSCRIBE_BROADCAST,
        MessageType::MSG_SESSION_HELLO,
        MessageType::MSG_SESSION_HELLO_ACK,
        MessageType::MSG_HEARTBEAT,
        MessageType::MSG_HEARTBEAT_ACK
    };
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
        Message msg = makeMessage(types[i], static_cast<uint32_t>(i + 1), "crc");
        Buffer wire;
        ASSERT_TRUE(msg.serialize(wire));
        EXPECT_EQ(wire.size(), MESSAGE_HEADER_SIZE + msg.payload.size() + MESSAGE_CRC_SIZE);
        EXPECT_TRUE(Message::verifyFrameCrc(wire.data(), wire.size())) << "type " << i;
    }

    // Empty payload frame must still carry a valid CRC.
    Message empty(MessageType::MSG_HEARTBEAT, 5);
    Buffer wire;
    ASSERT_TRUE(empty.serialize(wire));
    EXPECT_EQ(wire.size(), MESSAGE_HEADER_SIZE + MESSAGE_CRC_SIZE);
    EXPECT_TRUE(Message::verifyFrameCrc(wire.data(), wire.size()));
}

TEST(FrameIntegrity, StreamReaderDropsBadCrcAndContinuesWithNextFrame) {
    FakeTransport transport(false);
    Message first = makeMessage(MessageType::MSG_INVOKE_REPLY, 1, "one");
    Message second = makeMessage(MessageType::MSG_INVOKE_REPLY, 2, "two");
    Message third = makeMessage(MessageType::MSG_INVOKE_REPLY, 3, "three");
    std::vector<uint8_t> bad = corruptedCopy(serializedBytes(second));
    transport.appendFrame(first);
    transport.appendRawStream(bad.data(), bad.size());
    transport.appendFrame(third);

    Buffer recv_buf;
    Message out;
    ASSERT_EQ(readNextMessage(transport, recv_buf, out), 1);
    EXPECT_EQ(out.getSequence(), 1u);

    // Corrupted frame is consumed and discarded; the next valid frame is returned.
    ASSERT_EQ(readNextMessage(transport, recv_buf, out), 1);
    EXPECT_EQ(out.getSequence(), 3u);
    EXPECT_EQ(readNextMessage(transport, recv_buf, out), 0);
}

TEST(FrameIntegrity, StreamReaderRejectsInvalidHeader) {
    FakeTransport transport(false);
    Message msg = makeMessage(MessageType::MSG_REGISTER, 4, "x");
    std::vector<uint8_t> bytes = serializedBytes(msg);
    bytes[0] ^= 0xFFu; // magic corruption cannot be skipped safely
    transport.appendRawStream(bytes.data(), bytes.size());

    Buffer recv_buf;
    Message out;
    EXPECT_EQ(readNextMessage(transport, recv_buf, out), -1);
}

TEST(FrameIntegrity, FramedReaderDropsBadCrcAndContinues) {
    FakeTransport transport(true);
    Message first = makeMessage(MessageType::MSG_BROADCAST, 10, "state-1");
    Message second = makeMessage(MessageType::MSG_BROADCAST, 11, "state-2");
    Message third = makeMessage(MessageType::MSG_BROADCAST, 12, "state-3");
    transport.appendFrame(first);
    transport.appendFramedRaw(corruptedCopy(serializedBytes(second)));
    transport.appendFrame(third);

    Buffer recv_buf;
    Message out;
    ASSERT_EQ(readNextMessage(transport, recv_buf, out), 1);
    EXPECT_EQ(out.getSequence(), 10u);

    ASSERT_EQ(readNextMessage(transport, recv_buf, out), 1);
    EXPECT_EQ(out.getSequence(), 12u);
    EXPECT_EQ(readNextMessage(transport, recv_buf, out), 0);
}

TEST(FrameIntegrity, MultipleConsecutiveCorruptFramesDoNotBreakFollowingFrames) {
    FakeTransport transport(false);
    Message valid_a = makeMessage(MessageType::MSG_CONTROL_HEARTBEAT_ACK, 20, nullptr);
    Message valid_b = makeMessage(MessageType::MSG_CONTROL_HEARTBEAT_ACK, 21, nullptr);
    Message bad_msg = makeMessage(MessageType::MSG_CONTROL_HEARTBEAT, 19, "bad");
    std::vector<uint8_t> bad = corruptedCopy(serializedBytes(bad_msg));
    std::vector<uint8_t> bad2 = bad;
    bad2[MESSAGE_HEADER_SIZE + 3] ^= 0x01u;
    transport.appendRawStream(bad.data(), bad.size());
    transport.appendRawStream(bad2.data(), bad2.size());
    transport.appendFrame(valid_a);
    transport.appendFrame(valid_b);

    Buffer recv_buf;
    Message out;
    ASSERT_EQ(readNextMessage(transport, recv_buf, out), 1);
    EXPECT_EQ(out.getSequence(), 20u);
    ASSERT_EQ(readNextMessage(transport, recv_buf, out), 1);
    EXPECT_EQ(out.getSequence(), 21u);
    EXPECT_EQ(readNextMessage(transport, recv_buf, out), 0);
}
