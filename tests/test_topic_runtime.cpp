#include <gtest/gtest.h>
#include "core/topic_runtime.h"

#include <string>
#include <vector>

using namespace omnibinder;

namespace {

Buffer makeData(int32_t value) {
    Buffer b;
    EXPECT_TRUE(b.writeInt32(value));
    return b;
}

TopicRuntime::SubscriptionSelector anySelector() {
    return TopicRuntime::SubscriptionSelector();
}

TopicRuntime::SubscriptionSelector serviceSelector(const std::string& publisher) {
    TopicRuntime::SubscriptionSelector s;
    s.publisher_service = publisher;
    return s;
}

TopicRuntime::SubscriptionSelector instanceSelector(const std::string& publisher,
                                                     const std::string& instance_id) {
    TopicRuntime::SubscriptionSelector s;
    s.publisher_service = publisher;
    s.instance_id = instance_id;
    s.instance_level = true;
    return s;
}

TopicKeyedUpdate makeUpdate(uint32_t topic_id, uint64_t epoch, uint64_t key,
                            uint64_t version) {
    TopicKeyedUpdate update;
    update.topic_id = topic_id;
    update.epoch = epoch;
    update.key = key;
    update.version = version;
    return update;
}

} // namespace

TEST(TopicRuntimeFrameFilter, DuplicateAndOlderFramesAreDropped) {
    TopicRuntime rt;
    const uint32_t tid = fnv1a_32("topic/frame");
    int hits = 0;
    uint64_t last_key = 999;
    uint64_t last_version = 0;
    rt.rememberSubscription("topic/frame", anySelector(),
        [&hits, &last_key, &last_version](const TopicKeyedUpdate& update,
                                          const Buffer&) {
            hits++;
            last_key = update.key;
            last_version = update.version;
        }, 0);

    Buffer d = makeData(1);
    TopicKeyedUpdate update = makeUpdate(tid, 7u, 42u, 1u);
    rt.dispatchFrom("Pub", update, 10u, d);
    EXPECT_EQ(hits, 1);
    EXPECT_EQ(last_key, 42u);
    EXPECT_EQ(last_version, 1u);

    // 同帧 seq 重发直接丢弃（不再有 per-frame callback mode）。
    rt.dispatchFrom("Pub", update, 10u, d);
    EXPECT_EQ(hits, 1);

    // 更大帧 seq 的更新即使 key/version 更小也交给上层按 per-key version 过滤。
    TopicKeyedUpdate older = makeUpdate(tid, 7u, 42u, 0u);
    older.snapshot = true;
    rt.dispatchFrom("Pub", older, 12u, d);
    EXPECT_EQ(hits, 2);

    // 旧帧 seq 丢弃。
    rt.dispatchFrom("Pub", update, 11u, d);
    EXPECT_EQ(hits, 2);
}

TEST(TopicRuntimeFrameFilter, EpochChangeResetsBaseline) {
    TopicRuntime rt;
    const uint32_t tid = fnv1a_32("topic/epoch");
    int hits = 0;
    rt.rememberSubscription("topic/epoch", serviceSelector("Pub"),
        [&hits](const TopicKeyedUpdate&, const Buffer&) { hits++; }, 0);
    Buffer d = makeData(0);

    rt.dispatchFrom("Pub", makeUpdate(tid, 100u, 0u, 1u), 50u, d);
    EXPECT_EQ(hits, 1);

    // publisher 重启：新 epoch 的任意起始帧 seq 都建立新基线。
    rt.dispatchFrom("Pub", makeUpdate(tid, 200u, 0u, 1u), 1u, d);
    EXPECT_EQ(hits, 2);

    rt.dispatchFrom("Pub", makeUpdate(tid, 200u, 0u, 1u), 1u, d);
    EXPECT_EQ(hits, 2);

    rt.dispatchFrom("Pub", makeUpdate(tid, 200u, 0u, 0u), 0u, d);
    EXPECT_EQ(hits, 2);
}

TEST(TopicRuntimeFrameFilter, SourcesAreIsolatedAndLateSubscriberSeesNextFrame) {
    TopicRuntime rt;
    const uint32_t tid = fnv1a_32("topic/multi");
    int hits = 0;
    rt.rememberSubscription("topic/multi", anySelector(),
        [&hits](const TopicKeyedUpdate&, const Buffer&) { hits++; }, 0);
    Buffer d = makeData(1);

    TopicKeyedUpdate a = makeUpdate(tid, 1u, 1u, 1u);
    a.instance_id = "inst-a";
    rt.dispatchFrom("Pub", a, 5u, d);
    TopicKeyedUpdate b = makeUpdate(tid, 1u, 2u, 2u);
    b.instance_id = "inst-b";
    rt.dispatchFrom("Pub", b, 1u, d);
    EXPECT_EQ(hits, 2);

    // source 身份不同，不会互相去重。
    rt.dispatchFrom("Pub", b, 1u, d);
    EXPECT_EQ(hits, 2);

    int late_hits = 0;
    rt.rememberSubscription("topic/multi", instanceSelector("Pub", "inst-a"),
        [&late_hits](const TopicKeyedUpdate&, const Buffer&) { late_hits++; }, 0);
    // 后加入的订阅拥有独立的帧 seq 基线：即使 seq 未变，下一帧 snapshot 也可见。
    TopicKeyedUpdate late = makeUpdate(tid, 1u, 1u, 1u);
    late.instance_id = "inst-a";
    rt.dispatchFrom("Pub", late, 5u, d);
    EXPECT_EQ(late_hits, 1);

    TopicKeyedUpdate other = makeUpdate(tid, 1u, 2u, 2u);
    other.instance_id = "inst-b";
    rt.dispatchFrom("Pub", other, 9u, d);
    EXPECT_EQ(late_hits, 1);
}

TEST(TopicRuntimeFrameFilter, UnsubscribeRemovesCallback) {
    TopicRuntime rt;
    const uint32_t tid = fnv1a_32("topic/remove");
    int hits = 0;
    TopicRuntime::SubscriptionSelector sel;
    rt.rememberSubscription("topic/remove", sel,
        [&hits](const TopicKeyedUpdate&, const Buffer&) { hits++; }, 0);
    Buffer d = makeData(3);
    rt.dispatchFrom("Pub", makeUpdate(tid, 1u, 0u, 1u), 1u, d);
    EXPECT_EQ(hits, 1);

    rt.forgetSubscription("topic/remove", sel);
    rt.dispatchFrom("Pub", makeUpdate(tid, 1u, 0u, 2u), 2u, d);
    EXPECT_EQ(hits, 1);

    int again = 0;
    rt.rememberSubscription("topic/remove", sel,
        [&again](const TopicKeyedUpdate&, const Buffer&) { again++; }, 0);
    rt.dispatchFrom("Pub", makeUpdate(tid, 1u, 0u, 2u), 2u, d);
    EXPECT_EQ(again, 1);
}
