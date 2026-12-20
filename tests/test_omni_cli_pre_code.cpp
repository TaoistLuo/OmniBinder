#include <gtest/gtest.h>
#include "pre_code.h"
#include "parser.h"
#include "lexer.h"
#include "semantic_validator.h"

#include <string>

namespace {

bool parseDemo(const std::string& source, omnic::ParseContext& ctx) {
    omnic::Lexer lexer(source);
    omnic::Parser parser(lexer, ctx, "test.bidl");
    omnic::AstFile ast;
    if (!parser.parse(ast) || parser.hasError()) {
        return false;
    }
    std::string error;
    return omnic::validateSemantics(ast, ctx, error);
}

const char* kTemplateIdl =
    "package demo;\n"
    "struct Inner {\n"
    "    int32 count;\n"
    "    string label;\n"
    "}\n"
    "struct Command {\n"
    "    bool enable;\n"
    "    uint32 id;\n"
    "    float64 ratio;\n"
    "    string name;\n"
    "    Inner inner;\n"
    "    array<int32> ids;\n"
    "    array<string> names;\n"
    "    array<Inner> items;\n"
    "    array<bytes> blobs;\n"
    "}\n"
    "struct BadBytes {\n"
    "    string name;\n"
    "    bytes raw;\n"
    "}\n"
    "struct Node {\n"
    "    array<Node> children;\n"
    "    int32 value;\n"
    "}\n"
    "service Svc {\n"
    "    void Do(Command cmd);\n"
    "}\n";

} // namespace

TEST(OmniCliPreCodeTest, BuildsNestedStructAndArrayTemplates) {
    omnic::ParseContext ctx;
    ASSERT_TRUE(parseDemo(kTemplateIdl, ctx));
    std::string arg;
    std::string error;
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "Command", arg, error))
        << error;
    EXPECT_EQ(arg,
              "{\"blobs\":[],\"enable\":false,\"id\":0,\"ids\":[0],"
              "\"inner\":{\"count\":0,\"label\":\"\"},"
              "\"items\":[{\"count\":0,\"label\":\"\"}],"
              "\"name\":\"\",\"names\":[\"\"],\"ratio\":0}");
}

TEST(OmniCliPreCodeTest, BuildsTopLevelScalarAndArrayTemplates) {
    omnic::ParseContext ctx;
    ASSERT_TRUE(parseDemo(kTemplateIdl, ctx));
    std::string arg;
    std::string error;

    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "int32", arg, error));
    EXPECT_EQ(arg, "0");
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "bool", arg, error));
    EXPECT_EQ(arg, "false");
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "string", arg, error));
    EXPECT_EQ(arg, "text");
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(
        ctx, "demo", "std::vector<int32_t>", arg, error)) << error;
    EXPECT_EQ(arg, "[0]");
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(
        ctx, "demo", "std::vector<Command>", arg, error)) << error;
    EXPECT_EQ(arg,
              "[{\"blobs\":[],\"enable\":false,\"id\":0,\"ids\":[0],"
              "\"inner\":{\"count\":0,\"label\":\"\"},"
              "\"items\":[{\"count\":0,\"label\":\"\"}],"
              "\"name\":\"\",\"names\":[\"\"],\"ratio\":0}]");
}

TEST(OmniCliPreCodeTest, UnsupportedBytesAndRecursiveArrayDegradeSafely) {
    omnic::ParseContext ctx;
    ASSERT_TRUE(parseDemo(kTemplateIdl, ctx));
    std::string arg;
    std::string error;

    // Direct/struct bytes cannot be represented in JSON call mode: fail with detail.
    EXPECT_FALSE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "bytes", arg, error));
    EXPECT_NE(error.find("bytes"), std::string::npos);
    EXPECT_FALSE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "BadBytes", arg, error));
    EXPECT_NE(error.find("BadBytes"), std::string::npos);
    EXPECT_NE(error.find("raw"), std::string::npos);

    // An array can stay valid and encodable by using an empty array.
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(
        ctx, "demo", "std::vector<std::vector<uint8_t>>", arg, error)) << error;
    EXPECT_EQ(arg, "[]");

    // Recursive-by-array type is expanded once, then the nested array is empty.
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "Node", arg, error))
        << error;
    EXPECT_EQ(arg, "{\"children\":[],\"value\":0}");
}

TEST(OmniCliPreCodeTest, UnknownTypeReturnsError) {
    omnic::ParseContext ctx;
    ASSERT_TRUE(parseDemo(kTemplateIdl, ctx));
    std::string arg;
    std::string error;
    EXPECT_FALSE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "Missing", arg, error));
    EXPECT_NE(error.find("Missing"), std::string::npos);
    EXPECT_FALSE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "", arg, error));
}

TEST(OmniCliPreCodeTest, BuildsEnumNameAndUnionUnsetTemplates) {
    const char* idl =
        "package demo;\n"
        "enum Mode : uint8 { OFFLINE = 0, ONLINE = 1 }\n"
        "enum ValueTag : uint8 { VALUE_UNSET = 0, VALUE_CODE = 1, VALUE_TEXT = 2 }\n"
        "union Value : ValueTag {\n"
        "    int32 code = VALUE_CODE;\n"
        "    string text = VALUE_TEXT;\n"
        "}\n"
        "struct Msg {\n"
        "    Mode mode;\n"
        "    Value value;\n"
        "    array<Value> values;\n"
        "    array<Mode> modes;\n"
        "}\n";
    omnic::ParseContext ctx;
    ASSERT_TRUE(parseDemo(idl, ctx));
    std::string arg;
    std::string error;

    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "Mode", arg, error))
        << error;
    EXPECT_EQ(arg, "OFFLINE");
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "Value", arg, error))
        << error;
    EXPECT_EQ(arg, "{}");
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(ctx, "demo", "Msg", arg, error))
        << error;
    EXPECT_EQ(arg, "{\"mode\":\"OFFLINE\",\"modes\":[\"OFFLINE\"],"
                   "\"value\":{},\"values\":[{}]}");
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(
        ctx, "demo", "std::vector<Value>", arg, error)) << error;
    EXPECT_EQ(arg, "[{}]");
    ASSERT_TRUE(omni_cli::buildMethodParamTemplateByName(
        ctx, "demo", "std::vector<Mode>", arg, error)) << error;
    EXPECT_EQ(arg, "[\"OFFLINE\"]");
}

TEST(OmniCliPreCodeTest, FormatsCompleteCopyableCallCommand) {
    omni_cli::PreCodeInvocation inv;
    inv.program = "./target/bin/omni-cli";
    inv.host = "192.168.1.10";
    inv.port = 9900;
    inv.idl_path = "examples/all_type_example/sensor_service.bidl";
    inv.instance_id = "ttyUSB1";
    inv.service_name = "SensorService";
    inv.method_name = "SetThreshold";
    inv.has_param = true;
    inv.param_arg = "{\"command_type\":0,\"target\":\"\",\"value\":0}";
    EXPECT_EQ(omni_cli::formatPreCodeCommand(inv),
              "./target/bin/omni-cli --ip 192.168.1.10 --port 9900"
              " --idl examples/all_type_example/sensor_service.bidl"
              " --id ttyUSB1 call SensorService SetThreshold"
              " '{\"command_type\":0,\"target\":\"\",\"value\":0}'");
}

TEST(OmniCliPreCodeTest, FormatHandlesNoParamDefaultInstanceAndQuoting) {
    omni_cli::PreCodeInvocation inv;
    inv.program = "/opt/omni binder/omni-cli";
    inv.host = "127.0.0.1";
    inv.port = 12345;
    inv.idl_path = "dir with space/my'idl.bidl";
    inv.instance_id = "";
    inv.service_name = "SensorService";
    inv.method_name = "GetLatestData";
    inv.has_param = false;
    EXPECT_EQ(omni_cli::formatPreCodeCommand(inv),
              "'/opt/omni binder/omni-cli' --ip 127.0.0.1 --port 12345"
              " --idl 'dir with space/my'\\''idl.bidl'"
              " --id '' call SensorService GetLatestData");
}

TEST(OmniCliPreCodeTest, ShellQuotesArgumentsSafely) {
    EXPECT_EQ(omni_cli::shellQuoteArgument("plain/path-1.txt"), "plain/path-1.txt");
    EXPECT_EQ(omni_cli::shellQuoteArgument(""), "''");
    EXPECT_EQ(omni_cli::shellQuoteArgument("a b"), "'a b'");
    EXPECT_EQ(omni_cli::shellQuoteArgument("it's"), "'it'\\''s'");
    EXPECT_EQ(omni_cli::shellQuoteArgument("{\"a\":1}"), "'{\"a\":1}'");
    EXPECT_EQ(omni_cli::shellQuoteArgument("a;b"), "'a;b'");
    EXPECT_EQ(omni_cli::shellQuoteArgument("$HOME"), "'$HOME'");
}
