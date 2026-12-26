#include <gtest/gtest.h>
#include "enum_union.bidl.h"
#include "enum_union.bidl_c.h"

#include <cstring>
#include <limits>
#include <string>
#include <vector>

TEST(IdlEnumUnionGeneratedTest, CppUnionLifecycleAndRoundtrip) {
    eudemo::Payload p;
    EXPECT_EQ(p.tag(), eudemo::Payload::Tag::PAYLOAD_UNSET);
    EXPECT_FALSE(p.is_code());
    EXPECT_FALSE(p.is_text());
    EXPECT_FALSE(p.is_data());

    omnibinder::Buffer empty;
    ASSERT_TRUE(p.serialize(empty));
    EXPECT_EQ(empty.size(), 1u);
    const uint8_t* empty_data = empty.data();
    EXPECT_EQ(empty_data[0], 0u);
    eudemo::Payload empty_copy;
    omnibinder::Buffer empty_buf(empty_data, empty.size());
    EXPECT_TRUE(empty_copy.deserialize(empty_buf));
    EXPECT_EQ(empty_copy.tag(), eudemo::Payload::Tag::PAYLOAD_UNSET);

    p.set_code(42);
    EXPECT_TRUE(p.is_code());
    EXPECT_EQ((*p.get_code()), 42);
    EXPECT_EQ(p.tag(), eudemo::Payload::Tag::PAYLOAD_CODE);

    omnibinder::Buffer code_buf;
    ASSERT_TRUE(p.serialize(code_buf));
    EXPECT_EQ(code_buf.size(), 5u);
    EXPECT_EQ(code_buf.data()[0], 1u);
    eudemo::Payload code_out;
    code_out.set_text("stale");
    omnibinder::Buffer code_in(code_buf.data(), code_buf.size());
    ASSERT_TRUE(code_out.deserialize(code_in));
    EXPECT_EQ(code_out.tag(), eudemo::Payload::Tag::PAYLOAD_CODE);
    ASSERT_TRUE(code_out.is_code());
    EXPECT_EQ((*code_out.get_code()), 42);

    eudemo::Payload text;
    text.set_text("hello enum union");
    eudemo::Payload copied(text);
    EXPECT_TRUE(copied.is_text());
    EXPECT_EQ((*copied.get_text()), "hello enum union");
    eudemo::Payload moved(std::move(copied));
    EXPECT_TRUE(moved.is_text());
    EXPECT_EQ((*moved.get_text()), "hello enum union");
    eudemo::Payload assigned;
    assigned = text;
    EXPECT_TRUE(assigned.is_text());
    EXPECT_EQ((*assigned.get_text()), "hello enum union");
    assigned = std::move(moved);
    EXPECT_TRUE(assigned.is_text());
    EXPECT_EQ((*assigned.get_text()), "hello enum union");
    assigned.clear();
    EXPECT_EQ(assigned.tag(), eudemo::Payload::Tag::PAYLOAD_UNSET);

    // setter self-alias: copy value before clearing the old active branch
    eudemo::Payload self_alias;
    self_alias.set_text("self-text");
    self_alias.set_text((*self_alias.get_text()));
    EXPECT_TRUE(self_alias.is_text());
    EXPECT_EQ((*self_alias.get_text()), "self-text");
    self_alias.set_code(17);
    self_alias.set_code((*self_alias.get_code()));
    EXPECT_TRUE(self_alias.is_code());
    EXPECT_EQ((*self_alias.get_code()), 17);

    eudemo::SensorData sensor;
    sensor.sensor_id = 7;
    sensor.mode = eudemo::Mode::ONLINE;
    sensor.label = "sensor";
    p.set_data(sensor);
    sensor.sensor_id = 99;
    EXPECT_TRUE(p.is_data());
    EXPECT_EQ((*p.get_data()).sensor_id, 7);
    EXPECT_EQ((*p.get_data()).mode, eudemo::Mode::ONLINE);
    EXPECT_EQ((*p.get_data()).label, "sensor");
    p.set_data((*p.get_data()));
    EXPECT_TRUE(p.is_data());
    EXPECT_EQ((*p.get_data()).sensor_id, 7);
    EXPECT_EQ((*p.get_data()).label, "sensor");

    std::vector<uint8_t> bytes;
    bytes.push_back(0x01);
    bytes.push_back(0x02);
    p.set_blob(bytes);
    EXPECT_TRUE(p.is_blob());
    EXPECT_EQ((*p.get_blob()), bytes);
    bytes[0] = 0x7f;
    EXPECT_EQ((*p.get_blob())[0], 0x01u);
    p.set_blob((*p.get_blob()));
    EXPECT_TRUE(p.is_blob());
    ASSERT_EQ((*p.get_blob()).size(), 2u);
    EXPECT_EQ((*p.get_blob())[0], 0x01u);
    EXPECT_EQ((*p.get_blob())[1], 0x02u);

    std::vector<eudemo::Mode> modes;
    modes.push_back(eudemo::Mode::OFFLINE);
    modes.push_back(eudemo::Mode::FAULT);
    p.set_modes(modes);
    EXPECT_TRUE(p.is_modes());
    ASSERT_EQ((*p.get_modes()).size(), 2u);
    EXPECT_EQ((*p.get_modes())[1], eudemo::Mode::FAULT);
    p.set_modes((*p.get_modes()));
    EXPECT_TRUE(p.is_modes());
    ASSERT_EQ((*p.get_modes()).size(), 2u);
    EXPECT_EQ((*p.get_modes())[0], eudemo::Mode::OFFLINE);

    // enum 与 topic 都可以直接作为 union 分支。
    eudemo::Payload mode_payload;
    mode_payload.set_mode(eudemo::Mode::FAULT);
    EXPECT_TRUE(mode_payload.is_mode());
    EXPECT_EQ((*mode_payload.get_mode()), eudemo::Mode::FAULT);
    eudemo::Metric metric;
    metric.mode = eudemo::Mode::ONLINE;
    eudemo::Box metric_box;
    metric_box.set_metric(metric);
    EXPECT_TRUE(metric_box.is_metric());
    EXPECT_EQ(metric_box.get_metric()->mode, eudemo::Mode::ONLINE);
    metric.mode = eudemo::Mode::OFFLINE;
    EXPECT_EQ(metric_box.get_metric()->mode, eudemo::Mode::ONLINE);

    eudemo::Wrapped wrapped;
    wrapped.set_payload(p);
    EXPECT_TRUE(wrapped.is_payload());
    EXPECT_TRUE(wrapped.get_payload()->is_modes());
    omnibinder::Buffer wrapped_buf;
    ASSERT_TRUE(wrapped.serialize(wrapped_buf));
    eudemo::Wrapped wrapped_out;
    omnibinder::Buffer wrapped_in(wrapped_buf.data(), wrapped_buf.size());
    ASSERT_TRUE(wrapped_out.deserialize(wrapped_in));
    EXPECT_TRUE(wrapped_out.is_payload());
    EXPECT_TRUE(wrapped_out.get_payload()->is_modes());
    ASSERT_EQ(wrapped_out.get_payload()->get_modes()->size(), 2u);
    EXPECT_EQ((*wrapped_out.get_payload()->get_modes())[0], eudemo::Mode::OFFLINE);
}

TEST(IdlEnumUnionGeneratedTest, CppUnsetDefaultAndUnknownTagDeserialize) {
    eudemo::Payload p;
    p.set_code(5);
    omnibinder::Buffer raw;
    raw.writeUint8(9);
    raw.writeInt32(123);
    omnibinder::Buffer in(raw.data(), raw.size());
    EXPECT_FALSE(p.deserialize(in));
    EXPECT_EQ(p.tag(), eudemo::Payload::Tag::PAYLOAD_UNSET);
    EXPECT_FALSE(p.is_code());

    // 序列化失败时目标 tag 与对象状态不变，缓冲写游标回滚
    eudemo::Payload failed_serialize;
    failed_serialize.set_text("keep");
    omnibinder::Buffer broken;
    broken.assign(NULL, std::numeric_limits<size_t>::max());
    ASSERT_FALSE(broken.writeOk());
    EXPECT_FALSE(failed_serialize.serialize(broken));
    EXPECT_EQ(broken.size(), 0u);
    EXPECT_TRUE(failed_serialize.is_text());
    EXPECT_EQ((*failed_serialize.get_text()), "keep");

    // 未知 enum 数值必须保留原样，再次序列化写回同一个底层数值
    omnibinder::Buffer enum_raw;
    enum_raw.writeUint8(200);
    eudemo::ModeHolder s;
    omnibinder::Buffer enum_in(enum_raw.data(), enum_raw.size());
    ASSERT_TRUE(s.deserialize(enum_in));
    EXPECT_EQ(static_cast<unsigned>(static_cast<std::uint8_t>(s.mode)), 200u);
    omnibinder::Buffer enum_out;
    ASSERT_TRUE(s.serialize(enum_out));
    ASSERT_EQ(enum_out.size(), enum_raw.size());
    EXPECT_EQ(enum_out.data()[0], 200u);
}

TEST(IdlEnumUnionGeneratedTest, CppEnvelopeAndTopicWithArrayOfUnionAndEnum) {
    eudemo::Envelope env;
    env.mode = eudemo::Mode::ONLINE;
    eudemo::Payload code;
    code.set_code(3);
    eudemo::Payload text;
    text.set_text("x");
    env.payloads.push_back(code);
    env.payloads.push_back(text);
    env.modes.push_back(eudemo::Mode::OFFLINE);
    env.modes.push_back(eudemo::Mode::FAULT);
    env.payload = code;
    env.wrapped.set_payload(text);
    std::vector<eudemo::Payload> inner;
    inner.push_back(text);
    env.nested.push_back(inner);

    omnibinder::Buffer buf;
    ASSERT_TRUE(env.serialize(buf));
    eudemo::Envelope decoded;
    omnibinder::Buffer in(buf.data(), buf.size());
    ASSERT_TRUE(decoded.deserialize(in));
    EXPECT_EQ(decoded.mode, eudemo::Mode::ONLINE);
    ASSERT_EQ(decoded.payloads.size(), 2u);
    EXPECT_TRUE(decoded.payloads[0].is_code());
    EXPECT_EQ(*decoded.payloads[0].get_code(), 3);
    EXPECT_TRUE(decoded.payloads[1].is_text());
    EXPECT_EQ(*decoded.payloads[1].get_text(), "x");
    ASSERT_EQ(decoded.modes.size(), 2u);
    EXPECT_EQ(decoded.modes[1], eudemo::Mode::FAULT);
    EXPECT_TRUE(decoded.payload.is_code());
    EXPECT_TRUE(decoded.wrapped.is_payload());
    EXPECT_TRUE(decoded.wrapped.get_payload()->is_text());
    ASSERT_EQ(decoded.nested.size(), 1u);
    ASSERT_EQ(decoded.nested[0].size(), 1u);
    EXPECT_TRUE(decoded.nested[0][0].is_text());
    const uint32_t status_topic_hash = eudemo::Status::TOPIC_IDL_HASH;
    EXPECT_NE(status_topic_hash, 0u);
}

TEST(IdlEnumUnionGeneratedTest, CppCheckedAccessorsAndEnumDefaults) {
    eudemo::Payload p;
    EXPECT_EQ(p.get_code(), nullptr);
    EXPECT_EQ(p.get_text(), nullptr);
    EXPECT_EQ(p.get_severity(), nullptr);
    EXPECT_EQ(p.tag(), eudemo::Payload::Tag::PAYLOAD_UNSET);
    const eudemo::Payload& cp = p;
    EXPECT_EQ(cp.get_code(), nullptr);
    EXPECT_EQ(cp.get_severity(), nullptr);
    EXPECT_EQ(p.tag(), eudemo::Payload::Tag::PAYLOAD_UNSET);
    p.set_code(7);
    ASSERT_NE(p.get_code(), nullptr);
    EXPECT_EQ((*p.get_code()), 7);
    EXPECT_EQ(p.get_text(), nullptr);
    p.set_severity(eudemo::Severity::SEV_HIGH);
    ASSERT_NE(p.get_severity(), nullptr);
    EXPECT_EQ(static_cast<int>((*p.get_severity())), 9);
    EXPECT_EQ(p.get_code(), nullptr);
    const eudemo::Payload& active = p;
    ASSERT_NE(active.get_severity(), nullptr);
    EXPECT_EQ((*active.get_severity()), eudemo::Severity::SEV_HIGH);

    // 显式激活分支：emplace 默认构造，enum 默认值 0（必须存在 0 值成员）。
    eudemo::Payload emplaced;
    eudemo::Severity& emplaced_severity = emplaced.emplace_severity();
    EXPECT_EQ(static_cast<int>(emplaced_severity), 0);
    EXPECT_TRUE(emplaced.is_severity());
    emplaced_severity = eudemo::Severity::SEV_HIGH;
    EXPECT_EQ(static_cast<int>((*emplaced.get_severity())), 9);
    emplaced.clear();
    EXPECT_EQ(emplaced.get_severity(), nullptr);
    int32_t& emplaced_code = emplaced.emplace_code();
    EXPECT_EQ(emplaced_code, 0);
    EXPECT_TRUE(emplaced.is_code());
    emplaced_code = 11;
    EXPECT_EQ((*emplaced.get_code()), 11);

    eudemo::SeverityBox box;
    EXPECT_EQ(static_cast<int>(box.severity), 0);
    EXPECT_EQ(static_cast<int>(box.holder.severity), 0);
    eudemo::SeverityBox copied(box);
    EXPECT_EQ(static_cast<int>(copied.severity), 0);
}

TEST(IdlEnumUnionGeneratedTest, CGeneratedUnionAndEnumRoundtrip) {
    eudemo_Payload p;
    eudemo_Payload_init(&p);
    EXPECT_EQ(p.tag, 0u);
    EXPECT_EQ(eudemo_Payload_tag_name(&p), std::string("PAYLOAD_UNSET"));

    omni_buffer_t* buf = omni_buffer_create();
    ASSERT_TRUE(buf != NULL);
    EXPECT_EQ(eudemo_Payload_serialize(&p, buf), 1);
    EXPECT_EQ(omni_buffer_write_ok(buf), 1);
    EXPECT_EQ(omni_buffer_size(buf), 1u);
    EXPECT_EQ(omni_buffer_data(buf)[0], 0u);
    eudemo_Payload q;
    eudemo_Payload_init(&q);
    EXPECT_EQ(eudemo_Payload_deserialize(&q, buf), 1);
    EXPECT_EQ(q.tag, 0u);
    omni_buffer_destroy(buf);

    eudemo_Payload_set_text(&p, "c text");
    eudemo_Payload_set_text(&p, p.value.text);
    EXPECT_EQ(eudemo_Payload_is_text(&p), 1);
    EXPECT_EQ(std::string(p.value.text), std::string("c text"));
    EXPECT_EQ(eudemo_Payload_is_text(&p), 1);
    EXPECT_EQ(std::string(p.value.text), std::string("c text"));
    EXPECT_EQ(eudemo_Payload_tag_name(&p), std::string("PAYLOAD_TEXT"));
    buf = omni_buffer_create();
    EXPECT_EQ(eudemo_Payload_serialize(&p, buf), 1);
    EXPECT_EQ(omni_buffer_size(buf), 1u + 4u + 6u);
    EXPECT_EQ(eudemo_Payload_deserialize(&q, buf), 1);
    EXPECT_EQ(eudemo_Payload_is_text(&q), 1);
    EXPECT_EQ(std::string(q.value.text), std::string("c text"));
    omni_buffer_destroy(buf);
    eudemo_Payload_destroy(&q);

    eudemo_SensorData s;
    eudemo_SensorData_init(&s);
    s.sensor_id = 88;
    s.mode = EUDEMO_MODE_ONLINE;
    eudemo_Payload_set_data(&p, &s);
    s.sensor_id = 1;
    EXPECT_EQ(eudemo_Payload_is_data(&p), 1);
    EXPECT_EQ(p.value.data.sensor_id, 88);
    eudemo_Payload_set_data(&p, &p.value.data);
    EXPECT_EQ(eudemo_Payload_is_data(&p), 1);
    EXPECT_EQ(p.value.data.sensor_id, 88);
    buf = omni_buffer_create();
    EXPECT_EQ(eudemo_Payload_serialize(&p, buf), 1);
    eudemo_Payload_init(&q);
    EXPECT_EQ(eudemo_Payload_deserialize(&q, buf), 1);
    EXPECT_EQ(eudemo_Payload_is_data(&q), 1);
    EXPECT_EQ(q.value.data.sensor_id, 88);
    EXPECT_EQ(q.value.data.mode, EUDEMO_MODE_ONLINE);
    omni_buffer_destroy(buf);

    const uint8_t raw_bytes[] = { 1, 2, 3 };
    eudemo_Payload_set_blob(&p, raw_bytes, 3);
    eudemo_Payload_set_blob(&p, p.value.blob.data, p.value.blob.len);
    EXPECT_EQ(eudemo_Payload_is_blob(&p), 1);
    ASSERT_TRUE(p.value.blob.data != NULL);
    EXPECT_EQ(p.value.blob.len, 3u);
    EXPECT_EQ(p.value.blob.data[1], 2u);
    buf = omni_buffer_create();
    EXPECT_EQ(eudemo_Payload_serialize(&p, buf), 1);
    eudemo_Payload_destroy(&q);
    eudemo_Payload_init(&q);
    EXPECT_EQ(eudemo_Payload_deserialize(&q, buf), 1);
    EXPECT_EQ(eudemo_Payload_is_blob(&q), 1);
    EXPECT_EQ(q.value.blob.len, 3u);
    EXPECT_EQ(q.value.blob.data[2], 3u);
    omni_buffer_destroy(buf);

    eudemo_eudemo_Mode_array modes;
    eudemo_eudemo_Mode_array_init(&modes);
    modes.count = 2;
    modes.data = (eudemo_Mode*)omni_malloc(sizeof(eudemo_Mode) * 2u);
    ASSERT_TRUE(modes.data != NULL);
    modes.data[0] = EUDEMO_MODE_ONLINE;
    modes.data[1] = EUDEMO_MODE_FAULT;
    eudemo_Payload_set_modes(&p, &modes);
    EXPECT_EQ(eudemo_Payload_is_modes(&p), 1);
    eudemo_eudemo_Mode_array_destroy(&modes);
    eudemo_Payload_set_modes(&p, &p.value.modes);
    EXPECT_EQ(eudemo_Payload_is_modes(&p), 1);
    ASSERT_TRUE(p.value.modes.data != NULL);
    EXPECT_EQ(p.value.modes.count, 2u);
    EXPECT_EQ(p.value.modes.data[1], EUDEMO_MODE_FAULT);
    buf = omni_buffer_create();
    EXPECT_EQ(eudemo_Payload_serialize(&p, buf), 1);
    eudemo_Payload_destroy(&q);
    eudemo_Payload_init(&q);
    EXPECT_EQ(eudemo_Payload_deserialize(&q, buf), 1);
    EXPECT_EQ(eudemo_Payload_is_modes(&q), 1);
    EXPECT_EQ(q.value.modes.count, 2u);
    EXPECT_EQ(q.value.modes.data[0], EUDEMO_MODE_ONLINE);
    omni_buffer_destroy(buf);

    // 未知 tag 反序列化失败并清空；未知 tag 序列化返回失败。
    eudemo_Payload_destroy(&q);
    eudemo_Payload_init(&q);
    q.tag = 9;
    omni_buffer_t* bad = omni_buffer_create();
    omni_buffer_write_uint8(bad, 9);
    eudemo_Payload target;
    eudemo_Payload_init(&target);
    eudemo_Payload_set_text(&target, "stale");
    EXPECT_EQ(eudemo_Payload_deserialize(&target, bad), 0);
    EXPECT_EQ(target.tag, 0u);
    EXPECT_EQ(eudemo_Payload_serialize(&q, bad), 0);
    eudemo_Payload_destroy(&q);
    eudemo_Payload_destroy(&target);
    omni_buffer_destroy(bad);

    // 外层 union 直接包含嵌套 union 时传播失败；array/struct 内 union 失败至少标记 buffer error
    eudemo_Wrapped wrapped;
    eudemo_Wrapped_init(&wrapped);
    wrapped.tag = EUDEMO_PAYLOADTAG_PAYLOAD_WRAPPED;
    eudemo_Payload_init(&wrapped.value.payload);
    wrapped.value.payload.tag = 9;
    omni_buffer_t* nested_buf = omni_buffer_create();
    EXPECT_EQ(eudemo_Wrapped_serialize(&wrapped, nested_buf), 0);
    EXPECT_EQ(omni_buffer_error(nested_buf), OMNI_ERR_SERIALIZE);
    EXPECT_EQ(omni_buffer_size(nested_buf), 0u);
    omni_buffer_destroy(nested_buf);
    eudemo_Wrapped_destroy(&wrapped);

    eudemo_eudemo_Payload_array bad_array;
    eudemo_eudemo_Payload_array_init(&bad_array);
    bad_array.count = 1;
    bad_array.data = (eudemo_Payload*)omni_malloc(sizeof(eudemo_Payload));
    ASSERT_TRUE(bad_array.data != NULL);
    eudemo_Payload_init(&bad_array.data[0]);
    bad_array.data[0].tag = 9;
    omni_buffer_t* array_buf = omni_buffer_create();
    EXPECT_EQ(eudemo_eudemo_Payload_array_serialize(&bad_array, array_buf), 0);
    EXPECT_EQ(omni_buffer_error(array_buf), OMNI_ERR_SERIALIZE);
    EXPECT_EQ(omni_buffer_size(array_buf), 0u);
    omni_buffer_destroy(array_buf);
    eudemo_eudemo_Payload_array_destroy(&bad_array);

    eudemo_Envelope bad_env;
    eudemo_Envelope_init(&bad_env);
    bad_env.payload.tag = 9;
    omni_buffer_t* env_buf = omni_buffer_create();
    EXPECT_EQ(eudemo_Envelope_serialize(&bad_env, env_buf), 0);
    EXPECT_EQ(omni_buffer_error(env_buf), OMNI_ERR_SERIALIZE);
    EXPECT_EQ(omni_buffer_size(env_buf), 0u);
    omni_buffer_destroy(env_buf);

    // 序列化失败回滚到调用前写游标，不破坏已有前缀。
    omni_buffer_t* rollback_buf = omni_buffer_create();
    omni_buffer_write_uint8(rollback_buf, 0xAA);
    EXPECT_EQ(eudemo_Envelope_serialize(&bad_env, rollback_buf), 0);
    EXPECT_EQ(omni_buffer_size(rollback_buf), 1u);
    EXPECT_EQ(omni_buffer_data(rollback_buf)[0], 0xAA);
    omni_buffer_destroy(rollback_buf);
    eudemo_Envelope_destroy(&bad_env);

    omni_buffer_t* pos_buf = omni_buffer_create();
    omni_buffer_write_uint8(pos_buf, 1);
    omni_buffer_write_uint8(pos_buf, 2);
    EXPECT_EQ(omni_buffer_write_position(pos_buf), 2u);
    omni_buffer_set_write_position(pos_buf, 1);
    EXPECT_EQ(omni_buffer_size(pos_buf), 1u);
    omni_buffer_write_uint8(pos_buf, 3);
    EXPECT_EQ(omni_buffer_size(pos_buf), 2u);
    EXPECT_EQ(omni_buffer_data(pos_buf)[1], 3u);
    omni_buffer_destroy(pos_buf);

    // struct 分支的深拷贝必须检查内嵌 union 标记的 buffer error，不能从
    // 失败序列化的残余字节解出“成功”的新值并覆盖旧分支。
    eudemo_Box box;
    eudemo_Box_init(&box);
    eudemo_Box_set_code(&box, 77);
    eudemo_Envelope good_env;
    eudemo_Envelope_init(&good_env);
    good_env.mode = EUDEMO_MODE_ONLINE;
    good_env.payload.tag = EUDEMO_PAYLOADTAG_PAYLOAD_CODE;
    good_env.payload.value.code = 42;
    eudemo_Box_set_envelope(&box, &good_env);
    EXPECT_EQ(eudemo_Box_is_envelope(&box), 1);
    EXPECT_EQ(box.value.envelope.payload.value.code, 42);
    eudemo_Box_set_code(&box, 77);
    eudemo_Envelope_init(&bad_env);
    bad_env.mode = EUDEMO_MODE_FAULT;
    bad_env.payload.tag = 9;
    eudemo_Box_set_envelope(&box, &bad_env);
    EXPECT_EQ(eudemo_Box_is_code(&box), 1);
    EXPECT_EQ(box.value.code, 77);
    eudemo_Metric metric;
    eudemo_Metric_init(&metric);
    metric.mode = EUDEMO_MODE_ONLINE;
    eudemo_Box_set_metric(&box, &metric);
    EXPECT_EQ(eudemo_Box_is_metric(&box), 1);
    EXPECT_EQ(box.value.metric.mode, EUDEMO_MODE_ONLINE);
    eudemo_Metric_destroy(&metric);
    eudemo_Box_destroy(&box);
    eudemo_Envelope_destroy(&good_env);
    eudemo_Envelope_destroy(&bad_env);

    eudemo_Payload mode_branch;
    eudemo_Payload_init(&mode_branch);
    eudemo_Payload_set_mode(&mode_branch, EUDEMO_MODE_FAULT);
    EXPECT_EQ(eudemo_Payload_is_mode(&mode_branch), 1);
    EXPECT_EQ(mode_branch.value.mode, EUDEMO_MODE_FAULT);
    eudemo_Payload_destroy(&mode_branch);

    // 生成的 _copy 深拷贝 string/struct/嵌套 union/array，自拷贝与 NULL 源行为明确。
    eudemo_Payload copy_src;
    eudemo_Payload copy_dst;
    eudemo_Payload_init(&copy_src);
    eudemo_Payload_init(&copy_dst);
    eudemo_Payload_set_text(&copy_src, "copy text");
    EXPECT_EQ(eudemo_Payload_copy(&copy_dst, &copy_src), 1);
    EXPECT_EQ(eudemo_Payload_is_text(&copy_dst), 1);
    EXPECT_STREQ(copy_dst.value.text, "copy text");
    EXPECT_NE(copy_src.value.text, copy_dst.value.text);
    eudemo_Payload_set_text(&copy_src, "changed");
    EXPECT_STREQ(copy_dst.value.text, "copy text");
    EXPECT_EQ(eudemo_Payload_copy(&copy_dst, &copy_dst), 1);
    EXPECT_STREQ(copy_dst.value.text, "copy text");
    EXPECT_EQ(eudemo_Payload_copy(NULL, &copy_src), 0);
    EXPECT_EQ(eudemo_Payload_copy(&copy_dst, NULL), 0);
    EXPECT_STREQ(copy_dst.value.text, "copy text");

    eudemo_SensorData copy_sensor;
    eudemo_SensorData_init(&copy_sensor);
    copy_sensor.sensor_id = 44;
    copy_sensor.mode = EUDEMO_MODE_ONLINE;
    copy_sensor.label = omni_strdup("deep label");
    eudemo_Payload_set_data(&copy_src, &copy_sensor);
    eudemo_SensorData_destroy(&copy_sensor);
    EXPECT_EQ(eudemo_Payload_copy(&copy_dst, &copy_src), 1);
    EXPECT_EQ(eudemo_Payload_is_data(&copy_dst), 1);
    EXPECT_EQ(copy_dst.value.data.sensor_id, 44);
    EXPECT_EQ(copy_dst.value.data.mode, EUDEMO_MODE_ONLINE);
    EXPECT_STREQ(copy_dst.value.data.label, "deep label");
    EXPECT_NE(copy_src.value.data.label, copy_dst.value.data.label);

    eudemo_eudemo_Mode_array copy_modes;
    eudemo_eudemo_Mode_array_init(&copy_modes);
    copy_modes.count = 2;
    copy_modes.data = (eudemo_Mode*)omni_malloc(sizeof(eudemo_Mode) * 2u);
    ASSERT_TRUE(copy_modes.data != NULL);
    copy_modes.data[0] = EUDEMO_MODE_OFFLINE;
    copy_modes.data[1] = EUDEMO_MODE_FAULT;
    eudemo_Payload_set_modes(&copy_src, &copy_modes);
    eudemo_eudemo_Mode_array_destroy(&copy_modes);
    EXPECT_EQ(eudemo_Payload_copy(&copy_dst, &copy_src), 1);
    EXPECT_EQ(eudemo_Payload_is_modes(&copy_dst), 1);
    ASSERT_EQ(copy_dst.value.modes.count, 2u);
    EXPECT_NE(copy_src.value.modes.data, copy_dst.value.modes.data);
    EXPECT_EQ(copy_dst.value.modes.data[1], EUDEMO_MODE_FAULT);

    eudemo_Wrapped copy_wrapped_src;
    eudemo_Wrapped copy_wrapped_dst;
    eudemo_Wrapped_init(&copy_wrapped_src);
    eudemo_Wrapped_init(&copy_wrapped_dst);
    eudemo_Payload_set_text(&copy_src, "nested text");
    eudemo_Wrapped_set_payload(&copy_wrapped_src, &copy_src);
    EXPECT_EQ(eudemo_Wrapped_copy(&copy_wrapped_dst, &copy_wrapped_src), 1);
    EXPECT_EQ(eudemo_Wrapped_is_payload(&copy_wrapped_dst), 1);
    EXPECT_EQ(eudemo_Payload_is_text(&copy_wrapped_dst.value.payload), 1);
    EXPECT_STREQ(copy_wrapped_dst.value.payload.value.text, "nested text");
    EXPECT_NE(copy_wrapped_src.value.payload.value.text,
              copy_wrapped_dst.value.payload.value.text);
    eudemo_Wrapped_destroy(&copy_wrapped_dst);
    eudemo_Wrapped_destroy(&copy_wrapped_src);
    eudemo_Payload_destroy(&copy_dst);
    eudemo_Payload_destroy(&copy_src);

    // C 侧枚举默认值与 memset 一致为 0。
    eudemo_SeverityBox severity_box;
    eudemo_SeverityBox_init(&severity_box);
    EXPECT_EQ(static_cast<int>(severity_box.severity), 0);
    EXPECT_EQ(static_cast<int>(severity_box.holder.severity), 0);
    eudemo_SeverityBox_destroy(&severity_box);

    // 纯标量/enum 嵌套 struct 分支的 _copy 退化为普通结构体赋值，自别名安全。
    eudemo_PlainData plain;
    eudemo_PlainData_init(&plain);
    plain.value = 321;
    plain.mode = EUDEMO_MODE_ONLINE;
    eudemo_Payload_set_plain(&p, &plain);
    plain.value = 0;
    EXPECT_EQ(eudemo_Payload_is_plain(&p), 1);
    EXPECT_EQ(p.value.plain.value, 321);
    EXPECT_EQ(p.value.plain.mode, EUDEMO_MODE_ONLINE);
    eudemo_Payload_set_plain(&p, &p.value.plain);
    EXPECT_EQ(p.value.plain.value, 321);
    EXPECT_EQ(p.value.plain.mode, EUDEMO_MODE_ONLINE);
    eudemo_PlainData_destroy(&plain);

    // enum 作为结构体字段，未知数值同样按底层宽度保留
    omni_buffer_t* enum_raw = omni_buffer_create();
    omni_buffer_write_uint8(enum_raw, 200);
    eudemo_ModeHolder s2;
    eudemo_ModeHolder_init(&s2);
    EXPECT_EQ(eudemo_ModeHolder_deserialize(&s2, enum_raw), 1);
    EXPECT_EQ(s2.mode, 200);
    omni_buffer_t* enum_out = omni_buffer_create();
    EXPECT_EQ(eudemo_ModeHolder_serialize(&s2, enum_out), 1);
    EXPECT_EQ(omni_buffer_size(enum_out), 1u);
    EXPECT_EQ(omni_buffer_data(enum_out)[0], 200u);
    eudemo_ModeHolder_destroy(&s2);
    omni_buffer_destroy(enum_raw);
    omni_buffer_destroy(enum_out);

    eudemo_Payload_destroy(&p);
    eudemo_Payload_destroy(&q);
}
