#include "simple_json.h"
#include "type_codec.h"
#include "type_resolver.h"
#include "lexer.h"
#include "parser.h"
#include "semantic_validator.h"

#include <omnibinder/buffer.h>

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace omnic;

// 本 target 由 CMake 的 if(NOT WIN32) 守卫，仅在非 Windows 构建。
// 临时目录统一登记，进程退出时整树清理，避免 /tmp 残留。
static std::vector<std::string> g_temp_dirs;

static void removeTree(const std::string& path) {
    DIR* d = ::opendir(path.c_str());
    if (d) {
        struct dirent* ent;
        while ((ent = ::readdir(d)) != NULL) {
            std::string name = ent->d_name;
            if (name == "." || name == "..") continue;
            std::string child = path + "/" + name;
            struct stat st;
            if (::lstat(child.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) {
                removeTree(child);
            } else {
                ::unlink(child.c_str());
            }
        }
        ::closedir(d);
    }
    ::rmdir(path.c_str());
}

static void cleanupTempDirs() {
    for (size_t i = 0; i < g_temp_dirs.size(); ++i) {
        removeTree(g_temp_dirs[i]);
    }
    g_temp_dirs.clear();
}

static std::string makeTempDir() {
    char dir_template[] = "/tmp/omnibinder_tmp_XXXXXX";
    char* dir_path = mkdtemp(dir_template);
    assert(dir_path != NULL);
    g_temp_dirs.push_back(dir_path);
    return std::string(dir_path);
}

#define TEST(name) printf("  TEST %-42s ", #name); fflush(stdout)
#define PASS() printf("PASS\n"); fflush(stdout)

static std::string writeTempFile(const std::string& prefix, const std::string& suffix,
                                 const std::string& contents) {
    std::string dir_path = makeTempDir();

    std::string file_path = dir_path + "/" + prefix + suffix;
    std::ofstream out(file_path.c_str());
    out << contents;
    out.close();
    return file_path;
}

static ParseContext parseFile(const std::string& file_path, AstFile& ast) {
    std::ifstream in(file_path.c_str());
    assert(in.good());
    std::string source((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    Lexer lexer(source);
    ParseContext ctx;
    Parser parser(lexer, ctx, file_path);
    if (!parser.parse(ast)) {
        abort();
    }
    assert(!parser.hasError());
    return ctx;
}

static void appendTruncatedBuffers(const std::vector<uint8_t>& full,
                                   std::vector< std::vector<uint8_t> >& out) {
    for (size_t i = 0; i < full.size(); ++i) {
        out.push_back(std::vector<uint8_t>(full.begin(), full.begin() + i));
    }
}

int main() {
    atexit(cleanupTempDirs);
    printf("=== omni-cli TypeCodec Tests ===\n\n");

    TEST(nested_same_package_struct_roundtrip);
    {
        const std::string idl =
            "package demo;\n"
            "struct Child {\n"
            "    int32 value;\n"
            "}\n"
            "struct Parent {\n"
            "    Child child;\n"
            "    string label;\n"
            "}\n";

        std::string file_path = writeTempFile("omnibinder_demo_", ".bidl", idl);
        AstFile ast;
        ParseContext ctx = parseFile(file_path, ast);
        assert(ctx.loaded_packages.count("demo") == 1);

        omnic::TypeRef parentType;
        parentType.primitive = omnic::TYPE_CUSTOM;
        parentType.custom_name = "Parent";

        simple_json::Value json;
        json.setObject();
        simple_json::Value child;
        child.setObject();
        child.set("value", simple_json::Value(42.0));
        json.set("child", child);
        json.set("label", simple_json::Value(std::string("nested-ok")));

        type_codec::TypeCodec codec(ctx);
        omnibinder::Buffer buf;
        assert(codec.encodeToBuffer(json, parentType, "demo", buf));

        omnibinder::Buffer decodeBuf(buf.data(), buf.size());
        simple_json::Value decoded;
        assert(codec.decodeFromBuffer(decodeBuf, parentType, "demo", decoded));
        assert(decoded.isObject());
        assert(decoded.get("label").asString() == "nested-ok");
        assert(decoded.get("child").isObject());
        assert(decoded.get("child").get("value").asInt64() == 42);

        unlink(file_path.c_str());
        PASS();
    }

    TEST(topic_payload_decode_roundtrip);
    {
        const std::string idl =
            "package demo;\n"
            "struct Payload {\n"
            "    int32 id;\n"
            "    string label;\n"
            "}\n"
            "topic SensorUpdate {\n"
            "    int32 id;\n"
            "    string label;\n"
            "}\n";

        std::string file_path = writeTempFile("omnibinder_topic_", ".bidl", idl);
        AstFile ast;
        ParseContext ctx = parseFile(file_path, ast);
        assert(ast.topics.size() == 1);
        assert(ast.topics[0].name == "SensorUpdate");

        omnic::TypeRef payload_type;
        payload_type.primitive = omnic::TYPE_CUSTOM;
        payload_type.custom_name = "Payload";

        simple_json::Value input;
        input.setObject();
        input.set("id", simple_json::Value(7.0));
        input.set("label", simple_json::Value(std::string("topic-json")));

        type_codec::TypeCodec codec(ctx);
        omnibinder::Buffer encoded;
        assert(codec.encodeToBuffer(input, payload_type, "demo", encoded));

        omnibinder::Buffer decode_buf(encoded.data(), encoded.size());
        simple_json::Value decoded;
        assert(codec.decodeTopicFromBuffer(decode_buf, ast.topics[0], "demo", decoded));
        assert(decoded.get("id").asInt64() == 7);
        assert(decoded.get("label").asString() == "topic-json");

        unlink(file_path.c_str());
        PASS();
    }

    TEST(cross_package_struct_roundtrip);
    {
        const std::string common =
            "package common;\n"
            "struct Point {\n"
            "    int32 x;\n"
            "    int32 y;\n"
            "}\n";
        const std::string main =
            "package demo;\n"
            "import \"common_types.bidl\";\n"
            "struct Shape {\n"
            "    common.Point center;\n"
            "    string name;\n"
            "}\n";

        std::string dir = makeTempDir();
        std::string common_path = dir + "/common_types.bidl";
        std::string main_path = dir + "/shape.bidl";

        {
            std::ofstream out(common_path.c_str());
            out << common;
        }
        {
            std::ofstream out(main_path.c_str());
            out << main;
        }

        AstFile ast;
        ParseContext ctx = parseFile(main_path, ast);
        assert(ctx.loaded_packages.count("demo") == 1);
        assert(ctx.loaded_packages.count("common") == 1);

        omnic::TypeRef shapeType;
        shapeType.primitive = omnic::TYPE_CUSTOM;
        shapeType.custom_name = "Shape";

        simple_json::Value json;
        json.setObject();
        simple_json::Value center;
        center.setObject();
        center.set("x", simple_json::Value(7.0));
        center.set("y", simple_json::Value(9.0));
        json.set("center", center);
        json.set("name", simple_json::Value(std::string("origin-shifted")));

        type_codec::TypeCodec codec(ctx);
        omnibinder::Buffer buf;
        assert(codec.encodeToBuffer(json, shapeType, "demo", buf));

        omnibinder::Buffer decodeBuf(buf.data(), buf.size());
        simple_json::Value decoded;
        assert(codec.decodeFromBuffer(decodeBuf, shapeType, "demo", decoded));
        assert(decoded.get("name").asString() == "origin-shifted");
        assert(decoded.get("center").get("x").asInt64() == 7);
        assert(decoded.get("center").get("y").asInt64() == 9);

        unlink(common_path.c_str());
        unlink(main_path.c_str());
        rmdir(dir.c_str());
        PASS();
    }

    TEST(type_resolver_primitives_and_cross_package);
    {
        const std::string common =
            "package common;\n"
            "struct StatusResponse {\n"
            "    int32 code;\n"
            "    string message;\n"
            "}\n";
        const std::string main =
            "package demo;\n"
            "import \"common_types.bidl\";\n"
            "struct Wrapper {\n"
            "    common.StatusResponse status;\n"
            "}\n";

        std::string dir = makeTempDir();
        std::string common_path = dir + "/common_types.bidl";
        std::string main_path = dir + "/wrapper.bidl";

        {
            std::ofstream out(common_path.c_str());
            out << common;
        }
        {
            std::ofstream out(main_path.c_str());
            out << main;
        }

        AstFile ast;
        ParseContext ctx = parseFile(main_path, ast);

        omnic::TypeRef type_ref;
        assert(omni_cli::fillPrimitiveTypeRef("std::string", type_ref));
        assert(type_ref.primitive == omnic::TYPE_STRING);

        assert(omni_cli::fillPrimitiveTypeRef("std::vector<uint8_t>", type_ref));
        assert(type_ref.primitive == omnic::TYPE_BYTES);

        assert(omni_cli::fillPrimitiveTypeRef("int32_t", type_ref));
        assert(type_ref.primitive == omnic::TYPE_INT32);

        assert(omni_cli::findTypeRef(&ctx, "common::StatusResponse", "demo", type_ref));
        assert(type_ref.primitive == omnic::TYPE_CUSTOM);
        assert(type_ref.package_name == "common");
        assert(type_ref.custom_name == "StatusResponse");

        assert(omni_cli::findTypeRef(&ctx, "Wrapper", "demo", type_ref));
        assert(type_ref.primitive == omnic::TYPE_CUSTOM);
        assert(type_ref.package_name.empty());
        assert(type_ref.custom_name == "Wrapper");

        assert(!omni_cli::findTypeRef(&ctx, "common::Missing", "demo", type_ref));

        unlink(common_path.c_str());
        unlink(main_path.c_str());
        rmdir(dir.c_str());
        PASS();
    }

    TEST(type_codec_scalar_cli_friendly_values);
    {
        omnic::TypeRef intType;
        assert(omni_cli::fillPrimitiveTypeRef("int32_t", intType));
        assert(omni_cli::isScalarCliType(intType));

        omnic::TypeRef stringType;
        assert(omni_cli::fillPrimitiveTypeRef("std::string", stringType));
        assert(omni_cli::isScalarCliType(stringType));

        omnic::TypeRef bytesType;
        assert(omni_cli::fillPrimitiveTypeRef("std::vector<uint8_t>", bytesType));
        assert(!omni_cli::isScalarCliType(bytesType));

        omnic::TypeRef structType;
        structType.primitive = omnic::TYPE_CUSTOM;
        structType.custom_name = "Wrapper";
        assert(!omni_cli::isScalarCliType(structType));

        assert(std::string(omni_cli::primitiveTypeName(omnic::TYPE_INT32)) == "int32");
        assert(std::string(omni_cli::primitiveTypeName(omnic::TYPE_STRING)) == "string");
        assert(std::string(omni_cli::primitiveTypeName(omnic::TYPE_BYTES)) == "bytes");

        simple_json::Value scalar;
        assert(omni_cli::parseScalarCliValue("123", intType, scalar));
        assert(scalar.isNumber());
        assert(scalar.asInt64() == 123);

        assert(omni_cli::parseScalarCliValue("hello", stringType, scalar));
        assert(scalar.isString());
        assert(scalar.asString() == "hello");

        assert(!omni_cli::parseScalarCliValue("ff", bytesType, scalar));
        assert(!omni_cli::parseScalarCliValue("123", structType, scalar));
        PASS();
    }

    TEST(type_codec_rejects_object_for_scalar);
    {
        omnic::TypeRef intType;
        assert(omni_cli::fillPrimitiveTypeRef("int32_t", intType));

        simple_json::Value badJson;
        badJson.setObject();
        badJson.set("in", simple_json::Value(32.0));

        ParseContext ctx;
        type_codec::TypeCodec codec(ctx);
        omnibinder::Buffer buf;
        assert(!codec.encodeToBuffer(badJson, intType, "demo", buf));
        PASS();
    }

    TEST(type_codec_decode_rejects_truncated_buffers_for_all_supported_type_classes);
    {
        const std::string common =
            "package common;\n"
            "struct External {\n"
            "    int32 code;\n"
            "    string note;\n"
            "}\n";
        const std::string main =
            "package demo;\n"
            "import \"common_types.bidl\";\n"
            "struct Inner {\n"
            "    int32 value;\n"
            "}\n"
            "struct Wrapper {\n"
            "    bool flag;\n"
            "    int8 i8;\n"
            "    uint8 u8;\n"
            "    int16 i16;\n"
            "    uint16 u16;\n"
            "    int32 i32;\n"
            "    uint32 u32;\n"
            "    int64 i64;\n"
            "    uint64 u64;\n"
            "    float32 f32;\n"
            "    float64 f64;\n"
            "    string name;\n"
            "    Inner inner;\n"
            "    array<int32> ids;\n"
            "    array<string> names;\n"
            "    array<Inner> inners;\n"
            "    array<array<int32>> matrix;\n"
            "    common.External ext;\n"
            "}\n";

        char dir_template[] = "/tmp/omnibinder_codec_matrix_XXXXXX";
        char* dir_path = mkdtemp(dir_template);
        assert(dir_path != NULL);
        std::string dir(dir_path);
        std::string common_path = dir + "/common_types.bidl";
        std::string main_path = dir + "/matrix.bidl";
        {
            std::ofstream out(common_path.c_str());
            out << common;
        }
        {
            std::ofstream out(main_path.c_str());
            out << main;
        }

        AstFile ast;
        ParseContext ctx = parseFile(main_path, ast);
        type_codec::TypeCodec codec(ctx);

        auto runTruncationCase = [&codec](const omnic::TypeRef& type,
                                          const std::string& package,
                                          const simple_json::Value& value) {
            omnibinder::Buffer full;
            if (!codec.encodeToBuffer(value, type, package, full)) {
                abort();
            }
            std::vector<uint8_t> bytes(full.data(), full.data() + full.size());
            std::vector< std::vector<uint8_t> > truncated;
            appendTruncatedBuffers(bytes, truncated);
            for (size_t j = 0; j < truncated.size(); ++j) {
                omnibinder::Buffer decode_buf(truncated[j].data(), truncated[j].size());
                simple_json::Value decoded;
                if (codec.decodeFromBuffer(decode_buf, type, package, decoded)) {
                    abort();
                }
            }
        };

        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_BOOL;
            runTruncationCase(type, "demo", simple_json::Value(true));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_INT8;
            runTruncationCase(type, "demo", simple_json::Value(-8.0));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_UINT8;
            runTruncationCase(type, "demo", simple_json::Value(8.0));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_INT16;
            runTruncationCase(type, "demo", simple_json::Value(-16.0));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_UINT16;
            runTruncationCase(type, "demo", simple_json::Value(16.0));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_INT32;
            runTruncationCase(type, "demo", simple_json::Value(-32.0));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_UINT32;
            runTruncationCase(type, "demo", simple_json::Value(32.0));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_INT64;
            runTruncationCase(type, "demo", simple_json::Value(-64.0));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_UINT64;
            runTruncationCase(type, "demo", simple_json::Value(64.0));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_FLOAT32;
            runTruncationCase(type, "demo", simple_json::Value(3.25));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_FLOAT64;
            runTruncationCase(type, "demo", simple_json::Value(6.5));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_STRING;
            runTruncationCase(type, "demo", simple_json::Value(std::string("hello")));
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_CUSTOM;
            type.custom_name = "Inner";
            simple_json::Value value;
            value.setObject();
            value.set("value", simple_json::Value(7.0));
            runTruncationCase(type, "demo", value);
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_CUSTOM;
            type.package_name = "common";
            type.custom_name = "External";
            simple_json::Value value;
            value.setObject();
            value.set("code", simple_json::Value(5.0));
            value.set("note", simple_json::Value(std::string("ext")));
            runTruncationCase(type, "demo", value);
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_ARRAY;
            type.element_type = new omnic::TypeRef();
            type.element_type->primitive = omnic::TYPE_INT32;
            simple_json::Value value;
            value.setArray();
            value.push(simple_json::Value(1.0));
            value.push(simple_json::Value(2.0));
            runTruncationCase(type, "demo", value);
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_ARRAY;
            type.element_type = new omnic::TypeRef();
            type.element_type->primitive = omnic::TYPE_STRING;
            simple_json::Value value;
            value.setArray();
            value.push(simple_json::Value(std::string("a")));
            value.push(simple_json::Value(std::string("b")));
            runTruncationCase(type, "demo", value);
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_ARRAY;
            type.element_type = new omnic::TypeRef();
            type.element_type->primitive = omnic::TYPE_CUSTOM;
            type.element_type->custom_name = "Inner";
            simple_json::Value value;
            value.setArray();
            simple_json::Value item;
            item.setObject();
            item.set("value", simple_json::Value(9.0));
            value.push(item);
            runTruncationCase(type, "demo", value);
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_ARRAY;
            type.element_type = new omnic::TypeRef();
            type.element_type->primitive = omnic::TYPE_ARRAY;
            type.element_type->element_type = new omnic::TypeRef();
            type.element_type->element_type->primitive = omnic::TYPE_INT32;
            simple_json::Value value;
            value.setArray();
            simple_json::Value row;
            row.setArray();
            row.push(simple_json::Value(1.0));
            row.push(simple_json::Value(2.0));
            value.push(row);
            runTruncationCase(type, "demo", value);
        }
        {
            omnic::TypeRef type;
            type.primitive = omnic::TYPE_CUSTOM;
            type.custom_name = "Wrapper";
            simple_json::Value value;
            value.setObject();
            value.set("flag", simple_json::Value(true));
            value.set("i8", simple_json::Value(-8.0));
            value.set("u8", simple_json::Value(8.0));
            value.set("i16", simple_json::Value(-16.0));
            value.set("u16", simple_json::Value(16.0));
            value.set("i32", simple_json::Value(-32.0));
            value.set("u32", simple_json::Value(32.0));
            value.set("i64", simple_json::Value(-64.0));
            value.set("u64", simple_json::Value(64.0));
            value.set("f32", simple_json::Value(3.25));
            value.set("f64", simple_json::Value(6.5));
            value.set("name", simple_json::Value(std::string("wrapper")));
            {
                simple_json::Value inner;
                inner.setObject();
                inner.set("value", simple_json::Value(11.0));
                value.set("inner", inner);
            }
            {
                simple_json::Value ids;
                ids.setArray();
                ids.push(simple_json::Value(1.0));
                ids.push(simple_json::Value(2.0));
                value.set("ids", ids);
            }
            {
                simple_json::Value names;
                names.setArray();
                names.push(simple_json::Value(std::string("x")));
                names.push(simple_json::Value(std::string("y")));
                value.set("names", names);
            }
            {
                simple_json::Value inners;
                inners.setArray();
                simple_json::Value item;
                item.setObject();
                item.set("value", simple_json::Value(12.0));
                inners.push(item);
                value.set("inners", inners);
            }
            {
                simple_json::Value matrix;
                matrix.setArray();
                simple_json::Value row;
                row.setArray();
                row.push(simple_json::Value(3.0));
                row.push(simple_json::Value(4.0));
                matrix.push(row);
                value.set("matrix", matrix);
            }
            {
                simple_json::Value ext;
                ext.setObject();
                ext.set("code", simple_json::Value(21.0));
                ext.set("note", simple_json::Value(std::string("note")));
                value.set("ext", ext);
            }
            runTruncationCase(type, "demo", value);
        }

        unlink(common_path.c_str());
        unlink(main_path.c_str());
        rmdir(dir.c_str());
        PASS();
    }

    TEST(enum_json_name_integer_unknown_roundtrip);
    {
        const std::string idl =
            "package demo;\n"
            "enum Mode : uint8 {\n"
            "    OFFLINE = 0,\n"
            "    ONLINE,\n"
            "    FAULT = 5,\n"
            "}\n"
            "enum Other : int16 { NEG = -2, ZERO = 0 }\n"
            "struct Packet { Mode mode; Other other; }\n"
            "topic Event { Mode mode; }\n";
        std::string file_path = writeTempFile("omnibinder_enum_", ".bidl", idl);
        AstFile ast;
        ParseContext ctx = parseFile(file_path, ast);
        std::string error;
        assert(validateSemantics(ast, ctx, error));

        TypeRef modeType;
        assert(omni_cli::findTypeRef(&ctx, "Mode", "demo", modeType));
        assert(modeType.primitive == TYPE_CUSTOM);
        assert(modeType.custom_kind == CUSTOM_ENUM);
        assert(modeType.enum_underlying == TYPE_UINT8);
        TypeRef otherType;
        assert(omni_cli::findTypeRef(&ctx, "Other", "demo", otherType));
        assert(otherType.custom_kind == CUSTOM_ENUM);
        assert(otherType.enum_underlying == TYPE_INT16);

        type_codec::TypeCodec codec(ctx);
        omnibinder::Buffer buf;
        simple_json::Value namedInput(std::string("ONLINE"));
        assert(codec.encodeToBuffer(namedInput, modeType, "demo", buf));
        assert(buf.size() == 1 && buf.data()[0] == 1);
        simple_json::Value decoded;
        omnibinder::Buffer in(buf.data(), buf.size());
        assert(codec.decodeFromBuffer(in, modeType, "demo", decoded));
        assert(decoded.isString() && decoded.asString() == "ONLINE");

        buf.clear();
        simple_json::Value numericInput(static_cast<int64_t>(5));
        assert(codec.encodeToBuffer(numericInput, modeType, "demo", buf));
        assert(buf.size() == 1 && buf.data()[0] == 5);
        decoded = simple_json::Value();
        in = omnibinder::Buffer(buf.data(), buf.size());
        assert(codec.decodeFromBuffer(in, modeType, "demo", decoded));
        assert(decoded.isString() && decoded.asString() == "FAULT");

        buf.clear();
        simple_json::Value unknownInput(static_cast<int64_t>(200));
        assert(codec.encodeToBuffer(unknownInput, modeType, "demo", buf));
        assert(buf.size() == 1 && buf.data()[0] == 200);
        decoded = simple_json::Value();
        in = omnibinder::Buffer(buf.data(), buf.size());
        assert(codec.decodeFromBuffer(in, modeType, "demo", decoded));
        assert(decoded.isNumber() && decoded.asInt64() == 200);
        omnibinder::Buffer reencoded;
        assert(codec.encodeToBuffer(decoded, modeType, "demo", reencoded));
        assert(reencoded.size() == 1 && reencoded.data()[0] == 200);

        buf.clear();
        simple_json::Value badName(std::string("NOPE"));
        assert(!codec.encodeToBuffer(badName, modeType, "demo", buf));
        buf.clear();
        simple_json::Value outOfRange(static_cast<int64_t>(256));
        assert(!codec.encodeToBuffer(outOfRange, modeType, "demo", buf));

        TypeRef packetType;
        assert(omni_cli::findTypeRef(&ctx, "Packet", "demo", packetType));
        simple_json::Value packet;
        packet.setObject();
        packet.set("mode", simple_json::Value(std::string("FAULT")));
        packet.set("other", simple_json::Value(static_cast<int64_t>(-2)));
        buf.clear();
        assert(codec.encodeToBuffer(packet, packetType, "demo", buf));
        simple_json::Value packetOut;
        in = omnibinder::Buffer(buf.data(), buf.size());
        assert(codec.decodeFromBuffer(in, packetType, "demo", packetOut));
        assert(packetOut.get("mode").isString());
        assert(packetOut.get("mode").asString() == "FAULT");
        assert(packetOut.get("other").asString() == "NEG");
        unlink(file_path.c_str());
        PASS();
    }

    TEST(union_json_single_key_and_unset_roundtrip);
    {
        const std::string idl =
            "package demo;\n"
            "enum PayloadTag : uint8 {\n"
            "    PAYLOAD_UNSET = 0,\n"
            "    PAYLOAD_CODE = 1,\n"
            "    PAYLOAD_TEXT = 2,\n"
            "    PAYLOAD_DATA = 3,\n"
            "}\n"
            "struct SensorData { int32 id; }\n"
            "union Payload : PayloadTag {\n"
            "    int32 code = PAYLOAD_CODE;\n"
            "    string text = PAYLOAD_TEXT;\n"
            "    SensorData data = PAYLOAD_DATA;\n"
            "}\n"
            "struct Holder { Payload payload; array<Payload> list; array<PayloadTag> tags; }\n";
        std::string file_path = writeTempFile("omnibinder_union_", ".bidl", idl);
        AstFile ast;
        ParseContext ctx = parseFile(file_path, ast);
        std::string error;
        assert(validateSemantics(ast, ctx, error));

        TypeRef payloadType;
        assert(omni_cli::findTypeRef(&ctx, "Payload", "demo", payloadType));
        assert(payloadType.primitive == TYPE_CUSTOM);
        assert(payloadType.custom_kind == CUSTOM_UNION);
        type_codec::TypeCodec codec(ctx);
        omnibinder::Buffer buf;

        simple_json::Value unset;
        unset.setObject();
        assert(codec.encodeToBuffer(unset, payloadType, "demo", buf));
        assert(buf.size() == 1 && buf.data()[0] == 0);
        simple_json::Value decoded;
        omnibinder::Buffer in(buf.data(), buf.size());
        assert(codec.decodeFromBuffer(in, payloadType, "demo", decoded));
        assert(decoded.isObject() && decoded.getObject().size() == 0);

        simple_json::Value code;
        code.setObject();
        code.set("code", simple_json::Value(static_cast<int64_t>(42)));
        buf.clear();
        assert(codec.encodeToBuffer(code, payloadType, "demo", buf));
        assert(buf.size() == 5 && buf.data()[0] == 1);
        decoded = simple_json::Value();
        in = omnibinder::Buffer(buf.data(), buf.size());
        assert(codec.decodeFromBuffer(in, payloadType, "demo", decoded));
        assert(decoded.isObject() && decoded.getObject().size() == 1);
        assert(decoded.get("code").asInt64() == 42);
        omnibinder::Buffer reencoded;
        assert(codec.encodeToBuffer(decoded, payloadType, "demo", reencoded));
        assert(reencoded.size() == buf.size() && reencoded.data()[0] == 1);

        simple_json::Value text;
        text.setObject();
        text.set("text", simple_json::Value(std::string("hello")));
        buf.clear();
        assert(codec.encodeToBuffer(text, payloadType, "demo", buf));
        decoded = simple_json::Value();
        in = omnibinder::Buffer(buf.data(), buf.size());
        assert(codec.decodeFromBuffer(in, payloadType, "demo", decoded));
        assert(decoded.get("text").asString() == "hello");

        simple_json::Value data;
        data.setObject();
        simple_json::Value sensor;
        sensor.setObject();
        sensor.set("id", simple_json::Value(static_cast<int64_t>(7)));
        data.set("data", sensor);
        buf.clear();
        assert(codec.encodeToBuffer(data, payloadType, "demo", buf));
        decoded = simple_json::Value();
        in = omnibinder::Buffer(buf.data(), buf.size());
        assert(codec.decodeFromBuffer(in, payloadType, "demo", decoded));
        assert(decoded.get("data").get("id").asInt64() == 7);

        simple_json::Value multi;
        multi.setObject();
        multi.set("code", simple_json::Value(static_cast<int64_t>(1)));
        multi.set("text", simple_json::Value(std::string("x")));
        buf.clear();
        assert(!codec.encodeToBuffer(multi, payloadType, "demo", buf));
        simple_json::Value unknown;
        unknown.setObject();
        unknown.set("missing", simple_json::Value(static_cast<int64_t>(1)));
        buf.clear();
        assert(!codec.encodeToBuffer(unknown, payloadType, "demo", buf));
        simple_json::Value wrongType;
        wrongType.setObject();
        wrongType.set("code", simple_json::Value(std::string("not-int")));
        buf.clear();
        assert(!codec.encodeToBuffer(wrongType, payloadType, "demo", buf));
        buf.clear();
        assert(!codec.encodeToBuffer(simple_json::Value(static_cast<int64_t>(3)),
                                     payloadType, "demo", buf));

        omnibinder::Buffer rawUnknown;
        rawUnknown.writeUint8(9);
        decoded = simple_json::Value();
        in = omnibinder::Buffer(rawUnknown.data(), rawUnknown.size());
        assert(!codec.decodeFromBuffer(in, payloadType, "demo", decoded));

        TypeRef holderType;
        assert(omni_cli::findTypeRef(&ctx, "Holder", "demo", holderType));
        simple_json::Value holder;
        holder.setObject();
        holder.set("payload", text);
        simple_json::Value list;
        list.setArray();
        list.push(code);
        list.push(unset);
        holder.set("list", list);
        simple_json::Value tags;
        tags.setArray();
        tags.push(simple_json::Value(std::string("PAYLOAD_CODE")));
        tags.push(simple_json::Value(static_cast<int64_t>(3)));
        tags.push(simple_json::Value(static_cast<int64_t>(99)));
        holder.set("tags", tags);
        buf.clear();
        assert(codec.encodeToBuffer(holder, holderType, "demo", buf));
        simple_json::Value holderOut;
        in = omnibinder::Buffer(buf.data(), buf.size());
        assert(codec.decodeFromBuffer(in, holderType, "demo", holderOut));
        assert(holderOut.get("payload").get("text").asString() == "hello");
        assert(holderOut.get("list").size() == 2);
        assert(holderOut.get("list")[0].get("code").asInt64() == 42);
        assert(holderOut.get("list")[1].isObject());
        assert(holderOut.get("list")[1].getObject().size() == 0);
        assert(holderOut.get("tags")[0].asString() == "PAYLOAD_CODE");
        assert(holderOut.get("tags")[1].asString() == "PAYLOAD_DATA");
        assert(holderOut.get("tags")[2].isNumber());
        assert(holderOut.get("tags")[2].asInt64() == 99);
        unlink(file_path.c_str());
        PASS();
    }

    printf("\nAll omni-cli TypeCodec tests passed.\n");
    return 0;
}
