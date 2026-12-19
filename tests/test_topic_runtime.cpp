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

} // namespace

TEST(TopicRuntimeSeqFilter, NewerAndDuplicateHandlingByMode) {
    TopicRuntime rt;
    const uint32_t tid = fnv1a_32("state/topic");
    std::vector<std::string> trace;

    rt.rememberSubscription("state/topic", serviceSelector("Pub"),
        [&trace](const std::string&, const std::string&, uint32_t, const Buffer&) {
            trace.push_back("every");
        }, 0, TopicCallbackMode::EveryFrame);
    rt.rememberSubscription("state/topic", instanceSelector("Pub", "inst-1"),
        [&trace](const std::string&, const std::string&, uint32_t, const Buffer&) {
            trace.push_back("change");
        }, 0, TopicCallbackMode::OnChange);

    Buffer d = makeData(1);
    // first sample: both modes receive even if seq is arbitrary
    rt.dispatchFrom("Pub", "host-a", "inst-1", tid, 7u, 10u, d);
    ASSERT_EQ(trace.size(), 2u);
    EXPECT_EQ(trace[0], "every");
    EXPECT_EQ(trace[1], "change");

    // same seq retransmission: EveryFrame receives, OnChange does not
    trace.clear();
    rt.dispatchFrom("Pub", "host-a", "inst-1", tid, 7u, 10u, d);
    ASSERT_EQ(trace.size(), 1u);
    EXPECT_EQ(trace[0], "every");

    // newer seq: both receive
    trace.clear();
    rt.dispatchFrom("Pub", "host-a", "inst-1", tid, 7u, 12u, d);
    ASSERT_EQ(trace.size(), 2u);

    // older seq: dropped for every mode
    trace.clear();
    rt.dispatchFrom("Pub", "host-a", "inst-1", tid, 7u, 11u, d);
    EXPECT_TRUE(trace.empty());

    // duplicate of the newest seq: only EveryFrame
    trace.clear();
    rt.dispatchFrom("Pub", "host-a", "inst-1", tid, 7u, 12u, d);
    ASSERT_EQ(trace.size(), 1u);
    EXPECT_EQ(trace[0], "every");
}

TEST(TopicRuntimeSeqFilter, EpochChangeResetsBaseline) {
    TopicRuntime rt;
    const uint32_t tid = fnv1a_32("state/epoch");
    int every_hits = 0;
    int change_hits = 0;
    rt.rememberSubscription("state/epoch", serviceSelector("Pub"),
        [&every_hits](const std::string&, const std::string&, uint32_t, const Buffer&) {
            every_hits++;
        }, 0, TopicCallbackMode::EveryFrame);
    rt.rememberSubscription("state/epoch", instanceSelector("Pub", "inst-1"),
        [&change_hits](const std::string&, const std::string&, uint32_t, const Buffer&) {
            change_hits++;
        }, 0, TopicCallbackMode::OnChange);
    Buffer d = makeData(0);

    rt.dispatchFrom("Pub", "host-a", "inst-1", tid, 100u, 50u, d);
    EXPECT_EQ(every_hits, 1);
    EXPECT_EQ(change_hits, 1);

    // Publisher restarted: new epoch, seq restarts at 1 -> accepted by both
    rt.dispatchFrom("Pub", "host-a", "inst-1", tid, 200u, 1u, d);
    EXPECT_EQ(every_hits, 2);
    EXPECT_EQ(change_hits, 2);

    // Same new-epoch seq is a retransmission
    rt.dispatchFrom("Pub", "host-a", "inst-1", tid, 200u, 1u, d);
    EXPECT_EQ(every_hits, 3);
    EXPECT_EQ(change_hits, 2);

    // Older seq within the new epoch is rejected
    rt.dispatchFrom("Pub", "host-a", "inst-1", tid, 200u, 0u, d);
    EXPECT_EQ(every_hits, 3);
    EXPECT_EQ(change_hits, 2);
}

TEST(TopicRuntimeSeqFilter, SourcesAreIsolatedAndLateSubscriberSeesCurrentSeq) {
    TopicRuntime rt;
    const uint32_t tid = fnv1a_32("state/multi");
    int a_hits = 0;
    int b_hits = 0;
    rt.rememberSubscription("state/multi", anySelector(),
        [&a_hits](const std::string&, const std::string&, uint32_t, const Buffer&) {
            a_hits++;
        }, 0, TopicCallbackMode::OnChange);
    Buffer d = makeData(1);

    rt.dispatchFrom("Pub", "host-a", "inst-a", tid, 1u, 5u, d);
    rt.dispatchFrom("Pub", "host-b", "inst-b", tid, 1u, 1u, d);
    EXPECT_EQ(a_hits, 2);

    // Same seq from the other instance must not be treated as duplicate.
    rt.dispatchFrom("Pub", "host-b", "inst-b", tid, 1u, 1u, d);
    EXPECT_EQ(a_hits, 2);
    rt.dispatchFrom("Pub", "host-a", "inst-a", tid, 1u, 5u, d);
    EXPECT_EQ(a_hits, 2);

    // Late OnChange subscriber must receive the next periodic retransmission of
    // the current seq rather than waiting for a version change.
    int late_hits = 0;
    TopicRuntime::SubscriptionSelector inst_a;
    inst_a.publisher_service = "Pub";
    inst_a.instance_id = "inst-a";
    inst_a.instance_level = true;
    rt.rememberSubscription("state/multi", inst_a,
        [&late_hits](const std::string&, const std::string&, uint32_t, const Buffer&) {
            late_hits++;
        }, 0, TopicCallbackMode::OnChange);

    rt.dispatchFrom("Pub", "host-a", "inst-a", tid, 1u, 5u, d);
    EXPECT_EQ(late_hits, 1);

    // Filtered-out instance does not create state for the instance selector.
    rt.dispatchFrom("Pub", "host-b", "inst-b", tid, 1u, 9u, d);
    EXPECT_EQ(late_hits, 1);
    EXPECT_EQ(b_hits, 0);
}

TEST(TopicRuntimeSeqFilter, UnsubscribeRemovesCallback) {
    TopicRuntime rt;
    const uint32_t tid = fnv1a_32("state/remove");
    int hits = 0;
    TopicRuntime::SubscriptionSelector sel;
    rt.rememberSubscription("state/remove", sel,
        [&hits](const std::string&, const std::string&, uint32_t, const Buffer&) {
            hits++;
        }, 0, TopicCallbackMode::EveryFrame);
    Buffer d = makeData(3);
    rt.dispatchFrom("Pub", "host", "inst", tid, 1u, 1u, d);
    EXPECT_EQ(hits, 1);

    rt.forgetSubscription("state/remove", sel);
    rt.dispatchFrom("Pub", "host", "inst", tid, 1u, 2u, d);
    EXPECT_EQ(hits, 1);

    // Re-subscribe starts fresh and accepts the current seq as first sample.
    int again = 0;
    rt.rememberSubscription("state/remove", sel,
        [&again](const std::string&, const std::string&, uint32_t, const Buffer&) {
            again++;
        }, 0, TopicCallbackMode::OnChange);
    rt.dispatchFrom("Pub", "host", "inst", tid, 1u, 2u, d);
    EXPECT_EQ(again, 1);
}
