#include <gtest/gtest.h>
#include "lexer.h"
#include "parser.h"
#include "semantic_validator.h"
#include "ast.h"
#include "codegen_cpp.h"
#include "codegen_c.h"

#include <cstdio>
#include <cstring>
#include <cassert>
#include <string>
#include <vector>
#include <fstream>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <unistd.h>

using namespace omnic;

// 本 target 由 CMake 的 if(NOT WIN32) 守卫，仅在非 Windows 构建；
// 目录创建/删除用 POSIX 原语，避免依赖 shell（system("mkdir -p")）。
static void ensureDir(const std::string& path) {
    std::string cur;
    size_t start = 0;
    if (!path.empty() && path[0] == '/') { cur = "/"; start = 1; }
    for (size_t i = start; i <= path.size(); ++i) {
        if (i == path.size() || path[i] == '/') {
            if (!cur.empty() && cur != "/") ::mkdir(cur.c_str(), 0755);
        }
        if (i < path.size()) cur += path[i];
    }
}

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

static std::vector<Token> tokenize(const std::string& source) {
    Lexer lexer(source);
    std::vector<Token> tokens;
    while (true) {
        Token tok = lexer.nextToken();
        tokens.push_back(tok);
        if (tok.type == TOK_EOF || tok.type == TOK_ERROR) break;
    }
    return tokens;
}

static std::string readFile(const std::string& path) {
    std::ifstream ifs(path.c_str());
    return std::string((std::istreambuf_iterator<char>(ifs)),
                       std::istreambuf_iterator<char>());
}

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

static bool parseAndValidate(const std::string& source, AstFile& ast,
                             ParseContext& ctx, std::string& error) {
    Lexer lexer(source);
    Parser parser(lexer, ctx, "test.bidl");
    if (!parser.parse(ast)) {
        error = parser.errorMessage();
        return false;
    }
    return validateSemantics(ast, ctx, error);
}

// ============================================================
// Lexer 测试
// ============================================================

TEST(IdlCompilerTest, LexerSimpleStruct) {
    std::string src = "struct Point { int32 x; int32 y; }";
    std::vector<Token> toks = tokenize(src);

    ASSERT_EQ(toks.size(), 11u);
    ASSERT_EQ(toks[0].type, TOK_STRUCT);
    ASSERT_EQ(toks[0].value, "struct");
    ASSERT_EQ(toks[1].type, TOK_IDENTIFIER);
    ASSERT_EQ(toks[1].value, "Point");
    ASSERT_EQ(toks[2].type, TOK_LBRACE);
    ASSERT_EQ(toks[3].type, TOK_INT32);
    ASSERT_EQ(toks[3].value, "int32");
    ASSERT_EQ(toks[4].type, TOK_IDENTIFIER);
    ASSERT_EQ(toks[4].value, "x");
    ASSERT_EQ(toks[5].type, TOK_SEMICOLON);
    ASSERT_EQ(toks[6].type, TOK_INT32);
    ASSERT_EQ(toks[7].type, TOK_IDENTIFIER);
    ASSERT_EQ(toks[7].value, "y");
    ASSERT_EQ(toks[8].type, TOK_SEMICOLON);
    ASSERT_EQ(toks[9].type, TOK_RBRACE);
    ASSERT_EQ(toks[10].type, TOK_EOF);
}

TEST(IdlCompilerTest, LexerKeywords) {
    std::string src = "package struct service topic publishes array";
    std::vector<Token> toks = tokenize(src);

    ASSERT_EQ(toks.size(), 7u);
    ASSERT_EQ(toks[0].type, TOK_PACKAGE);
    ASSERT_EQ(toks[1].type, TOK_STRUCT);
    ASSERT_EQ(toks[2].type, TOK_SERVICE);
    ASSERT_EQ(toks[3].type, TOK_TOPIC);
    ASSERT_EQ(toks[4].type, TOK_PUBLISHES);
    ASSERT_EQ(toks[5].type, TOK_ARRAY);
    ASSERT_EQ(toks[6].type, TOK_EOF);
}

TEST(IdlCompilerTest, LexerPrimitiveTypes) {
    std::string src =
        "bool int8 uint8 int16 uint16 int32 uint32 "
        "int64 uint64 float32 float64 string bytes void";
    std::vector<Token> toks = tokenize(src);

    ASSERT_EQ(toks.size(), 15u);
    ASSERT_EQ(toks[0].type,  TOK_BOOL);
    ASSERT_EQ(toks[1].type,  TOK_INT8);
    ASSERT_EQ(toks[2].type,  TOK_UINT8);
    ASSERT_EQ(toks[3].type,  TOK_INT16);
    ASSERT_EQ(toks[4].type,  TOK_UINT16);
    ASSERT_EQ(toks[5].type,  TOK_INT32);
    ASSERT_EQ(toks[6].type,  TOK_UINT32);
    ASSERT_EQ(toks[7].type,  TOK_INT64);
    ASSERT_EQ(toks[8].type,  TOK_UINT64);
    ASSERT_EQ(toks[9].type,  TOK_FLOAT32);
    ASSERT_EQ(toks[10].type, TOK_FLOAT64);
    ASSERT_EQ(toks[11].type, TOK_STRING_TYPE);
    ASSERT_EQ(toks[12].type, TOK_BYTES);
    ASSERT_EQ(toks[13].type, TOK_VOID);
    ASSERT_EQ(toks[14].type, TOK_EOF);

    EXPECT_EQ(toks[0].value,  "bool");
    EXPECT_EQ(toks[1].value,  "int8");
    EXPECT_EQ(toks[2].value,  "uint8");
    EXPECT_EQ(toks[3].value,  "int16");
    EXPECT_EQ(toks[4].value,  "uint16");
    EXPECT_EQ(toks[5].value,  "int32");
    EXPECT_EQ(toks[6].value,  "uint32");
    EXPECT_EQ(toks[7].value,  "int64");
    EXPECT_EQ(toks[8].value,  "uint64");
    EXPECT_EQ(toks[9].value,  "float32");
    EXPECT_EQ(toks[10].value, "float64");
    EXPECT_EQ(toks[11].value, "string");
    EXPECT_EQ(toks[12].value, "bytes");
    EXPECT_EQ(toks[13].value, "void");
}

TEST(IdlCompilerTest, LexerLineComment) {
    std::string src =
        "// this is a comment\n"
        "int32 x;";
    std::vector<Token> toks = tokenize(src);

    ASSERT_EQ(toks.size(), 4u);
    ASSERT_EQ(toks[0].type, TOK_INT32);
    ASSERT_EQ(toks[1].type, TOK_IDENTIFIER);
    ASSERT_EQ(toks[1].value, "x");
    ASSERT_EQ(toks[2].type, TOK_SEMICOLON);
    ASSERT_EQ(toks[3].type, TOK_EOF);
}

TEST(IdlCompilerTest, LexerBlockComment) {
    std::string src =
        "/* multi\n"
        "   line\n"
        "   comment */\n"
        "uint64 counter;";
    std::vector<Token> toks = tokenize(src);

    ASSERT_EQ(toks.size(), 4u);
    ASSERT_EQ(toks[0].type, TOK_UINT64);
    ASSERT_EQ(toks[1].type, TOK_IDENTIFIER);
    ASSERT_EQ(toks[1].value, "counter");
    ASSERT_EQ(toks[2].type, TOK_SEMICOLON);
    ASSERT_EQ(toks[3].type, TOK_EOF);
}

TEST(IdlCompilerTest, LexerMixedComments) {
    std::string src =
        "// line comment\n"
        "struct /* inline block */ Foo {\n"
        "  // field comment\n"
        "  bool active; /* trailing */\n"
        "}";
    std::vector<Token> toks = tokenize(src);

    ASSERT_EQ(toks.size(), 8u);
    ASSERT_EQ(toks[0].type, TOK_STRUCT);
    ASSERT_EQ(toks[1].type, TOK_IDENTIFIER);
    ASSERT_EQ(toks[1].value, "Foo");
    ASSERT_EQ(toks[2].type, TOK_LBRACE);
    ASSERT_EQ(toks[3].type, TOK_BOOL);
    ASSERT_EQ(toks[4].type, TOK_IDENTIFIER);
    ASSERT_EQ(toks[4].value, "active");
    ASSERT_EQ(toks[5].type, TOK_SEMICOLON);
    ASSERT_EQ(toks[6].type, TOK_RBRACE);
    ASSERT_EQ(toks[7].type, TOK_EOF);
}

TEST(IdlCompilerTest, LexerPunctuation) {
    std::string src = "{ } ( ) < > ; ,";
    std::vector<Token> toks = tokenize(src);

    ASSERT_EQ(toks.size(), 9u);
    ASSERT_EQ(toks[0].type, TOK_LBRACE);
    ASSERT_EQ(toks[1].type, TOK_RBRACE);
    ASSERT_EQ(toks[2].type, TOK_LPAREN);
    ASSERT_EQ(toks[3].type, TOK_RPAREN);
    ASSERT_EQ(toks[4].type, TOK_LANGLE);
    ASSERT_EQ(toks[5].type, TOK_RANGLE);
    ASSERT_EQ(toks[6].type, TOK_SEMICOLON);
    ASSERT_EQ(toks[7].type, TOK_COMMA);
    ASSERT_EQ(toks[8].type, TOK_EOF);
}

TEST(IdlCompilerTest, LexerNumbersAndStrings) {
    std::string src = "42 \"hello world\"";
    std::vector<Token> toks = tokenize(src);

    ASSERT_EQ(toks.size(), 3u);
    ASSERT_EQ(toks[0].type, TOK_NUMBER);
    ASSERT_EQ(toks[0].value, "42");
    ASSERT_EQ(toks[1].type, TOK_STRING);
    ASSERT_EQ(toks[1].value, "hello world");
    ASSERT_EQ(toks[2].type, TOK_EOF);
}

TEST(IdlCompilerTest, LexerLineTracking) {
    std::string src =
        "package\n"
        "mypackage\n"
        ";";
    Lexer lexer(src);
    Token t1 = lexer.nextToken();
    Token t2 = lexer.nextToken();
    Token t3 = lexer.nextToken();

    ASSERT_EQ(t1.line, 1);
    ASSERT_EQ(t2.line, 2);
    ASSERT_EQ(t3.line, 3);
}

TEST(IdlCompilerTest, LexerNoErrorOnValidInput) {
    std::string src = "package test; struct Foo { int32 x; }";
    Lexer lexer(src);
    while (true) {
        Token tok = lexer.nextToken();
        if (tok.type == TOK_EOF) break;
        ASSERT_NE(tok.type, TOK_ERROR);
    }
    EXPECT_FALSE(lexer.hasError());
}

TEST(IdlCompilerTest, LexerErrorOnInvalidChar) {
    std::string src = "struct Foo { @invalid; }";
    Lexer lexer(src);
    while (true) {
        Token tok = lexer.nextToken();
        if (tok.type == TOK_ERROR) { break; }
        if (tok.type == TOK_EOF) break;
    }
    EXPECT_TRUE(lexer.hasError());
}

// ============================================================
// Parser 测试
// ============================================================

TEST(IdlCompilerTest, ParserSimpleStruct) {
    std::string src =
        "package myapp;\n"
        "struct Point {\n"
        "    int32 x;\n"
        "    int32 y;\n"
        "    float64 z;\n"
        "}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());
    ASSERT_EQ(ast.package_name, "myapp");
    ASSERT_EQ(ast.structs.size(), 1u);
    ASSERT_EQ(ast.structs[0].name, "Point");
    ASSERT_EQ(ast.structs[0].fields.size(), 3u);

    ASSERT_EQ(ast.structs[0].fields[0].name, "x");
    ASSERT_EQ(ast.structs[0].fields[0].type.primitive, TYPE_INT32);

    ASSERT_EQ(ast.structs[0].fields[1].name, "y");
    ASSERT_EQ(ast.structs[0].fields[1].type.primitive, TYPE_INT32);

    ASSERT_EQ(ast.structs[0].fields[2].name, "z");
    ASSERT_EQ(ast.structs[0].fields[2].type.primitive, TYPE_FLOAT64);
}

TEST(IdlCompilerTest, ParserStructAllPrimitives) {
    std::string src =
        "struct AllTypes {\n"
        "    bool    f_bool;\n"
        "    int8    f_i8;\n"
        "    uint8   f_u8;\n"
        "    int16   f_i16;\n"
        "    uint16  f_u16;\n"
        "    int32   f_i32;\n"
        "    uint32  f_u32;\n"
        "    int64   f_i64;\n"
        "    uint64  f_u64;\n"
        "    float32 f_f32;\n"
        "    float64 f_f64;\n"
        "    string  f_str;\n"
        "    bytes   f_bytes;\n"
        "}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.structs.size(), 1u);
    ASSERT_EQ(ast.structs[0].fields.size(), 13u);

    static const PrimitiveType expected[] = {
        TYPE_BOOL, TYPE_INT8, TYPE_UINT8, TYPE_INT16, TYPE_UINT16,
        TYPE_INT32, TYPE_UINT32, TYPE_INT64, TYPE_UINT64,
        TYPE_FLOAT32, TYPE_FLOAT64, TYPE_STRING, TYPE_BYTES
    };
    for (size_t i = 0; i < 13; i++) {
        ASSERT_EQ(ast.structs[0].fields[i].type.primitive, expected[i]);
    }
}

TEST(IdlCompilerTest, ParserStructWithCustomType) {
    std::string src =
        "struct Outer {\n"
        "    Point position;\n"
        "    string name;\n"
        "}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.structs.size(), 1u);
    ASSERT_EQ(ast.structs[0].fields.size(), 2u);
    ASSERT_EQ(ast.structs[0].fields[0].type.primitive, TYPE_CUSTOM);
    ASSERT_EQ(ast.structs[0].fields[0].type.custom_name, "Point");
    ASSERT_EQ(ast.structs[0].fields[1].type.primitive, TYPE_STRING);
}

TEST(IdlCompilerTest, ParserStructWithArray) {
    std::string src =
        "struct Container {\n"
        "    array<int32> values;\n"
        "    array<string> names;\n"
        "}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.structs.size(), 1u);
    ASSERT_EQ(ast.structs[0].fields.size(), 2u);

    ASSERT_EQ(ast.structs[0].fields[0].type.primitive, TYPE_ARRAY);
    ASSERT_TRUE(ast.structs[0].fields[0].type.element_type != NULL);
    ASSERT_EQ(ast.structs[0].fields[0].type.element_type->primitive, TYPE_INT32);

    ASSERT_EQ(ast.structs[0].fields[1].type.primitive, TYPE_ARRAY);
    ASSERT_TRUE(ast.structs[0].fields[1].type.element_type != NULL);
    ASSERT_EQ(ast.structs[0].fields[1].type.element_type->primitive, TYPE_STRING);
}

TEST(IdlCompilerTest, ParserServiceWithMethods) {
    std::string src =
        "service Calculator {\n"
        "    int32 add(int32 a);\n"
        "    float64 compute(string expr);\n"
        "    void reset();\n"
        "}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());
    ASSERT_EQ(ast.services.size(), 1u);
    ASSERT_EQ(ast.services[0].name, "Calculator");
    ASSERT_EQ(ast.services[0].methods.size(), 3u);

    ASSERT_EQ(ast.services[0].methods[0].name, "add");
    ASSERT_EQ(ast.services[0].methods[0].return_type.primitive, TYPE_INT32);
    ASSERT_TRUE(ast.services[0].methods[0].has_param);
    ASSERT_EQ(ast.services[0].methods[0].param.type.primitive, TYPE_INT32);
    ASSERT_EQ(ast.services[0].methods[0].param.name, "a");

    ASSERT_EQ(ast.services[0].methods[1].name, "compute");
    ASSERT_EQ(ast.services[0].methods[1].return_type.primitive, TYPE_FLOAT64);
    ASSERT_TRUE(ast.services[0].methods[1].has_param);
    ASSERT_EQ(ast.services[0].methods[1].param.type.primitive, TYPE_STRING);
    ASSERT_EQ(ast.services[0].methods[1].param.name, "expr");

    ASSERT_EQ(ast.services[0].methods[2].name, "reset");
    ASSERT_EQ(ast.services[0].methods[2].return_type.primitive, TYPE_VOID);
    ASSERT_FALSE(ast.services[0].methods[2].has_param);
}

TEST(IdlCompilerTest, ParserServiceWithPublishes) {
    std::string src =
        "service Sensor {\n"
        "    void start();\n"
        "    publishes TemperatureUpdate;\n"
        "    publishes PressureUpdate;\n"
        "}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.services.size(), 1u);
    ASSERT_EQ(ast.services[0].name, "Sensor");
    ASSERT_EQ(ast.services[0].methods.size(), 1u);
    ASSERT_EQ(ast.services[0].methods[0].name, "start");
    ASSERT_EQ(ast.services[0].publishes.size(), 2u);
    ASSERT_EQ(ast.services[0].publishes[0], "TemperatureUpdate");
    ASSERT_EQ(ast.services[0].publishes[1], "PressureUpdate");
}

TEST(IdlCompilerTest, ParserPublishesPeriodDefaultAndExplicit) {
    std::string src =
        "package demo;\n"
        "topic TemperatureUpdate { int32 value; }\n"
        "topic PressureUpdate { int32 value; }\n"
        "service Sensor {\n"
        "    publishes TemperatureUpdate period 250;\n"
        "    publishes PressureUpdate;\n"
        "    publishes TemperatureUpdate0 period 0;\n"
        "}\n"
        "topic TemperatureUpdate0 { int32 value; }\n";
    // Topics must be declared before the service in this grammar? Declarations
    // are collected globally; keep source simple and valid.
    src =
        "package demo;\n"
        "topic TemperatureUpdate { int32 value; }\n"
        "topic PressureUpdate { int32 value; }\n"
        "topic OneShotUpdate { int32 value; }\n"
        "service Sensor {\n"
        "    publishes TemperatureUpdate period 250;\n"
        "    publishes PressureUpdate;\n"
        "    publishes OneShotUpdate period 0;\n"
        "}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());
    ASSERT_EQ(ast.services.size(), 1u);
    const ServiceDef& svc = ast.services[0];
    ASSERT_EQ(svc.publishes.size(), 3u);
    ASSERT_EQ(svc.publish_periods.size(), 3u);
    EXPECT_EQ(svc.publish_periods[0], 250u);
    EXPECT_EQ(svc.publish_periods[1], 0u);
    EXPECT_EQ(svc.publish_periods[2], 0u);
}

TEST(IdlCompilerTest, ParserPublishesRejectsInvalidPeriod) {
    const char* bad_sources[] = {
        "package demo; topic T { int32 x; } service S { publishes T period ; }",
        "package demo; topic T { int32 x; } service S { publishes T period 4294967296; }",
        "package demo; topic T { int32 x; } service S { publishes T period -1; }"
    };
    for (size_t i = 0; i < sizeof(bad_sources) / sizeof(bad_sources[0]); ++i) {
        Lexer lexer(bad_sources[i]);
        Parser parser(lexer);
        AstFile ast;
        EXPECT_FALSE(parser.parse(ast)) << "bad source index " << i;
    }
}

TEST(IdlCompilerTest, ParserTopicDefinition) {
    std::string src =
        "topic SensorData {\n"
        "    float64 temperature;\n"
        "    float64 pressure;\n"
        "    uint64 timestamp;\n"
        "}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());
    ASSERT_EQ(ast.topics.size(), 1u);
    ASSERT_EQ(ast.topics[0].name, "SensorData");
    ASSERT_EQ(ast.topics[0].fields.size(), 3u);

    ASSERT_EQ(ast.topics[0].fields[0].name, "temperature");
    ASSERT_EQ(ast.topics[0].fields[0].type.primitive, TYPE_FLOAT64);

    ASSERT_EQ(ast.topics[0].fields[1].name, "pressure");
    ASSERT_EQ(ast.topics[0].fields[1].type.primitive, TYPE_FLOAT64);

    ASSERT_EQ(ast.topics[0].fields[2].name, "timestamp");
    ASSERT_EQ(ast.topics[0].fields[2].type.primitive, TYPE_UINT64);
}

TEST(IdlCompilerTest, ParserFullIdlFile) {
    std::string src =
        "package sensors;\n"
        "\n"
        "// Data structures\n"
        "struct Reading {\n"
        "    float64 value;\n"
        "    uint64 timestamp;\n"
        "}\n"
        "\n"
        "/* Topic for sensor updates */\n"
        "topic SensorUpdate {\n"
        "    string sensor_id;\n"
        "    Reading reading;\n"
        "}\n"
        "\n"
        "service SensorService {\n"
        "    Reading getLatest(string sensor_id);\n"
        "    void calibrate();\n"
        "    publishes SensorUpdate;\n"
        "}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());
    ASSERT_EQ(ast.package_name, "sensors");
    ASSERT_EQ(ast.structs.size(), 1u);
    ASSERT_EQ(ast.topics.size(), 1u);
    ASSERT_EQ(ast.services.size(), 1u);

    ASSERT_EQ(ast.structs[0].name, "Reading");
    ASSERT_EQ(ast.structs[0].fields.size(), 2u);

    ASSERT_EQ(ast.topics[0].name, "SensorUpdate");
    ASSERT_EQ(ast.topics[0].fields.size(), 2u);
    ASSERT_EQ(ast.topics[0].fields[1].type.primitive, TYPE_CUSTOM);
    ASSERT_EQ(ast.topics[0].fields[1].type.custom_name, "Reading");

    ASSERT_EQ(ast.services[0].name, "SensorService");
    ASSERT_EQ(ast.services[0].methods.size(), 2u);
    ASSERT_EQ(ast.services[0].methods[0].name, "getLatest");
    ASSERT_EQ(ast.services[0].methods[0].return_type.primitive, TYPE_CUSTOM);
    ASSERT_EQ(ast.services[0].methods[0].return_type.custom_name, "Reading");
    ASSERT_TRUE(ast.services[0].methods[0].has_param);
    ASSERT_EQ(ast.services[0].methods[0].param.type.primitive, TYPE_STRING);
    ASSERT_EQ(ast.services[0].methods[1].name, "calibrate");
    ASSERT_EQ(ast.services[0].methods[1].return_type.primitive, TYPE_VOID);
    ASSERT_FALSE(ast.services[0].methods[1].has_param);
    ASSERT_EQ(ast.services[0].publishes.size(), 1u);
    ASSERT_EQ(ast.services[0].publishes[0], "SensorUpdate");
}

TEST(IdlCompilerTest, ParserMultipleStructs) {
    std::string src =
        "struct A { int32 x; }\n"
        "struct B { string name; bool flag; }";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.structs.size(), 2u);
    ASSERT_EQ(ast.structs[0].name, "A");
    ASSERT_EQ(ast.structs[0].fields.size(), 1u);
    ASSERT_EQ(ast.structs[1].name, "B");
    ASSERT_EQ(ast.structs[1].fields.size(), 2u);
}

TEST(IdlCompilerTest, ParserEmptyStruct) {
    std::string src = "struct Empty {}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.structs.size(), 1u);
    ASSERT_EQ(ast.structs[0].name, "Empty");
    ASSERT_EQ(ast.structs[0].fields.size(), 0u);
}

TEST(IdlCompilerTest, ParserServiceCustomParamAndReturn) {
    std::string src =
        "service Storage {\n"
        "    Record lookup(Query q);\n"
        "}";
    Lexer lexer(src);
    Parser parser(lexer);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.services.size(), 1u);
    ASSERT_EQ(ast.services[0].methods.size(), 1u);
    ASSERT_EQ(ast.services[0].methods[0].return_type.primitive, TYPE_CUSTOM);
    ASSERT_EQ(ast.services[0].methods[0].return_type.custom_name, "Record");
    ASSERT_TRUE(ast.services[0].methods[0].has_param);
    ASSERT_EQ(ast.services[0].methods[0].param.type.primitive, TYPE_CUSTOM);
    ASSERT_EQ(ast.services[0].methods[0].param.type.custom_name, "Query");
    ASSERT_EQ(ast.services[0].methods[0].param.name, "q");
}

// ============================================================
// import 特性测试
// ============================================================

TEST(IdlCompilerTest, LexerImportKeyword) {
    std::string src = "import \"file.bidl\";";
    std::vector<Token> toks = tokenize(src);

    ASSERT_EQ(toks.size(), 4u);
    ASSERT_EQ(toks[0].type, TOK_IMPORT);
    ASSERT_EQ(toks[0].value, "import");
    ASSERT_EQ(toks[1].type, TOK_STRING);
    ASSERT_EQ(toks[1].value, "file.bidl");
    ASSERT_EQ(toks[2].type, TOK_SEMICOLON);
    ASSERT_EQ(toks[3].type, TOK_EOF);
}

TEST(IdlCompilerTest, LexerDotToken) {
    std::string src = "common.Point";
    std::vector<Token> toks = tokenize(src);

    ASSERT_EQ(toks.size(), 4u);
    ASSERT_EQ(toks[0].type, TOK_IDENTIFIER);
    ASSERT_EQ(toks[0].value, "common");
    ASSERT_EQ(toks[1].type, TOK_DOT);
    ASSERT_EQ(toks[1].value, ".");
    ASSERT_EQ(toks[2].type, TOK_IDENTIFIER);
    ASSERT_EQ(toks[2].value, "Point");
    ASSERT_EQ(toks[3].type, TOK_EOF);
}

TEST(IdlCompilerTest, ParserImportStatement) {
    const char* dir = "/tmp/omni-idlc_test_import";
    ensureDir(dir);

    {
        std::ofstream f(std::string(dir) + "/common.bidl");
        f << "package common;\nstruct Point { float32 x; float32 y; }\n";
    }
    {
        std::ofstream f(std::string(dir) + "/utils.bidl");
        f << "package utils;\nstruct Config { int32 value; }\n";
    }
    {
        std::ofstream f(std::string(dir) + "/main.bidl");
        f << "package demo;\n"
             "import \"common.bidl\";\n"
             "import \"utils.bidl\";\n"
             "struct Foo { common.Point p; utils.Config c; }\n";
    }

    std::ifstream ifs(std::string(dir) + "/main.bidl");
    std::string source((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
    ifs.close();

    ParseContext ctx;
    Lexer lex(source);
    Parser parser(lex, ctx, std::string(dir) + "/main.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.package_name, "demo");
    ASSERT_EQ(ast.imports.size(), 2u);
    ASSERT_EQ(ast.imports[0], "common.bidl");
    ASSERT_EQ(ast.imports[1], "utils.bidl");

    ASSERT_TRUE(ctx.loaded_packages.find("common") != ctx.loaded_packages.end());
    ASSERT_TRUE(ctx.loaded_packages.find("utils") != ctx.loaded_packages.end());
    ASSERT_EQ(ctx.loaded_packages["common"].structs.size(), 1u);
    ASSERT_EQ(ctx.loaded_packages["common"].structs[0].name, "Point");
    ASSERT_EQ(ctx.loaded_packages["utils"].structs.size(), 1u);
    ASSERT_EQ(ctx.loaded_packages["utils"].structs[0].name, "Config");

    ASSERT_EQ(ast.structs.size(), 1u);
    ASSERT_EQ(ast.structs[0].fields.size(), 2u);
    ASSERT_EQ(ast.structs[0].fields[0].type.primitive, TYPE_CUSTOM);
    ASSERT_EQ(ast.structs[0].fields[0].type.package_name, "common");
    ASSERT_EQ(ast.structs[0].fields[0].type.custom_name, "Point");
    ASSERT_EQ(ast.structs[0].fields[1].type.primitive, TYPE_CUSTOM);
    ASSERT_EQ(ast.structs[0].fields[1].type.package_name, "utils");
    ASSERT_EQ(ast.structs[0].fields[1].type.custom_name, "Config");

    ASSERT_TRUE(ctx.type_registry.find("common.Point") != ctx.type_registry.end());
    ASSERT_EQ(ctx.type_registry["common.Point"], "common");
    ASSERT_TRUE(ctx.type_registry.find("utils.Config") != ctx.type_registry.end());
    ASSERT_EQ(ctx.type_registry["utils.Config"], "utils");
    ASSERT_TRUE(ctx.type_registry.find("demo.Foo") != ctx.type_registry.end());
    ASSERT_EQ(ctx.type_registry["demo.Foo"], "demo");

    ASSERT_GE(ctx.all_files.size(), 2u);
}

TEST(IdlCompilerTest, ParserCrossPackageTypeInService) {
    const char* dir = "/tmp/omni-idlc_test_import";
    {
        std::ofstream f(std::string(dir) + "/types.bidl");
        f << "package types;\n"
             "struct Response { int32 code; string msg; }\n";
    }
    {
        std::ofstream f(std::string(dir) + "/svc.bidl");
        f << "package svc;\n"
             "import \"types.bidl\";\n"
             "service MyService {\n"
             "    types.Response doWork(int32 id);\n"
             "}\n";
    }

    std::ifstream ifs(std::string(dir) + "/svc.bidl");
    std::string source((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
    ifs.close();

    ParseContext ctx;
    Lexer lex(source);
    Parser parser(lex, ctx, std::string(dir) + "/svc.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.services.size(), 1u);
    ASSERT_EQ(ast.services[0].methods.size(), 1u);
    ASSERT_EQ(ast.services[0].methods[0].return_type.primitive, TYPE_CUSTOM);
    ASSERT_EQ(ast.services[0].methods[0].return_type.package_name, "types");
    ASSERT_EQ(ast.services[0].methods[0].return_type.custom_name, "Response");
    ASSERT_TRUE(ast.services[0].methods[0].has_param);
    ASSERT_EQ(ast.services[0].methods[0].param.type.primitive, TYPE_INT32);
}

TEST(IdlCompilerTest, ParserCircularImportDetection) {
    const char* dir = "/tmp/omni-idlc_test_circular";
    ensureDir(dir);

    {
        std::ofstream f(std::string(dir) + "/a.bidl");
        f << "package a;\nimport \"b.bidl\";\nstruct Foo { int32 x; }\n";
    }
    {
        std::ofstream f(std::string(dir) + "/b.bidl");
        f << "package b;\nimport \"a.bidl\";\nstruct Bar { int32 y; }\n";
    }

    std::ifstream ifs(std::string(dir) + "/a.bidl");
    std::string source((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
    ifs.close();

    ParseContext ctx;
    Lexer lex(source);
    Parser parser(lex, ctx, std::string(dir) + "/a.bidl");
    AstFile ast;
    ASSERT_FALSE(parser.parse(ast));
    ASSERT_TRUE(parser.hasError());
    ASSERT_TRUE(parser.errorMessage().find("Circular import") != std::string::npos);
}

TEST(IdlCompilerTest, ParserDuplicateImportDedup) {
    const char* dir = "/tmp/omni-idlc_test_dedup";
    ensureDir(dir);

    {
        std::ofstream f(std::string(dir) + "/base.bidl");
        f << "package base;\nstruct Item { int32 id; }\n";
    }
    {
        std::ofstream f(std::string(dir) + "/main.bidl");
        f << "package main;\n"
             "import \"base.bidl\";\n"
             "import \"base.bidl\";\n"
             "struct Container { base.Item item; }\n";
    }

    std::ifstream ifs(std::string(dir) + "/main.bidl");
    std::string source((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
    ifs.close();

    ParseContext ctx;
    Lexer lex(source);
    Parser parser(lex, ctx, std::string(dir) + "/main.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ctx.loaded_packages.size(), 2u);
    ASSERT_TRUE(ctx.loaded_packages.find("base") != ctx.loaded_packages.end());
    int base_count = 0;
    for (size_t i = 0; i < ctx.all_files.size(); ++i) {
        if (ctx.all_files[i].find("base.bidl") != std::string::npos) base_count++;
    }
    ASSERT_EQ(base_count, 1);
}

TEST(IdlCompilerTest, ParserMissingImportFile) {
    std::string src =
        "package test;\n"
        "import \"nonexistent.bidl\";\n"
        "struct Foo { int32 x; }";

    ParseContext ctx;
    Lexer lex(src);
    Parser parser(lex, ctx, "/tmp/omni-idlc_test_missing/test.bidl");
    AstFile ast;
    ASSERT_FALSE(parser.parse(ast));
    ASSERT_TRUE(parser.hasError());
    ASSERT_TRUE(parser.errorMessage().find("Cannot open") != std::string::npos);
}

TEST(IdlCompilerTest, ParserRelativePathImport) {
    const char* dir = "/tmp/omni-idlc_test_relpath";
    ensureDir(std::string(dir) + "/sub");

    {
        std::ofstream f(std::string(dir) + "/shared.bidl");
        f << "package shared;\nstruct Config { int32 val; string name; }\n";
    }
    {
        std::ofstream f(std::string(dir) + "/sub/app.bidl");
        f << "package app;\n"
             "import \"../shared.bidl\";\n"
             "struct AppData { shared.Config cfg; int32 id; }\n";
    }

    std::ifstream ifs(std::string(dir) + "/sub/app.bidl");
    std::string source((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
    ifs.close();

    ParseContext ctx;
    Lexer lex(source);
    Parser parser(lex, ctx, std::string(dir) + "/sub/app.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_TRUE(ctx.loaded_packages.find("shared") != ctx.loaded_packages.end());
    ASSERT_EQ(ast.structs[0].fields[0].type.package_name, "shared");
    ASSERT_EQ(ast.structs[0].fields[0].type.custom_name, "Config");
}

TEST(IdlCompilerTest, ParserImportAllowsSpacesInFileName) {
    const char* dir = "/tmp/omni-idlc_test_import_spaces";
    ensureDir(dir);

    {
        std::ofstream f(std::string(dir) + "/shared types.bidl");
        f << "package shared; struct Config { int32 value; }";
    }

    const std::string source =
        "package app; import \"shared types.bidl\"; "
        "struct AppConfig { shared.Config config; }";
    ParseContext ctx;
    Lexer lexer(source);
    Parser parser(lexer, ctx, std::string(dir) + "/app.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast)) << parser.errorMessage();
    std::string error;
    ASSERT_TRUE(validateSemantics(ast, ctx, error)) << error;
}

TEST(IdlCompilerTest, ParserTransitiveImport) {
    const char* dir = "/tmp/omni-idlc_test_transitive";
    ensureDir(dir);

    {
        std::ofstream f(std::string(dir) + "/c.bidl");
        f << "package cpkg;\nstruct Base { int32 id; }\n";
    }
    {
        std::ofstream f(std::string(dir) + "/b.bidl");
        f << "package bpkg;\nimport \"c.bidl\";\nstruct Mid { cpkg.Base base; }\n";
    }
    {
        std::ofstream f(std::string(dir) + "/a.bidl");
        f << "package apkg;\nimport \"b.bidl\";\nstruct Top { bpkg.Mid mid; }\n";
    }

    std::ifstream ifs(std::string(dir) + "/a.bidl");
    std::string source((std::istreambuf_iterator<char>(ifs)),
                        std::istreambuf_iterator<char>());
    ifs.close();

    ParseContext ctx;
    Lexer lex(source);
    Parser parser(lex, ctx, std::string(dir) + "/a.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_TRUE(ctx.loaded_packages.find("cpkg") != ctx.loaded_packages.end());
    ASSERT_TRUE(ctx.loaded_packages.find("bpkg") != ctx.loaded_packages.end());
    ASSERT_TRUE(ctx.loaded_packages.find("apkg") != ctx.loaded_packages.end());

    ASSERT_EQ(ctx.type_registry["cpkg.Base"], "cpkg");
    ASSERT_EQ(ctx.type_registry["bpkg.Mid"], "bpkg");
    ASSERT_EQ(ctx.type_registry["apkg.Top"], "apkg");
}

// ============================================================
// 语义校验测试
// ============================================================

TEST(IdlCompilerTest, SemanticRejectsLateImport) {
    const char* dir = "/tmp/omni-idlc_test_late_import";
    ensureDir(dir);
    { std::ofstream f(std::string(dir) + "/types.bidl"); f << "package types; struct Value { int32 x; }"; }
    const std::string source = "package demo; struct Local { int32 x; } import \"types.bidl\";";
    ParseContext ctx;
    Lexer lexer(source);
    Parser parser(lexer, ctx, std::string(dir) + "/main.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    std::string error;
    ASSERT_FALSE(validateSemantics(ast, ctx, error));
    ASSERT_NE(error.find("imports must appear before declarations"), std::string::npos);
}

TEST(IdlCompilerTest, SemanticRejectsImportBeforePackage) {
    const char* dir = "/tmp/omni-idlc_test_import_before_package";
    ensureDir(dir);
    { std::ofstream f(std::string(dir) + "/types.bidl"); f << "package types; struct Value { int32 x; }"; }
    const std::string source = "import \"types.bidl\"; package demo; struct Local { int32 x; }";
    ParseContext ctx;
    Lexer lexer(source);
    Parser parser(lexer, ctx, std::string(dir) + "/main.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast)) << parser.errorMessage();
    std::string error;
    ASSERT_FALSE(validateSemantics(ast, ctx, error));
    ASSERT_NE(error.find("package must appear before imports"), std::string::npos) << error;
}

TEST(IdlCompilerTest, SemanticRejectsDuplicateOrLatePackage) {
    const char* cases[] = {
        "package first; package second; struct Value { int32 x; }",
        "struct Value { int32 x; } package demo;"
    };
    for (size_t i = 0; i < 2; ++i) {
        AstFile ast;
        ParseContext ctx;
        std::string error;
        ASSERT_FALSE(parseAndValidate(cases[i], ast, ctx, error));
        ASSERT_TRUE(error.find("only once") != std::string::npos ||
                    error.find("package must appear before") != std::string::npos) << error;
    }
}

TEST(IdlCompilerTest, SemanticRejectsPackageLessFiles) {
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_FALSE(parseAndValidate("struct Value { int32 x; }", ast, ctx, error));
    ASSERT_NE(error.find("package declaration is required"), std::string::npos) << error;

    const char* dir = "/tmp/omni-idlc_test_packageless_import";
    ensureDir(dir);
    { std::ofstream f(std::string(dir) + "/types.bidl"); f << "package types; struct Value { int32 x; }"; }
    const std::string source = "import \"types.bidl\"; struct Local { int32 x; }";
    ParseContext import_ctx;
    Lexer lexer(source);
    Parser parser(lexer, import_ctx, std::string(dir) + "/main.bidl");
    AstFile import_ast;
    ASSERT_TRUE(parser.parse(import_ast)) << parser.errorMessage();
    error.clear();
    ASSERT_FALSE(validateSemantics(import_ast, import_ctx, error));
    ASSERT_NE(error.find("package declaration is required"), std::string::npos) << error;
}

TEST(IdlCompilerTest, SemanticUsesQualifiedTypeIdentityAcrossPackages) {
    const char* dir = "/tmp/omni-idlc_test_qualified_identity";
    ensureDir(dir);
    {
        std::ofstream file(std::string(dir) + "/left.bidl");
        file << "package left; struct Value { int32 left_value; }";
    }
    {
        std::ofstream file(std::string(dir) + "/right.bidl");
        file << "package right; struct Value { string right_value; }";
    }
    const std::string source =
        "package demo; import \"left.bidl\"; import \"right.bidl\"; "
        "struct Pair { left.Value left; right.Value right; }";
    ParseContext ctx;
    Lexer lexer(source);
    Parser parser(lexer, ctx, std::string(dir) + "/main.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast)) << parser.errorMessage();
    std::string error;
    ASSERT_TRUE(validateSemantics(ast, ctx, error)) << error;
    ASSERT_EQ(ctx.type_registry.count("left.Value"), 1u);
    ASSERT_EQ(ctx.type_registry.count("right.Value"), 1u);
    ASSERT_EQ(ast.structs[0].fields[0].type.package_name, "left");
    ASSERT_EQ(ast.structs[0].fields[1].type.package_name, "right");
}

TEST(IdlCompilerTest, SemanticRejectsUnknownAndWrongKindTypes) {
    const char* cases[] = {
        "package demo; struct Holder { Missing value; }",
        "package demo; topic Event { int32 value; } struct Holder { Event value; }",
        "package demo; service Api { int32 call(); } struct Holder { Api value; }"
    };
    for (size_t i = 0; i < 3; ++i) {
        AstFile ast;
        ParseContext ctx;
        std::string error;
        ASSERT_FALSE(parseAndValidate(cases[i], ast, ctx, error));
        ASSERT_TRUE(error.find("unknown or non-imported type") != std::string::npos ||
                    error.find("non-struct type") != std::string::npos) << error;
    }
}

TEST(IdlCompilerTest, SemanticRejectsPublishesMissingOrWrongKind) {
    const char* cases[] = {
        "package demo; service Api { publishes Missing; }",
        "package demo; struct Event { int32 value; } service Api { publishes Event; }"
    };
    for (size_t i = 0; i < 2; ++i) {
        AstFile ast;
        ParseContext ctx;
        std::string error;
        ASSERT_FALSE(parseAndValidate(cases[i], ast, ctx, error));
        ASSERT_NE(error.find("publishes"), std::string::npos) << error;
    }
}

TEST(IdlCompilerTest, SemanticRejectsDuplicatePublishes) {
    const std::string source =
        "package demo; topic Event { int32 value; } "
        "service Api { publishes Event; publishes Event; }";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_FALSE(parseAndValidate(source, ast, ctx, error));
    ASSERT_NE(error.find("duplicate publishes entry 'Event'"), std::string::npos) << error;
}

TEST(IdlCompilerTest, SemanticRejectsDuplicateStructAndTopicFields) {
    const char* cases[] = {
        "package demo; struct Value { int32 item; string item; }",
        "package demo; topic Event { int32 item; string item; }"
    };
    for (size_t i = 0; i < 2; ++i) {
        AstFile ast;
        ParseContext ctx;
        std::string error;
        ASSERT_FALSE(parseAndValidate(cases[i], ast, ctx, error));
        ASSERT_NE(error.find("duplicate field 'item'"), std::string::npos) << error;
    }
}

TEST(IdlCompilerTest, SemanticImportVisibilityRejectsRootSiblingLeakage) {
    const char* dir = "/tmp/omni-idlc_test_sibling_visibility";
    ensureDir(dir);
    { std::ofstream f(std::string(dir) + "/left.bidl"); f << "package left; struct UsesRight { right.Value value; }"; }
    { std::ofstream f(std::string(dir) + "/right.bidl"); f << "package right; struct Value { int32 x; }"; }
    const std::string source =
        "package root; import \"left.bidl\"; import \"right.bidl\"; struct Root { int32 x; }";
    ParseContext ctx;
    Lexer lexer(source);
    Parser parser(lexer, ctx, std::string(dir) + "/root.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast)) << parser.errorMessage();
    const std::vector<StructDef> original_left = ctx.loaded_packages["left"].structs;
    std::string error;
    ASSERT_FALSE(validateSemantics(ast, ctx, error));
    ASSERT_NE(error.find("unknown or non-imported type 'right.Value'"), std::string::npos) << error;
    ASSERT_EQ(ctx.loaded_packages["left"].structs[0].name, original_left[0].name);
}

TEST(IdlCompilerTest, SemanticImportVisibilityPreservesTransitiveImports) {
    const char* dir = "/tmp/omni-idlc_test_transitive_visibility";
    ensureDir(dir);
    { std::ofstream f(std::string(dir) + "/base.bidl"); f << "package base; struct Value { int32 x; }"; }
    { std::ofstream f(std::string(dir) + "/middle.bidl"); f << "package middle; import \"base.bidl\"; struct Holder { base.Value value; }"; }
    const std::string source =
        "package root; import \"middle.bidl\"; struct Root { base.Value value; middle.Holder holder; }";
    ParseContext ctx;
    Lexer lexer(source);
    Parser parser(lexer, ctx, std::string(dir) + "/root.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast)) << parser.errorMessage();
    std::string error;
    ASSERT_TRUE(validateSemantics(ast, ctx, error)) << error;
}

TEST(IdlCompilerTest, SemanticValidationIsTransactionalOnFailure) {
    const std::string source =
        "package demo; struct Outer { Inner value; } struct Inner { int32 value; } "
        "struct Bad { int32 duplicate; string duplicate; }";
    ParseContext ctx;
    Lexer lexer(source);
    Parser parser(lexer, ctx, "transaction.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.structs[0].name, "Outer");
    ASSERT_EQ(ctx.loaded_packages["demo"].structs[0].name, "Outer");
    std::string error;
    ASSERT_FALSE(validateSemantics(ast, ctx, error));
    ASSERT_EQ(ast.structs[0].name, "Outer");
    ASSERT_EQ(ctx.loaded_packages["demo"].structs[0].name, "Outer");
}

TEST(IdlCompilerTest, ParserResourceBudgetsRejectBeforeGrowth) {
    {
        ParseContext ctx;
        ctx.total_source_bytes = IDLC_MAX_TOTAL_SOURCE_BYTES;
        Lexer lexer("package demo;");
        Parser parser(lexer, ctx, "budget.bidl");
        AstFile ast;
        ASSERT_FALSE(parser.parse(ast));
        ASSERT_NE(parser.errorMessage().find("source size limit"), std::string::npos);
    }
    {
        std::string source = "package demo; struct Value { ";
        for (size_t i = 0; i < IDLC_MAX_TYPE_NESTING; ++i) source += "array<";
        source += "int32";
        for (size_t i = 0; i < IDLC_MAX_TYPE_NESTING; ++i) source += ">";
        source += " values; }";
        ParseContext ctx;
        Lexer lexer(source);
        Parser parser(lexer, ctx, "budget.bidl");
        AstFile ast;
        ASSERT_FALSE(parser.parse(ast));
        ASSERT_TRUE(parser.hasError());
    }
}

// ============================================================
// 多文件同 package（package 是作用域，文件是片段；import 决定闭包）
// ============================================================

static void writeTextFile(const std::string& path, const std::string& text) {
    std::ofstream f(path.c_str());
    f << text;
}

static bool parseSourceFile(const std::string& path, ParseContext& ctx, AstFile& ast) {
    std::ifstream ifs(path.c_str());
    if (!ifs.good()) return false;
    std::string source((std::istreambuf_iterator<char>(ifs)),
                       std::istreambuf_iterator<char>());
    Lexer lexer(source);
    Parser parser(lexer, ctx, path);
    return parser.parse(ast) && !parser.hasError();
}

TEST(IdlCompilerTest, ParserMergesMultiFileSamePackageThroughImports) {
    const std::string dir = "/tmp/omni-idlc_test_multi_file_package";
    removeTree(dir);
    ensureDir(dir);
    writeTextFile(dir + "/common_types.bidl",
        "package demo;\n"
        "struct SensorData { int32 sensor_id; float64 temperature; }\n"
        "struct Status { int32 code; string message; }\n");
    writeTextFile(dir + "/sensor_service.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "service SensorService {\n"
        "    SensorData GetLatestData();\n"
        "    Status Calibrate(SensorData input);\n"
        "}\n");
    writeTextFile(dir + "/control_service.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "service ControlService { void ResetSensor(int32 sensor_id); }\n");
    writeTextFile(dir + "/demo.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "import \"sensor_service.bidl\";\n"
        "import \"control_service.bidl\";\n");

    ParseContext ctx;
    AstFile ast;
    ASSERT_TRUE(parseSourceFile(dir + "/demo.bidl", ctx, ast));
    std::string error;
    ASSERT_TRUE(validateSemantics(ast, ctx, error)) << error;

    ASSERT_EQ(ctx.loaded_packages.size(), 1u);
    ASSERT_TRUE(ctx.loaded_packages.count("demo") != 0);
    EXPECT_EQ(ctx.package_files["demo"].size(), 4u);
    EXPECT_EQ(ctx.loaded_packages["demo"].structs.size(), 2u);
    EXPECT_EQ(ctx.loaded_packages["demo"].services.size(), 2u);
    EXPECT_EQ(ast.package_name, "demo");
    EXPECT_EQ(ast.services.size(), 2u) << "validated root should be merged package AST";
}

TEST(IdlCompilerTest, SamePackageCrossFileUseRequiresImport) {
    const std::string dir = "/tmp/omni-idlc_test_multi_file_no_import";
    removeTree(dir);
    ensureDir(dir);
    writeTextFile(dir + "/common_types.bidl",
        "package demo;\n"
        "struct SensorData { int32 sensor_id; }\n");
    writeTextFile(dir + "/sensor_service.bidl",
        "package demo;\n"
        "service SensorService { SensorData GetLatestData(); }\n");
    writeTextFile(dir + "/entry.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "import \"sensor_service.bidl\";\n");

    ParseContext ctx;
    AstFile ast;
    ASSERT_TRUE(parseSourceFile(dir + "/entry.bidl", ctx, ast));
    std::string error;
    EXPECT_FALSE(validateSemantics(ast, ctx, error));
    EXPECT_NE(error.find("without importing it"), std::string::npos) << error;
    EXPECT_NE(error.find("SensorData"), std::string::npos) << error;
    EXPECT_NE(error.find("sensor_service.bidl"), std::string::npos) << error;
}

TEST(IdlCompilerTest, SamePackageMultipleFileImportClosureTransactions) {
    const std::string dir = "/tmp/omni-idlc_test_multi_file_duplicate";
    removeTree(dir);
    ensureDir(dir);
    writeTextFile(dir + "/common_types.bidl",
        "package demo;\n"
        "struct SensorData { int32 sensor_id; }\n"
        "service ControlService { void ResetSensor(int32 sensor_id); }\n");
    writeTextFile(dir + "/dup_service.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "struct SensorData { int32 other; }\n"
        "service ControlService { void Duplicate(); }\n");
    writeTextFile(dir + "/entry.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "import \"dup_service.bidl\";\n");

    ParseContext ctx;
    AstFile ast;
    ASSERT_TRUE(parseSourceFile(dir + "/entry.bidl", ctx, ast));
    std::string error;
    EXPECT_FALSE(validateSemantics(ast, ctx, error));
    EXPECT_NE(error.find("duplicate declaration 'demo.SensorData'"), std::string::npos)
        << error;
    EXPECT_NE(error.find("common_types.bidl"), std::string::npos) << error;
    EXPECT_NE(error.find("dup_service.bidl"), std::string::npos) << error;
}

TEST(IdlCompilerTest, SamePackageACyclicImportRejected) {
    const std::string dir = "/tmp/omni-idlc_test_multi_file_cycle";
    removeTree(dir);
    ensureDir(dir);
    writeTextFile(dir + "/a.bidl",
        "package demo;\n"
        "import \"b.bidl\";\n"
        "service A { void Ping(); }\n");
    writeTextFile(dir + "/b.bidl",
        "package demo;\n"
        "import \"a.bidl\";\n"
        "service B { void Pong(); }\n");
    ParseContext ctx;
    AstFile ast;
    EXPECT_FALSE(parseSourceFile(dir + "/a.bidl", ctx, ast));
    ASSERT_FALSE(ctx.file_asts.count(dir + "/a.bidl") != 0 && ctx.loaded_packages["demo"].services.size() == 2u);
}

TEST(IdlCompilerTest, SamePackagePublishesRequiresImportingTopicFile) {
    const std::string dir = "/tmp/omni-idlc_test_multi_file_publish_import";
    removeTree(dir);
    ensureDir(dir);
    writeTextFile(dir + "/topics.bidl",
        "package demo;\n"
        "topic AlarmEvent { int32 code; }\n");
    writeTextFile(dir + "/alarm_service.bidl",
        "package demo;\n"
        "service AlarmService {\n"
        "    void Raise(int32 code);\n"
        "    publishes AlarmEvent;\n"
        "}\n");
    writeTextFile(dir + "/entry.bidl",
        "package demo;\n"
        "import \"topics.bidl\";\n"
        "import \"alarm_service.bidl\";\n");
    ParseContext ctx;
    AstFile ast;
    ASSERT_TRUE(parseSourceFile(dir + "/entry.bidl", ctx, ast));
    std::string error;
    EXPECT_FALSE(validateSemantics(ast, ctx, error));
    EXPECT_NE(error.find("publishes topic 'demo.AlarmEvent'"), std::string::npos) << error;
    EXPECT_NE(error.find("topics.bidl"), std::string::npos) << error;
    EXPECT_NE(error.find("without importing it"), std::string::npos) << error;
}

TEST(IdlCompilerTest, SingleFileAndMultiFileSamePackageKeepIdsAndHashes) {
    const std::string dir = "/tmp/omni-idlc_test_multi_file_id_stability";
    removeTree(dir);
    ensureDir(dir);

    // 单文件包（声明顺序：类型 -> topic -> services）
    writeTextFile(dir + "/single.bidl",
        "package demo;\n"
        "struct SensorData { int32 sensor_id; float64 temperature; }\n"
        "struct Status { int32 code; string message; }\n"
        "topic SensorUpdate { SensorData data; }\n"
        "service SensorService {\n"
        "    SensorData GetLatestData();\n"
        "    Status Calibrate(SensorData input);\n"
        "    publishes SensorUpdate;\n"
        "}\n"
        "service ControlService { void ResetSensor(int32 sensor_id); }\n");

    // 等价的多文件同包拆分
    writeTextFile(dir + "/common_types.bidl",
        "package demo;\n"
        "struct SensorData { int32 sensor_id; float64 temperature; }\n"
        "struct Status { int32 code; string message; }\n");
    writeTextFile(dir + "/sensor_service.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "service SensorService {\n"
        "    SensorData GetLatestData();\n"
        "    Status Calibrate(SensorData input);\n"
        "    publishes SensorUpdate;\n"
        "}\n"
        "topic SensorUpdate { SensorData data; }\n");
    writeTextFile(dir + "/control_service.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "service ControlService { void ResetSensor(int32 sensor_id); }\n");
    writeTextFile(dir + "/entry.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "import \"sensor_service.bidl\";\n"
        "import \"control_service.bidl\";\n");

    ParseContext single_ctx;
    AstFile single_ast;
    ASSERT_TRUE(parseSourceFile(dir + "/single.bidl", single_ctx, single_ast));
    std::string error;
    ASSERT_TRUE(validateSemantics(single_ast, single_ctx, error)) << error;

    ParseContext split_ctx;
    AstFile split_ast;
    ASSERT_TRUE(parseSourceFile(dir + "/entry.bidl", split_ctx, split_ast));
    ASSERT_TRUE(validateSemantics(split_ast, split_ctx, error)) << error;

    const AstFile& single = single_ctx.loaded_packages["demo"];
    const AstFile& split = split_ctx.loaded_packages["demo"];
    ASSERT_EQ(single.services.size(), 2u);
    ASSERT_EQ(split.services.size(), 2u);
    for (size_t i = 0; i < single.services.size(); ++i) {
        const ServiceDef& ss = single.services[i];
        const ServiceDef* ps = NULL;
        for (size_t j = 0; j < split.services.size(); ++j)
            if (split.services[j].name == ss.name) ps = &split.services[j];
        ASSERT_TRUE(ps != NULL) << ss.name;
        EXPECT_EQ(fnv1a_hash("demo." + ss.name), fnv1a_hash("demo." + ps->name));
        EXPECT_EQ(fnv1a_hash("demo." + ss.name + "." + ss.methods[0].name),
                  fnv1a_hash("demo." + ps->name + "." + ps->methods[0].name));
        ASSERT_EQ(ss.methods.size(), ps->methods.size());
        for (size_t m = 0; m < ss.methods.size(); ++m) {
            const MethodDef* pm = NULL;
            for (size_t k = 0; k < ps->methods.size(); ++k)
                if (ps->methods[k].name == ss.methods[m].name) pm = &ps->methods[k];
            ASSERT_TRUE(pm != NULL) << ss.methods[m].name;
            EXPECT_EQ(computeMethodHash(ss.methods[m], single, single_ctx),
                      computeMethodHash(*pm, split, split_ctx));
        }
    }
    ASSERT_EQ(single.topics.size(), 1u);
    ASSERT_EQ(split.topics.size(), 1u);
    EXPECT_EQ(single.topics[0].name, split.topics[0].name);
    EXPECT_EQ(computeTopicHash(single.topics[0], single, single_ctx),
              computeTopicHash(split.topics[0], split, split_ctx));
}

TEST(IdlCompilerTest, CodegenMultiFileSamePackageProducesSinglePackageUnit) {
    const std::string dir = "/tmp/omni-idlc_test_multi_file_codegen";
    removeTree(dir);
    ensureDir(dir);
    writeTextFile(dir + "/common_types.bidl",
        "package demo;\n"
        "struct SensorData { int32 sensor_id; float64 temperature; }\n"
        "struct Status { int32 code; string message; }\n");
    writeTextFile(dir + "/sensor_service.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "service SensorService { SensorData GetLatestData(); }\n");
    writeTextFile(dir + "/control_service.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "service ControlService { void ResetSensor(int32 sensor_id); }\n");
    writeTextFile(dir + "/entry.bidl",
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "import \"sensor_service.bidl\";\n"
        "import \"control_service.bidl\";\n");

    ParseContext ctx;
    AstFile ast;
    ASSERT_TRUE(parseSourceFile(dir + "/entry.bidl", ctx, ast));
    std::string error;
    ASSERT_TRUE(validateSemantics(ast, ctx, error)) << error;
    ctx.package_output_basenames["demo"] = "demo.bidl";

    const std::string out = dir + "/out";
    ensureDir(out);
    CppCodeGen cpp_gen;
    CCodeGen c_gen;
    ASSERT_TRUE(cpp_gen.generate(ast, out, "demo.bidl", ctx));
    ASSERT_TRUE(c_gen.generate(ast, out, "demo.bidl", ctx));

    const std::string header = readFile(out + "/demo.bidl.h");
    const std::string c_header = readFile(out + "/demo.bidl_c.h");
    EXPECT_NE(header.find("namespace demo {"), std::string::npos);
    EXPECT_NE(header.find("class SensorServiceStub"), std::string::npos);
    EXPECT_NE(header.find("class ControlServiceStub"), std::string::npos);
    EXPECT_NE(header.find("struct SensorData {"), std::string::npos);
    EXPECT_NE(c_header.find("demo_SensorService_stub_create"), std::string::npos);
    EXPECT_NE(c_header.find("demo_ControlService_stub_create"), std::string::npos);
    EXPECT_FALSE(std::ifstream((out + "/sensor_service.bidl.h").c_str()).good());
}

TEST(IdlCompilerTest, ExecutableGeneratesMultiFileSamePackage) {
#ifndef OMNI_IDLC_PATH
    GTEST_SKIP() << "omni-idlc executable is not built in this configuration";
#else
    const std::string dir = "/tmp/omni-idlc_test_multi_file_exe";
    removeTree(dir);
    ensureDir(dir);
    ensureDir(dir + "/gen");
    writeTextFile(dir + "/common_types.bidl",
        "package demo;\nstruct SensorData { int32 sensor_id; }\n");
    writeTextFile(dir + "/sensor_service.bidl",
        "package demo;\nimport \"common_types.bidl\";\n"
        "service SensorService { SensorData GetLatestData(); }\n");
    writeTextFile(dir + "/control_service.bidl",
        "package demo;\nimport \"common_types.bidl\";\n"
        "service ControlService { void ResetSensor(int32 sensor_id); }\n");
    writeTextFile(dir + "/entry.bidl",
        "package demo;\nimport \"common_types.bidl\";\n"
        "import \"sensor_service.bidl\";\nimport \"control_service.bidl\";\n");

    const std::string cmd = std::string(OMNI_IDLC_PATH) + " --lang=cpp --output=" +
        dir + "/gen --dep-file=" + dir + "/gen/demo.d " +
        dir + "/entry.bidl > /dev/null 2>&1";
    ASSERT_EQ(system(cmd.c_str()), 0);
    EXPECT_TRUE(std::ifstream((dir + "/gen/demo.bidl.h").c_str()).good());
    EXPECT_TRUE(std::ifstream((dir + "/gen/demo.bidl.cpp").c_str()).good());
    EXPECT_FALSE(std::ifstream((dir + "/gen/sensor_service.bidl.h").c_str()).good());
    const std::string dep = readFile(dir + "/gen/demo.d");
    EXPECT_NE(dep.find("demo.bidl.h"), std::string::npos);
    EXPECT_NE(dep.find("common_types.bidl"), std::string::npos);
    EXPECT_NE(dep.find("sensor_service.bidl"), std::string::npos);

    const std::string cmd2 = std::string(OMNI_IDLC_PATH) + " --lang=cpp --output=" +
        dir + "/gen --no-import-generation --output-basename=explicit_demo " +
        dir + "/sensor_service.bidl " + dir + "/control_service.bidl " +
        dir + "/common_types.bidl > /dev/null 2>&1";
    ASSERT_EQ(system(cmd2.c_str()), 0);
    EXPECT_TRUE(std::ifstream((dir + "/gen/explicit_demo.h").c_str()).good());
    EXPECT_TRUE(std::ifstream((dir + "/gen/explicit_demo.cpp").c_str()).good());
#endif
}

TEST(IdlCompilerTest, ExecutableRejectsPackageLessGenerationWithoutOutput) {
#ifndef OMNI_IDLC_PATH
    GTEST_SKIP() << "omni-idlc executable is not built in this configuration";
#else
    const char* dir = "/tmp/omni-idlc_test_package_required";
    removeTree(dir);
    ensureDir(dir);
    const std::string input = std::string(dir) + "/package_less.bidl";
    { std::ofstream file(input.c_str()); file << "struct Value { int32 x; }"; }
    const std::string command = std::string(OMNI_IDLC_PATH) + " --lang=cpp --output=" + dir + " " + input;
    ASSERT_NE(system(command.c_str()), 0);
    ASSERT_FALSE(std::ifstream((std::string(dir) + "/package_less.bidl.h").c_str()).good());
    ASSERT_FALSE(std::ifstream((std::string(dir) + "/package_less.bidl.cpp").c_str()).good());
#endif
}

TEST(IdlCompilerTest, SemanticRejectsVoidMisuse) {
    const char* cases[] = {
        "package demo; struct Bad { void value; }",
        "package demo; topic Bad { void value; }",
        "package demo; service Api { int32 call(void value); }",
        "package demo; struct Bad { array<void> values; }"
    };
    for (size_t i = 0; i < 4; ++i) {
        AstFile ast;
        ParseContext ctx;
        std::string error;
        ASSERT_FALSE(parseAndValidate(cases[i], ast, ctx, error));
        ASSERT_NE(error.find("void"), std::string::npos) << error;
    }
}

TEST(IdlCompilerTest, SemanticRejectsByValueCyclesAndDuplicateMethods) {
    const char* cases[] = {
        "package demo; struct A { B b; } struct B { A a; }",
        "package demo; struct A { A self; }",
        "package demo; service Api { int32 call(); int32 call(int32 value); }"
    };
    for (size_t i = 0; i < 3; ++i) {
        AstFile ast;
        ParseContext ctx;
        std::string error;
        ASSERT_FALSE(parseAndValidate(cases[i], ast, ctx, error));
        ASSERT_TRUE(error.find("cycle") != std::string::npos ||
                    error.find("duplicate method") != std::string::npos) << error;
    }
}

TEST(IdlCompilerTest, SemanticRejectsQualifiedCrossPackageByValueCycle) {
    AstFile left;
    left.package_name = "left";
    left.package_declaration_count = 1;
    left.imported_packages.push_back("right");
    StructDef left_value;
    left_value.name = "Value";
    FieldDef right_field;
    right_field.name = "right";
    right_field.type.primitive = TYPE_CUSTOM;
    right_field.type.package_name = "right";
    right_field.type.custom_name = "Value";
    left_value.fields.push_back(right_field);
    left.structs.push_back(left_value);

    AstFile right;
    right.package_name = "right";
    right.package_declaration_count = 1;
    right.imported_packages.push_back("left");
    StructDef right_value;
    right_value.name = "Value";
    FieldDef left_field;
    left_field.name = "left";
    left_field.type.primitive = TYPE_CUSTOM;
    left_field.type.package_name = "left";
    left_field.type.custom_name = "Value";
    right_value.fields.push_back(left_field);
    right.structs.push_back(right_value);

    ParseContext ctx;
    ctx.loaded_packages["left"] = left;
    ctx.loaded_packages["right"] = right;
    std::string error;
    ASSERT_FALSE(validateSemantics(left, ctx, error));
    ASSERT_NE(error.find("by-value struct cycle"), std::string::npos) << error;
}

TEST(IdlCompilerTest, SemanticArraysDoNotCreateByValueCycleEdges) {
    AstFile left;
    left.package_name = "left";
    left.package_declaration_count = 1;
    left.imported_packages.push_back("right");
    StructDef left_value;
    left_value.name = "Value";
    FieldDef right_values;
    right_values.name = "rights";
    right_values.type.primitive = TYPE_ARRAY;
    right_values.type.element_type = new TypeRef();
    right_values.type.element_type->primitive = TYPE_CUSTOM;
    right_values.type.element_type->package_name = "right";
    right_values.type.element_type->custom_name = "Value";
    left_value.fields.push_back(right_values);
    left.structs.push_back(left_value);

    AstFile right;
    right.package_name = "right";
    right.package_declaration_count = 1;
    right.imported_packages.push_back("left");
    StructDef right_value;
    right_value.name = "Value";
    FieldDef left_field;
    left_field.name = "left";
    left_field.type.primitive = TYPE_CUSTOM;
    left_field.type.package_name = "left";
    left_field.type.custom_name = "Value";
    right_value.fields.push_back(left_field);
    right.structs.push_back(right_value);

    ParseContext ctx;
    ctx.loaded_packages["left"] = left;
    ctx.loaded_packages["right"] = right;
    std::string error;
    ASSERT_TRUE(validateSemantics(left, ctx, error)) << error;
}

TEST(IdlCompilerTest, SemanticOrdersForwardByValueStructDependencies) {
    const std::string source =
        "package demo; struct Outer { Inner value; } struct Independent { int32 x; } "
        "struct Inner { int32 value; }";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(source, ast, ctx, error)) << error;
    ASSERT_EQ(ast.structs.size(), 3u);
    ASSERT_EQ(ast.structs[0].name, "Inner");
    ASSERT_EQ(ast.structs[1].name, "Outer");
    ASSERT_EQ(ast.structs[2].name, "Independent");

    const char* dir = "/tmp/omni-idlc_test_forward_order";
    ensureDir(dir);
    CppCodeGen cpp_gen;
    CCodeGen c_gen;
    ASSERT_TRUE(cpp_gen.generate(ast, dir, "forward", ctx));
    ASSERT_TRUE(c_gen.generate(ast, dir, "forward", ctx));
    const std::string cpp_header = readFile(std::string(dir) + "/forward.h");
    const std::string c_header = readFile(std::string(dir) + "/forward_c.h");
    ASSERT_LT(cpp_header.find("struct Inner {"), cpp_header.find("struct Outer {"));
    ASSERT_LT(c_header.find("typedef struct demo_Inner {"), c_header.find("typedef struct demo_Outer {"));
}

TEST(IdlCompilerTest, ParserNoImportBackwardCompat) {
    std::string src =
        "package legacy;\n"
        "struct Data { int32 x; float64 y; }\n"
        "topic Update { Data d; int64 ts; }\n"
        "service Svc {\n"
        "    Data get();\n"
        "    void reset(int32 id);\n"
        "    publishes Update;\n"
        "}";
    Lexer lex(src);
    Parser parser(lex);
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_EQ(ast.package_name, "legacy");
    ASSERT_TRUE(ast.imports.empty());
    ASSERT_EQ(ast.structs.size(), 1u);
    ASSERT_EQ(ast.topics.size(), 1u);
    ASSERT_EQ(ast.services.size(), 1u);
    ASSERT_EQ(ast.services[0].methods.size(), 2u);
    ASSERT_EQ(ast.services[0].publishes.size(), 1u);
}

// ============================================================
// 代码生成回归测试
// ============================================================

TEST(IdlCompilerTest, CodegenCppArrayUsesBufferSuffixMethods) {
    std::string src =
        "package demo;\n"
        "struct Arrays {\n"
        "    array<int32> ids;\n"
        "    array<string> names;\n"
        "    array<bytes> blobs;\n"
        "}";

    Lexer lex(src);
    ParseContext ctx;
    Parser parser(lex, ctx, "test.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());

    const char* dir = "/tmp/omni-idlc_test_codegen_cpp_arrays";
    ensureDir(dir);

    CppCodeGen gen;
    ASSERT_TRUE(gen.generate(ast, dir, "arrays", ctx));

    std::string cpp = readFile(std::string(dir) + "/arrays.cpp");

    ASSERT_TRUE(cpp.find("if (!buf.writeInt32(ids[i0])) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!buf.tryReadInt32(ids[i0])) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!buf.writeString(names[i0])) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!buf.tryReadString(names[i0])) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!buf.writeBytes(blobs[i0])) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!buf.tryReadBytes(blobs[i0])) return false;") != std::string::npos);

    ASSERT_TRUE(cpp.find("writeint32_t") == std::string::npos);
    ASSERT_TRUE(cpp.find("readint32_t") == std::string::npos);
    ASSERT_TRUE(cpp.find("writestd::string") == std::string::npos);
    ASSERT_TRUE(cpp.find("readstd::string") == std::string::npos);
    ASSERT_TRUE(cpp.find("writestd::vector<uint8_t>") == std::string::npos);
    ASSERT_TRUE(cpp.find("readstd::vector<uint8_t>") == std::string::npos);
}

TEST(IdlCompilerTest, CodegenCppMethodArraysUseRecursiveBufferLogic) {
    std::string src =
        "package demo;\n"
        "service ArrayService {\n"
        "    array<int32> getIds();\n"
        "    array<string> getNames();\n"
        "    array<bytes> echoBlobs(array<bytes> blobs);\n"
        "}";

    Lexer lex(src);
    ParseContext ctx;
    Parser parser(lex, ctx, "test.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());

    const char* dir = "/tmp/omni-idlc_test_codegen_cpp_method_arrays";
    ensureDir(dir);

    CppCodeGen gen;
    ASSERT_TRUE(gen.generate(ast, dir, "array_service", ctx));

    std::string cpp = readFile(std::string(dir) + "/array_service.cpp");

    ASSERT_TRUE(cpp.find("int ArrayServiceStub::onInvoke(uint32_t method_id, const omnibinder::Buffer& request, omnibinder::Buffer& response)") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (cnt0 > omnibinder::MAX_ARRAY_ELEMENTS) return static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE);") != std::string::npos);
    ASSERT_TRUE(cpp.find("req.remaining() / 4u") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!req.tryReadBytes(blobs[i0])) return static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE);") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!response.writeUint32(static_cast<uint32_t>(result.size()))) return static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE);") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!response.writeInt32(result[i0])) return static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE);") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!response.writeString(result[i0])) return static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE);") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!req.writeUint32(static_cast<uint32_t>(blobs.size()))) { return omnibinder::Result<std::vector<std::vector<uint8_t>>>(static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE)); }") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!req.writeBytes(blobs[i0])) { return omnibinder::Result<std::vector<std::vector<uint8_t>>>(static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE)); }") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!resp.tryReadInt32(out[i0])) { return omnibinder::Result<std::vector<int32_t>>(static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE)); }") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!resp.tryReadString(out[i0])) { return omnibinder::Result<std::vector<std::string>>(static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE)); }") != std::string::npos);

    ASSERT_TRUE(cpp.find("req.write(") == std::string::npos);
    ASSERT_TRUE(cpp.find("resp.read()") == std::string::npos);
}

TEST(IdlCompilerTest, CodegenCppCustomArraysUseRecursiveCustomLogic) {
    std::string src =
        "package demo;\n"
        "struct Item {\n"
        "    int32 id;\n"
        "}\n"
        "struct ItemList {\n"
        "    array<Item> items;\n"
        "}\n"
        "service CustomArrayService {\n"
        "    array<Item> getItems();\n"
        "    array<Item> echoItems(array<Item> items);\n"
        "}";

    Lexer lex(src);
    ParseContext ctx;
    Parser parser(lex, ctx, "test.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());

    const char* dir = "/tmp/omni-idlc_test_codegen_cpp_custom_arrays";
    ensureDir(dir);

    CppCodeGen gen;
    ASSERT_TRUE(gen.generate(ast, dir, "custom_arrays", ctx));

    std::string cpp = readFile(std::string(dir) + "/custom_arrays.cpp");

    ASSERT_TRUE(cpp.find("if (!items[i0].serialize(buf)) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!items[i0].deserialize(buf)) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!items[i0].deserialize(req)) return static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE);") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!response.writeUint32(static_cast<uint32_t>(result.size()))) return static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE);") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!result[i0].serialize(response)) return static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE);") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!req.writeUint32(static_cast<uint32_t>(items.size()))) { return omnibinder::Result<std::vector<Item>>(static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE)); }") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!items[i0].serialize(req)) { return omnibinder::Result<std::vector<Item>>(static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE)); }") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!out[i0].deserialize(resp)) { return omnibinder::Result<std::vector<Item>>(static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE)); }") != std::string::npos);

    ASSERT_TRUE(cpp.find("req.write(items)") == std::string::npos);
    ASSERT_TRUE(cpp.find("response.write(result)") == std::string::npos);
    ASSERT_TRUE(cpp.find("result = resp.read()") == std::string::npos);
}

TEST(IdlCompilerTest, CodegenCppNestedArraysUseDistinctLoopDepths) {
    std::string src =
        "package demo;\n"
        "struct Nested {\n"
        "    array<array<int32>> matrix;\n"
        "}\n"
        "service NestedService {\n"
        "    array<array<int32>> getMatrix();\n"
        "    array<array<int32>> echoMatrix(array<array<int32>> matrix);\n"
        "}";

    Lexer lex(src);
    ParseContext ctx;
    Parser parser(lex, ctx, "test.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());

    const char* dir = "/tmp/omni-idlc_test_codegen_cpp_nested_arrays";
    ensureDir(dir);

    CppCodeGen gen;
    ASSERT_TRUE(gen.generate(ast, dir, "nested_arrays", ctx));

    std::string cpp = readFile(std::string(dir) + "/nested_arrays.cpp");

    ASSERT_TRUE(cpp.find("for (size_t i0 = 0; i0 < matrix.size(); ++i0) {") != std::string::npos);
    ASSERT_TRUE(cpp.find("for (size_t i1 = 0; i1 < matrix[i0].size(); ++i1) {") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!buf.writeInt32(matrix[i0][i1])) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (cnt0 > omnibinder::MAX_ARRAY_ELEMENTS) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (cnt1 > omnibinder::MAX_ARRAY_ELEMENTS) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("buf.remaining() / 4u") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!buf.tryReadInt32(matrix[i0][i1])) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!req.writeUint32(static_cast<uint32_t>(matrix.size()))) { return omnibinder::Result<std::vector<std::vector<int32_t>>>(static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE)); }") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!req.writeInt32(matrix[i0][i1])) { return omnibinder::Result<std::vector<std::vector<int32_t>>>(static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE)); }") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!resp.tryReadInt32(out[i0][i1])) { return omnibinder::Result<std::vector<std::vector<int32_t>>>(static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE)); }") != std::string::npos);

    ASSERT_TRUE(cpp.find("req.write(matrix)") == std::string::npos);
    ASSERT_TRUE(cpp.find("resp.read()") == std::string::npos);
}

TEST(IdlCompilerTest, CodegenCppVoidProxyIsOneWay) {
    const std::string source =
        "package demo; struct Request { int32 value; } "
        "service Commands { void reset(); void submit(Request request); int32 query(Request request); }";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(source, ast, ctx, error)) << error;

    const char* dir = "/tmp/omni-idlc_test_cpp_oneway";
    ensureDir(dir);
    CppCodeGen gen;
    ASSERT_TRUE(gen.generate(ast, dir, "commands", ctx));
    const std::string header = readFile(std::string(dir) + "/commands.h");
    const std::string source_code = readFile(std::string(dir) + "/commands.cpp");

    ASSERT_NE(header.find("int reset();"), std::string::npos);
    ASSERT_NE(header.find("int submit(const Request& request);"), std::string::npos);
    ASSERT_NE(header.find("omnibinder::Result<int32_t> query(const Request& request);"), std::string::npos);
    ASSERT_NE(source_code.find("int CommandsProxy::reset()"), std::string::npos);
    ASSERT_NE(source_code.find("int CommandsProxy::submit(const Request& request)"), std::string::npos);
    ASSERT_NE(source_code.find("runtime_.invokeOneWay(connectionKey(), 0x"), std::string::npos);
    ASSERT_EQ(source_code.find("void CommandsProxy::reset() {\n    omnibinder::Buffer req, resp;"), std::string::npos);
    ASSERT_NE(source_code.find("if (!request.serialize(req)) { return static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE); }"), std::string::npos);
    ASSERT_NE(source_code.find("if (!request.serialize(req)) { return omnibinder::Result<int32_t>(static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE)); }"), std::string::npos);
}

TEST(IdlCompilerTest, CodegenCStringBytesSignaturesAndMetadata) {
    std::string src =
        "package demo;\n"
        "struct Payload {\n"
        "    string name;\n"
        "    bytes data;\n"
        "}\n"
        "service BlobService {\n"
        "    string echoName(string name);\n"
        "    bytes echoData(bytes data);\n"
        "    Payload roundTrip(Payload payload);\n"
        "}";

    Lexer lex(src);
    ParseContext ctx;
    Parser parser(lex, ctx, "test.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());

    const char* dir = "/tmp/omni-idlc_test_codegen_c_strings";
    ensureDir(dir);

    CCodeGen gen;
    ASSERT_TRUE(gen.generate(ast, dir, "blob_service", ctx));

    std::string header = readFile(std::string(dir) + "/blob_service_c.h");
    std::string source = readFile(std::string(dir) + "/blob_service.c");

    ASSERT_TRUE(header.find("char* name;") != std::string::npos);
    ASSERT_TRUE(header.find("uint8_t* data;") != std::string::npos);
    ASSERT_TRUE(header.find("uint32_t data_len;") != std::string::npos);

    ASSERT_TRUE(header.find("demo_BlobService_echo_name_handler_t echoName;") != std::string::npos);
    ASSERT_TRUE(header.find("demo_BlobService_echo_data_handler_t echoData;") != std::string::npos);
    ASSERT_TRUE(header.find("int  demo_BlobService_proxy_echo_name(demo_BlobService_proxy* p, const char* name, char** result);") != std::string::npos);
    ASSERT_TRUE(header.find("int  demo_BlobService_proxy_echo_data(demo_BlobService_proxy* p, const uint8_t* data, uint32_t data_len, uint8_t** result, uint32_t* result_len);") != std::string::npos);

    ASSERT_TRUE(source.find("omni_service_add_method_ex(svc, demo_BlobService_METHOD_ECHO_NAME, \"echoName\", \"std::string\", \"std::string\", 0x") != std::string::npos);
    ASSERT_TRUE(source.find("omni_service_add_method_ex(svc, demo_BlobService_METHOD_ECHO_DATA, \"echoData\", \"std::vector<uint8_t>\", \"std::vector<uint8_t>\", 0x") != std::string::npos);
    ASSERT_TRUE(source.find("omni_service_add_method_ex(svc, demo_BlobService_METHOD_ROUND_TRIP, \"roundTrip\", \"Payload\", \"Payload\", 0x") != std::string::npos);

    ASSERT_TRUE(source.find("name = omni_buffer_read_string(req, NULL);") != std::string::npos);
    ASSERT_TRUE(source.find("data = omni_buffer_read_bytes(req, &data_len);") != std::string::npos);
    ASSERT_TRUE(source.find("omni_buffer_write_string(response, result, result ? (uint32_t)strlen(result) : 0);") != std::string::npos);
    ASSERT_TRUE(source.find("omni_buffer_write_bytes(response, result, result_len);") != std::string::npos);
    ASSERT_TRUE(source.find("*result = omni_buffer_read_string(resp, NULL);") != std::string::npos);
    ASSERT_TRUE(source.find("*result = omni_buffer_read_bytes(resp, result_len);") != std::string::npos);
}

TEST(IdlCompilerTest, CodegenCppAndCMalformedDeserializeGuardsAllTypeClasses) {
    std::string src =
        "package demo;\n"
        "struct Inner {\n"
        "    int32 value;\n"
        "}\n"
        "struct AllTypes {\n"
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
        "    bytes blob;\n"
        "    Inner inner;\n"
        "    array<int32> ids;\n"
        "    array<string> names;\n"
        "    array<bytes> blobs;\n"
        "    array<Inner> inners;\n"
        "    array<array<int32>> matrix;\n"
        "}\n"
        "topic AllTopic {\n"
        "    AllTypes payload;\n"
        "}\n"
        "service GuardedService {\n"
        "    AllTypes echo(AllTypes input);\n"
        "    publishes AllTopic;\n"
        "}";

    Lexer lex(src);
    ParseContext ctx;
    Parser parser(lex, ctx, "test.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());

    const char* dir = "/tmp/omni-idlc_test_codegen_guards";
    ensureDir(dir);

    CppCodeGen cpp_gen;
    ASSERT_TRUE(cpp_gen.generate(ast, dir, "guarded", ctx));
    CCodeGen c_gen;
    ASSERT_TRUE(c_gen.generate(ast, dir, "guarded", ctx));

    std::string cpp = readFile(std::string(dir) + "/guarded.cpp");
    std::string c_header = readFile(std::string(dir) + "/guarded_c.h");
    std::string c_source = readFile(std::string(dir) + "/guarded.c");

    ASSERT_TRUE(cpp.find("if (!input.deserialize(req)) return static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE);") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (cnt0 > omnibinder::MAX_ARRAY_ELEMENTS) return false;") != std::string::npos);
    ASSERT_TRUE(cpp.find("buf.remaining() / 4u") != std::string::npos);
    ASSERT_TRUE(cpp.find("omnibinder::MAX_MESSAGE_SIZE / sizeof(int32_t)") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (!out.value.deserialize(buf)) return;") != std::string::npos);
    ASSERT_TRUE(cpp.find("GuardedServiceProxy::echo(const AllTypes& input)") != std::string::npos);
    ASSERT_TRUE(cpp.find("int ret = runtime_.invoke(connectionKey(), 0x") != std::string::npos);
    ASSERT_TRUE(cpp.find("if (ret != 0) return omnibinder::Result<AllTypes>(ret);") != std::string::npos);
    ASSERT_TRUE(cpp.find("return omnibinder::Result<AllTypes>(static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE));") != std::string::npos);

    ASSERT_TRUE(c_header.find("int demo_Inner_deserialize(demo_Inner* self, omni_buffer_t* buf);") != std::string::npos);
    ASSERT_TRUE(c_header.find("int demo_AllTypes_deserialize(demo_AllTypes* self, omni_buffer_t* buf);") != std::string::npos);
    ASSERT_TRUE(c_header.find("int demo_AllTopic_deserialize(demo_AllTopic* self, omni_buffer_t* buf);") != std::string::npos);
    ASSERT_TRUE(c_source.find("if (!demo_AllTypes_deserialize(&input, req)) { demo_AllTypes_destroy(&input); omni_buffer_destroy(req); return OMNI_ERR_DESERIALIZE; }") != std::string::npos);
    ASSERT_TRUE(c_source.find("if (!demo_AllTypes_deserialize(result, resp)) { demo_AllTypes_destroy(result); ret = OMNI_ERR_DESERIALIZE; }") != std::string::npos);
    ASSERT_TRUE(c_source.find("if (!buf || !demo_AllTopic_deserialize(&update.value, buf)) {") != std::string::npos);
    ASSERT_TRUE(c_source.find("if (!omni_buffer_read_ok(buf)) { goto fail; }") != std::string::npos);
    ASSERT_TRUE(c_source.find("if (self->count > OMNI_MAX_ARRAY_ELEMENTS) { omni_buffer_mark_error(buf, OMNI_ERR_DESERIALIZE); goto fail; }") != std::string::npos);
    ASSERT_TRUE(c_source.find("omni_buffer_remaining(buf) / 4u") != std::string::npos);
    ASSERT_TRUE(c_source.find("OMNI_MAX_MESSAGE_SIZE / sizeof(int32_t)") != std::string::npos);
    ASSERT_TRUE(c_source.find("return 1;") != std::string::npos);
}

TEST(IdlCompilerTest, CodegenCCustomStructNamingIsForwardDeclSafe) {
    char dir_template[] = "/tmp/omni-idlc_test_codegen_c_custom_XXXXXX";
    char* dir_path = mkdtemp(dir_template);
    ASSERT_TRUE(dir_path != NULL);
    std::string dir(dir_path);

    const std::string common_src =
        "package common;\n"
        "struct Shared {\n"
        "    int32 code;\n"
        "}\n";
    const std::string main_src =
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "struct Item {\n"
        "    int32 id;\n"
        "}\n"
        "struct Wrapper {\n"
        "    Item item;\n"
        "    array<Item> items;\n"
        "    common.Shared shared;\n"
        "    array<common.Shared> shared_items;\n"
        "}\n"
        "topic ItemTopic {\n"
        "    Item item;\n"
        "    array<Item> items;\n"
        "}\n"
        "service ItemService {\n"
        "    Item echoItem(Item item);\n"
        "    array<Item> echoItems(array<Item> items);\n"
        "    common.Shared echoShared(common.Shared shared);\n"
        "    array<common.Shared> echoSharedItems(array<common.Shared> items);\n"
        "    publishes ItemTopic;\n"
        "}";

    std::string common_path = dir + "/common_types.bidl";
    std::string main_path = dir + "/item_service.bidl";
    {
        std::ofstream out(common_path.c_str());
        out << common_src;
    }
    {
        std::ofstream out(main_path.c_str());
        out << main_src;
    }

    AstFile common_ast;
    ParseContext common_ctx;
    ASSERT_TRUE(parseFile(common_path, common_ast, common_ctx));
    ASSERT_EQ(common_ctx.loaded_packages.count("common"), 1u);
    CCodeGen common_gen;
    ASSERT_TRUE(common_gen.generate(common_ast, dir, "common_types.bidl", common_ctx));

    AstFile main_ast;
    ParseContext main_ctx;
    ASSERT_TRUE(parseFile(main_path, main_ast, main_ctx));
    ASSERT_EQ(main_ctx.loaded_packages.count("demo"), 1u);
    ASSERT_EQ(main_ctx.loaded_packages.count("common"), 1u);
    CCodeGen main_gen;
    ASSERT_TRUE(main_gen.generate(main_ast, dir, "item_service.bidl", main_ctx));

    std::string header = readFile(dir + "/item_service.bidl_c.h");

    ASSERT_TRUE(header.find("struct demo_Item;") != std::string::npos);
    ASSERT_TRUE(header.find("struct demo_Item item;") != std::string::npos);
    ASSERT_TRUE(header.find("struct demo_Item* data;") != std::string::npos);

    removeTree(dir);
}

TEST(IdlCompilerTest, CodegenPublicApiHasNoViewWriter) {
    const std::string source =
        "package demo;\n"
        "struct Item {\n"
        "    int32 id;\n"
        "    string name;\n"
        "    array<int32> tags;\n"
        "}\n"
        "topic ItemTopic { Item item; }\n"
        "service ItemService {\n"
        "    Item echoItem(Item item);\n"
        "    string echoName(string name);\n"
        "    publishes ItemTopic;\n"
        "}";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(source, ast, ctx, error)) << error;

    const char* dir = "/tmp/omni-idlc_test_public_api_simple";
    ensureDir(dir);
    CppCodeGen cpp_gen;
    CCodeGen c_gen;
    ASSERT_TRUE(cpp_gen.generate(ast, dir, "simple", ctx));
    ASSERT_TRUE(c_gen.generate(ast, dir, "simple", ctx));

    const std::string cpp_header = readFile(std::string(dir) + "/simple.h");
    const std::string c_header = readFile(std::string(dir) + "/simple_c.h");

    // 公共业务头只暴露 owned 结构/普通返回值；View/Writer 不得泄漏到用户 API。
    ASSERT_EQ(cpp_header.find("View"), std::string::npos);
    ASSERT_EQ(cpp_header.find("Writer"), std::string::npos);
    ASSERT_EQ(c_header.find("View"), std::string::npos);
    ASSERT_EQ(c_header.find("Writer"), std::string::npos);

    ASSERT_NE(cpp_header.find("std::string name;"), std::string::npos);
    ASSERT_NE(cpp_header.find("std::vector<int32_t> tags;"), std::string::npos);
    ASSERT_NE(cpp_header.find("omnibinder::Result<Item> echoItem(const Item& item);"), std::string::npos);
    ASSERT_NE(cpp_header.find("omnibinder::Result<std::string> echoName(const std::string& name);"), std::string::npos);

    // C：owned struct + _init/_destroy，Proxy/Handler 使用借用指针输入。
    ASSERT_NE(c_header.find("typedef struct demo_Item {"), std::string::npos);
    ASSERT_NE(c_header.find("void demo_Item_init(demo_Item* self);"), std::string::npos);
    ASSERT_NE(c_header.find("void demo_Item_destroy(demo_Item* self);"), std::string::npos);
    ASSERT_NE(c_header.find("int  demo_ItemService_proxy_echo_item(demo_ItemService_proxy* p, const struct demo_Item* item, struct demo_Item* result);"), std::string::npos);
    ASSERT_NE(c_header.find("omni_impl demo_ItemService_impl_echo_item(const struct demo_Item* item, struct demo_Item* result, void* user_data);"), std::string::npos);

    removeTree(dir);
}

TEST(IdlCompilerTest, IdlHashIgnoresFieldAndParameterNames) {
    const std::string source_a =
        "package demo;\n"
        "struct Data { int32 value; string label; }\n"
        "topic DataTopic { Data item; }\n"
        "service DataService { Data echo(Data input); publishes DataTopic; }\n";
    const std::string source_b =
        "package demo;\n"
        "struct Data { int32 renamed_value; string renamed_label; }\n"
        "topic DataTopic { Data renamed_item; }\n"
        "service DataService { Data echo(Data renamed_input); publishes DataTopic; }\n";

    AstFile ast_a;
    ParseContext ctx_a;
    std::string error_a;
    ASSERT_TRUE(parseAndValidate(source_a, ast_a, ctx_a, error_a)) << error_a;

    AstFile ast_b;
    ParseContext ctx_b;
    std::string error_b;
    ASSERT_TRUE(parseAndValidate(source_b, ast_b, ctx_b, error_b)) << error_b;

    ASSERT_EQ(computeMethodHash(ast_a.services[0].methods[0], ast_a, ctx_a),
              computeMethodHash(ast_b.services[0].methods[0], ast_b, ctx_b));
    ASSERT_EQ(computeTopicHash(ast_a.topics[0], ast_a, ctx_a),
              computeTopicHash(ast_b.topics[0], ast_b, ctx_b));
}

TEST(IdlCompilerTest, IdlHashPropagatesNestedSamePackageChanges) {
    const std::string source_int32 =
        "package demo;\n"
        "struct Leaf { int32 value; }\n"
        "struct Middle { array<Leaf> leaves; }\n"
        "struct Top { Middle middle; }\n"
        "topic TopTopic { array<Top> items; }\n"
        "service TopService { Top echo(array<Top> input); publishes TopTopic; }\n";
    const std::string source_int64 =
        "package demo;\n"
        "struct Leaf { int64 value; }\n"
        "struct Middle { array<Leaf> leaves; }\n"
        "struct Top { Middle middle; }\n"
        "topic TopTopic { array<Top> items; }\n"
        "service TopService { Top echo(array<Top> input); publishes TopTopic; }\n";

    AstFile ast_int32;
    ParseContext ctx_int32;
    std::string error_int32;
    ASSERT_TRUE(parseAndValidate(source_int32, ast_int32, ctx_int32, error_int32)) << error_int32;

    AstFile ast_int64;
    ParseContext ctx_int64;
    std::string error_int64;
    ASSERT_TRUE(parseAndValidate(source_int64, ast_int64, ctx_int64, error_int64)) << error_int64;

    ASSERT_NE(computeMethodHash(ast_int32.services[0].methods[0], ast_int32, ctx_int32),
              computeMethodHash(ast_int64.services[0].methods[0], ast_int64, ctx_int64));
    ASSERT_NE(computeTopicHash(ast_int32.topics[0], ast_int32, ctx_int32),
              computeTopicHash(ast_int64.topics[0], ast_int64, ctx_int64));
}

TEST(IdlCompilerTest, IdlHashPropagatesImportedNestedTypeChanges) {
    char dir_template[] = "/tmp/omni-idlc_test_hash_import_XXXXXX";
    char* dir_path = mkdtemp(dir_template);
    ASSERT_TRUE(dir_path != NULL);
    const std::string dir(dir_path);
    const std::string common_path = dir + "/common_types.bidl";
    const std::string main_path = dir + "/main.bidl";

    const std::string main_source =
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "struct Middle { common.Leaf leaf; }\n"
        "struct Top { array<Middle> middles; }\n"
        "topic TopTopic { Top top; }\n"
        "service TopService { Top echo(Top input); publishes TopTopic; }\n";
    {
        std::ofstream out(common_path.c_str());
        out << "package common;\nstruct Leaf { int32 value; }\n";
    }
    {
        std::ofstream out(main_path.c_str());
        out << main_source;
    }

    AstFile main_int32;
    ParseContext ctx_int32;
    ASSERT_TRUE(parseFile(main_path, main_int32, ctx_int32));
    ASSERT_EQ(ctx_int32.loaded_packages.count("common"), 1u);
    const uint32_t method_int32 = computeMethodHash(
        main_int32.services[0].methods[0], main_int32, ctx_int32);
    const uint32_t topic_int32 = computeTopicHash(
        main_int32.topics[0], main_int32, ctx_int32);

    {
        std::ofstream out(common_path.c_str());
        out << "package common;\nstruct Leaf { int64 value; }\n";
    }

    AstFile main_int64;
    ParseContext ctx_int64;
    ASSERT_TRUE(parseFile(main_path, main_int64, ctx_int64));
    ASSERT_EQ(ctx_int64.loaded_packages.count("common"), 1u);
    const uint32_t method_int64 = computeMethodHash(
        main_int64.services[0].methods[0], main_int64, ctx_int64);
    const uint32_t topic_int64 = computeTopicHash(
        main_int64.topics[0], main_int64, ctx_int64);

    ASSERT_NE(method_int32, method_int64);
    ASSERT_NE(topic_int32, topic_int64);

    removeTree(dir);
}

TEST(IdlCompilerTest, CodegenUsesFullContextForImportedTypeHashes) {
    char dir_template[] = "/tmp/omni-idlc_test_hash_codegen_XXXXXX";
    char* dir_path = mkdtemp(dir_template);
    ASSERT_TRUE(dir_path != NULL);
    const std::string dir(dir_path);
    const std::string common_path = dir + "/common_types.bidl";
    const std::string main_path = dir + "/main.bidl";
    const std::string int32_dir = dir + "/int32";
    const std::string int64_dir = dir + "/int64";
    ensureDir(int32_dir);
    ensureDir(int64_dir);

    const std::string main_source =
        "package demo;\n"
        "import \"common_types.bidl\";\n"
        "struct Middle { common.Leaf leaf; }\n"
        "struct Top { array<Middle> middles; }\n"
        "topic TopTopic { Top top; }\n"
        "service TopService { Top echo(Top input); publishes TopTopic; }\n";
    {
        std::ofstream out(main_path.c_str());
        out << main_source;
    }

    auto generateWithCommon = [&](const std::string& common_source,
                                  const std::string& output_dir,
                                  std::string& cpp_header,
                                  std::string& c_header) {
        {
            std::ofstream out(common_path.c_str());
            out << common_source;
        }
        AstFile ast;
        ParseContext ctx;
        if (!parseFile(main_path, ast, ctx)) return false;
        CppCodeGen cpp_gen;
        CCodeGen c_gen;
        if (!cpp_gen.generate(ast, output_dir, "main", ctx)) return false;
        if (!c_gen.generate(ast, output_dir, "main", ctx)) return false;
        cpp_header = readFile(output_dir + "/main.h");
        c_header = readFile(output_dir + "/main_c.h");
        return true;
    };

    std::string cpp_int32;
    std::string c_int32;
    std::string cpp_int64;
    std::string c_int64;
    ASSERT_TRUE(generateWithCommon(
        "package common;\nstruct Leaf { int32 value; }\n", int32_dir,
        cpp_int32, c_int32));
    ASSERT_TRUE(generateWithCommon(
        "package common;\nstruct Leaf { int64 value; }\n", int64_dir,
        cpp_int64, c_int64));

    ASSERT_NE(cpp_int32, cpp_int64);
    ASSERT_NE(c_int32, c_int64);

    removeTree(dir);
}

TEST(IdlCompilerTest, CodegenPublishPeriodAndKeyedSubscribe) {
    const char* src =
        "package demo;\n"
        "topic TemperatureUpdate { int32 value; }\n"
        "service Sensor {\n"
        "    void reset();\n"
        "    publishes TemperatureUpdate period 250;\n"
        "}";
    ParseContext ctx;
    Lexer lexer(src);
    Parser parser(lexer, ctx, "test.bidl");
    AstFile ast;
    ASSERT_TRUE(parser.parse(ast));
    ASSERT_FALSE(parser.hasError());
    std::string error;
    ASSERT_TRUE(validateSemantics(ast, ctx, error)) << error;

    const std::string dir = "/tmp/omni-idlc_test_codegen_period";
    ensureDir(dir);
    CppCodeGen cpp_gen;
    CCodeGen c_gen;
    ASSERT_TRUE(cpp_gen.generate(ast, dir, "period", ctx));
    ASSERT_TRUE(c_gen.generate(ast, dir, "period", ctx));

    const std::string cpp_header = readFile(dir + "/period.h");
    const std::string cpp_source = readFile(dir + "/period.cpp");
    const std::string c_header = readFile(dir + "/period_c.h");
    const std::string c_source = readFile(dir + "/period.c");
    EXPECT_NE(cpp_header.find("typedef std::function<void(const TemperatureUpdateUpdate&)> TemperatureUpdateCallback;"),
              std::string::npos);
    EXPECT_NE(cpp_header.find("int PublishTemperatureUpdate(const TemperatureUpdate& value);"),
              std::string::npos);
    EXPECT_NE(cpp_header.find("int RemoveTemperatureUpdate();"), std::string::npos);
    EXPECT_NE(cpp_header.find("void SubscribeTemperatureUpdate(const TemperatureUpdateCallback& callback);"),
              std::string::npos);
    EXPECT_NE(cpp_header.find("void UnsubscribeTemperatureUpdate();"), std::string::npos);
    EXPECT_NE(cpp_source.find("declarePublishedTopic(\"TemperatureUpdate\", s_TemperatureUpdate_topic_idl_hash, 250u);"),
              std::string::npos);
    EXPECT_NE(cpp_source.find("this->runtime()->publishTopicKey(\"TemperatureUpdate\", ::demo::s_TemperatureUpdate_topic_idl_hash"),
              std::string::npos);
    EXPECT_NE(cpp_source.find("void SensorProxy::SubscribeTemperatureUpdate(const TemperatureUpdateCallback& callback)"),
              std::string::npos);
    EXPECT_NE(cpp_source.find("runtime_.subscribeTopicKey("), std::string::npos);
    EXPECT_NE(cpp_source.find("out.version = update.version;"), std::string::npos);
    EXPECT_EQ(cpp_header.find("TopicCallbackMode"), std::string::npos);
    EXPECT_EQ(cpp_source.find("BroadcastTemperatureUpdate"), std::string::npos);
    EXPECT_NE(c_header.find("typedef struct demo_TemperatureUpdateUpdate {"), std::string::npos);
    EXPECT_NE(c_header.find("demo_TemperatureUpdate_update_cb"), std::string::npos);
    EXPECT_NE(c_header.find("int demo_Sensor_publish_temperature_update(omni_runtime_t* _omni_runtime, const demo_TemperatureUpdate* _omni_value);"),
              std::string::npos);
    EXPECT_NE(c_header.find("int demo_Sensor_remove_temperature_update(omni_runtime_t* _omni_runtime);"),
              std::string::npos);
    EXPECT_NE(c_header.find("demo_Sensor_proxy_subscribe_temperature_update(demo_Sensor_proxy* p, demo_TemperatureUpdate_update_cb callback, void* user_data);"),
              std::string::npos);
    EXPECT_EQ(c_header.find("omni_topic_callback_mode_t"), std::string::npos);
    EXPECT_NE(c_source.find("omni_service_add_topic(svc, \"TemperatureUpdate\", 0x"),
              std::string::npos);
    EXPECT_NE(c_source.find("u, 250u);"), std::string::npos);
    EXPECT_NE(c_source.find("omni_runtime_publish_topic_key(_omni_runtime, \"TemperatureUpdate\", demo_TemperatureUpdate_TOPIC_IDL_HASH"),
              std::string::npos);
    EXPECT_NE(c_source.find("omni_runtime_subscribe_topic_key_for_service(p->runtime, \"Sensor\", \"TemperatureUpdate\""),
              std::string::npos);
    EXPECT_EQ(c_source.find("broadcast_temperature_update"), std::string::npos);
}

TEST(IdlCompilerTest, ParserTopicKeyedByUint32AndUint64) {
    const std::string src =
        "package demo;\n"
        "topic SensorSnapshot { int32 temperature_c; }\n"
        "topic GunStatus keyed by uint32 gun_id { int32 power_w; }\n"
        "topic DeviceStatus keyed by uint64 device_id { int32 online; }\n";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(src, ast, ctx, error)) << error;
    ASSERT_EQ(ast.topics.size(), 3u);

    EXPECT_EQ(ast.topics[0].key_type, TYPE_VOID);
    EXPECT_TRUE(ast.topics[0].key_name.empty());
    EXPECT_EQ(ast.topics[0].fields.size(), 1u);

    EXPECT_EQ(ast.topics[1].key_type, TYPE_UINT32);
    EXPECT_EQ(ast.topics[1].key_name, "gun_id");
    ASSERT_EQ(ast.topics[1].fields.size(), 1u);
    EXPECT_EQ(ast.topics[1].fields[0].name, "power_w");

    EXPECT_EQ(ast.topics[2].key_type, TYPE_UINT64);
    EXPECT_EQ(ast.topics[2].key_name, "device_id");
    ASSERT_EQ(ast.topics[2].fields.size(), 1u);
    EXPECT_EQ(ast.topics[2].fields[0].name, "online");
}

TEST(IdlCompilerTest, SemanticRejectsInvalidTopicKeys) {
    const char* bad_sources[] = {
        "package demo; topic T keyed by int32 id { int32 x; }",
        "package demo; topic T keyed by string id { int32 x; }",
        "package demo; topic T keyed by uint32 { int32 x; }",
        "package demo; topic T keyed by uint32 service { int32 x; }",
        "package demo; topic T keyed by uint32 version { int32 x; }",
        "package demo; topic T keyed by uint32 value { int32 x; }",
        "package demo; topic T keyed by uint32 flags { int32 x; }",
        "package demo; topic T keyed by uint32 publisher_service { int32 x; }",
        "package demo; topic T keyed by uint32 instance_id { int32 x; }",
        "package demo; topic T keyed by uint32 TUpdate { int32 x; }",
        "package demo; topic T keyed by uint32 NULL { int32 x; }",
        "package demo; topic T keyed by uint32 omni_impl { int32 x; }",
        "package demo; topic T keyed by uint32 OMNI_TOPIC_FLAG_RESET { int32 x; }",
        "package demo; topic T keyed by uint32 demo_T_TOPIC_ID { int32 x; }",
        "package demo; topic T keyed by uint32 demo_T_TOPIC_IDL_HASH { int32 x; }",
        "package demo; topic A { int32 a; } topic B keyed by uint32 demo_A_TOPIC_ID { int32 b; }",
        "package demo; topic T keyed by uint32 nullptr { int32 x; }",
        "package demo; topic T keyed by uint32 __reserved { int32 x; }",
        "package demo; topic T keyed by uint32 UINT32_MAX { int32 x; }",
        "package demo; topic T keyed by uint32 and { int32 x; }",
        "package demo; topic T keyed by uint32 and_eq { int32 x; }",
        "package demo; topic T keyed by uint32 bitand { int32 x; }",
        "package demo; topic T keyed by uint32 bitor { int32 x; }",
        "package demo; topic T keyed by uint32 compl { int32 x; }",
        "package demo; topic T keyed by uint32 not { int32 x; }",
        "package demo; topic T keyed by uint32 not_eq { int32 x; }",
        "package demo; topic T keyed by uint32 or { int32 x; }",
        "package demo; topic T keyed by uint32 or_eq { int32 x; }",
        "package demo; topic T keyed by uint32 xor { int32 x; }",
        "package demo; topic T keyed by uint32 xor_eq { int32 x; }"
    };
    for (size_t i = 0; i < sizeof(bad_sources) / sizeof(bad_sources[0]); ++i) {
        AstFile ast;
        ParseContext ctx;
        std::string error;
        EXPECT_FALSE(parseAndValidate(bad_sources[i], ast, ctx, error))
            << "bad keyed topic index " << i;
        EXPECT_FALSE(error.empty()) << "bad keyed topic index " << i;
    }
}

TEST(IdlCompilerTest, CodegenKeyNamesDoNotCollideWithGeneratedIdentifiers) {
    const std::string src =
        "package demo;\n"
        "topic runtime keyed by uint32 runtime { int32 a; }\n"
        "topic Buf keyed by uint32 buf { int32 b; }\n"
        "topic TopicOmni keyed by uint32 omnibinder { int32 c; }\n"
        "topic Shadow keyed by uint32 s_Shadow_topic_idl_hash { int32 d; }\n"
        "topic UppercaseId keyed by uint32 ID { int32 e; }\n"
        "service KeyNameSvc {\n"
        "    int32 Ping();\n"
        "    publishes runtime;\n"
        "    publishes Buf;\n"
        "    publishes TopicOmni;\n"
        "    publishes Shadow;\n"
        "    publishes UppercaseId;\n"
        "}";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(src, ast, ctx, error)) << error;

    const std::string dir = "/tmp/omni-idlc_test_codegen_key_names";
    removeTree(dir);
    ensureDir(dir);
    CppCodeGen cpp_gen;
    CCodeGen c_gen;
    ASSERT_TRUE(cpp_gen.generate(ast, dir, "key_names", ctx));
    ASSERT_TRUE(c_gen.generate(ast, dir, "key_names", ctx));

    const std::string cpp_h = readFile(dir + "/key_names.h");
    const std::string cpp_c = readFile(dir + "/key_names.cpp");
    const std::string c_h = readFile(dir + "/key_names_c.h");
    const std::string c_c = readFile(dir + "/key_names.c");
    EXPECT_NE(cpp_h.find("::demo::runtime value;"), std::string::npos);
    EXPECT_NE(cpp_h.find("std::uint32_t ID;"), std::string::npos);
    EXPECT_NE(cpp_h.find("std::string instance_id;"), std::string::npos);
    EXPECT_NE(c_h.find("const char* publisher_service;"), std::string::npos);
    EXPECT_NE(c_h.find("const char* instance_id;"), std::string::npos);
    EXPECT_NE(cpp_c.find("this->runtime()->publishTopicKey"), std::string::npos);
    EXPECT_NE(cpp_c.find("publishTopicKey(\"Shadow\", ::demo::s_Shadow_topic_idl_hash, static_cast<uint64_t>(s_Shadow_topic_idl_hash)"),
              std::string::npos);
    EXPECT_NE(c_c.find("_omni_runtime"), std::string::npos);

#if defined(OMNI_SOURCE_DIR) && defined(OMNI_TEST_CXX) && defined(OMNI_TEST_CC)
    const std::string cpp_cmd = std::string(OMNI_TEST_CXX) +
        " -std=c++11 -Wall -Wextra -Wpedantic -Werror -I \"" + OMNI_SOURCE_DIR +
        "/include\" -I \"" + dir + "\" -c \"" + dir + "/key_names.cpp\" -o \"" + dir + "/key_names.o\"";
    ASSERT_EQ(system(cpp_cmd.c_str()), 0) << cpp_cmd;
    const std::string c_cmd = std::string(OMNI_TEST_CC) +
        " -std=c11 -Wall -Wextra -Wpedantic -Werror -I \"" + OMNI_SOURCE_DIR +
        "/include\" -I \"" + dir + "\" -c \"" + dir + "/key_names.c\" -o \"" + dir + "/key_names_c.o\"";
    ASSERT_EQ(system(c_cmd.c_str()), 0) << c_cmd;
#endif
}

TEST(IdlCompilerTest, TopicHashIncludesKeyModeAndKeyTypeButNotKeyName) {
    const std::string unkeyed = "package demo; topic T { int32 x; }";
    const std::string keyed32_a =
        "package demo; topic T keyed by uint32 gun_id { int32 x; }";
    const std::string keyed32_b =
        "package demo; topic T keyed by uint32 slot { int32 x; }";
    const std::string keyed64 =
        "package demo; topic T keyed by uint64 gun_id { int32 x; }";

    AstFile ast_unkeyed, ast_32a, ast_32b, ast_64;
    ParseContext ctx_unkeyed, ctx_32a, ctx_32b, ctx_64;
    std::string error;
    ASSERT_TRUE(parseAndValidate(unkeyed, ast_unkeyed, ctx_unkeyed, error)) << error;
    ASSERT_TRUE(parseAndValidate(keyed32_a, ast_32a, ctx_32a, error)) << error;
    ASSERT_TRUE(parseAndValidate(keyed32_b, ast_32b, ctx_32b, error)) << error;
    ASSERT_TRUE(parseAndValidate(keyed64, ast_64, ctx_64, error)) << error;

    const uint32_t h_unkeyed = computeTopicHash(ast_unkeyed.topics[0], ast_unkeyed, ctx_unkeyed);
    const uint32_t h_32a = computeTopicHash(ast_32a.topics[0], ast_32a, ctx_32a);
    const uint32_t h_32b = computeTopicHash(ast_32b.topics[0], ast_32b, ctx_32b);
    const uint32_t h_64 = computeTopicHash(ast_64.topics[0], ast_64, ctx_64);
    EXPECT_NE(h_unkeyed, h_32a);
    EXPECT_NE(h_unkeyed, h_64);
    EXPECT_NE(h_32a, h_64);
    EXPECT_EQ(h_32a, h_32b) << "key parameter name must not affect the topic hash";
}

TEST(IdlCompilerTest, CodegenKeyedAndUnkeyedTopicsCompile) {
    const std::string src =
        "package demo;\n"
        "topic SensorSnapshot { int32 temperature_c; }\n"
        "topic GunStatus keyed by uint32 gun_id { int32 power_w; }\n"
        "topic DeviceStatus keyed by uint64 device_id { int32 online; }\n"
        "service Charger {\n"
        "    int32 Ping(int32 input);\n"
        "    publishes GunStatus period 100;\n"
        "    publishes SensorSnapshot;\n"
        "    publishes DeviceStatus;\n"
        "}";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(src, ast, ctx, error)) << error;

    const std::string dir = "/tmp/omni-idlc_test_codegen_keyed_topics";
    removeTree(dir);
    ensureDir(dir);
    CppCodeGen cpp_gen;
    CCodeGen c_gen;
    ASSERT_TRUE(cpp_gen.generate(ast, dir, "keyed", ctx));
    ASSERT_TRUE(c_gen.generate(ast, dir, "keyed", ctx));

    const std::string cpp_h = readFile(dir + "/keyed.h");
    const std::string cpp_c = readFile(dir + "/keyed.cpp");
    const std::string c_h = readFile(dir + "/keyed_c.h");
    const std::string c_c = readFile(dir + "/keyed.c");

    EXPECT_NE(cpp_h.find("std::uint32_t gun_id;"), std::string::npos);
    EXPECT_NE(cpp_h.find("std::uint64_t device_id;"), std::string::npos);
    EXPECT_NE(cpp_h.find("int PublishGunStatus(std::uint32_t gun_id, const GunStatus& value);"),
              std::string::npos);
    EXPECT_NE(cpp_h.find("int RemoveGunStatus(std::uint32_t gun_id);"), std::string::npos);
    EXPECT_NE(cpp_h.find("int PublishSensorSnapshot(const SensorSnapshot& value);"),
              std::string::npos);
    EXPECT_NE(cpp_h.find("void SubscribeGunStatus(const GunStatusCallback& callback);"),
              std::string::npos);
    EXPECT_NE(cpp_c.find("static_cast<uint64_t>(gun_id)"), std::string::npos);
    EXPECT_NE(cpp_c.find("static_cast<std::uint64_t>(update.key)"), std::string::npos);
    EXPECT_EQ(cpp_h.find("WithSource"), std::string::npos);
    EXPECT_EQ(cpp_h.find("TopicCallbackMode"), std::string::npos);

    EXPECT_NE(c_h.find("typedef struct demo_GunStatusUpdate {"), std::string::npos);
    EXPECT_NE(c_h.find("uint32_t gun_id;"), std::string::npos);
    EXPECT_NE(c_h.find("uint64_t device_id;"), std::string::npos);
    EXPECT_NE(c_h.find("int demo_Charger_publish_gun_status(omni_runtime_t* _omni_runtime, uint32_t _omni_key, const demo_GunStatus* _omni_value);"),
              std::string::npos);
    EXPECT_NE(c_h.find("int demo_Charger_remove_gun_status(omni_runtime_t* _omni_runtime, uint32_t _omni_key);"),
              std::string::npos);
    EXPECT_NE(c_h.find("int demo_Charger_publish_sensor_snapshot(omni_runtime_t* _omni_runtime, const demo_SensorSnapshot* _omni_value);"),
              std::string::npos);
    EXPECT_NE(c_c.find("omni_runtime_publish_topic_key(_omni_runtime, \"GunStatus\", demo_GunStatus_TOPIC_IDL_HASH"),
              std::string::npos);
    EXPECT_NE(c_c.find("omni_runtime_subscribe_topic_key_for_service(p->runtime, \"Charger\", \"GunStatus\""),
              std::string::npos);
    EXPECT_EQ(c_h.find("omni_topic_callback_mode_t"), std::string::npos);

#if defined(OMNI_SOURCE_DIR) && defined(OMNI_TEST_CXX) && defined(OMNI_TEST_CC)
    const std::string cpp_cmd = std::string(OMNI_TEST_CXX) +
        " -std=c++11 -Wall -Wextra -Wpedantic -Werror -I \"" + OMNI_SOURCE_DIR +
        "/include\" -I \"" + dir + "\" -c \"" + dir + "/keyed.cpp\" -o \"" + dir + "/keyed.o\"";
    ASSERT_EQ(system(cpp_cmd.c_str()), 0) << cpp_cmd;
    const std::string c_cmd = std::string(OMNI_TEST_CC) +
        " -std=c11 -Wall -Wextra -Wpedantic -Werror -I \"" + OMNI_SOURCE_DIR +
        "/include\" -I \"" + dir + "\" -c \"" + dir + "/keyed.c\" -o \"" + dir + "/keyed_c.o\"";
    ASSERT_EQ(system(c_cmd.c_str()), 0) << c_cmd;
#endif
}

// ============================================================
// enum / tagged union
// ============================================================

TEST(IdlCompilerTest, ParserEnumAndUnionSyntax) {
    const std::string source =
        "package demo;\n"
        "enum Mode : uint8 {\n"
        "    OFFLINE = 0,\n"
        "    ONLINE,\n"
        "    FAULT = 5,\n"
        "};\n"
        "enum Signed : int16 { NEG = -2, NEXT, ZERO = 0 }\n"
        "enum DefaultBase { FIRST = 0, SECOND }\n"
        "enum PayloadTag : uint8 {\n"
        "    PAYLOAD_UNSET = 0,\n"
        "    PAYLOAD_CODE = 1,\n"
        "    PAYLOAD_TEXT = 2,\n"
        "}\n"
        "union Payload : PayloadTag {\n"
        "    int32 code = PAYLOAD_CODE;\n"
        "    string text = PAYLOAD_TEXT;\n"
        "}\n";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(source, ast, ctx, error)) << error;
    ASSERT_EQ(ast.enums.size(), 4u);
    ASSERT_EQ(ast.enums[0].name, "Mode");
    ASSERT_EQ(ast.enums[0].underlying, TYPE_UINT8);
    ASSERT_EQ(ast.enums[0].values.size(), 3u);
    EXPECT_EQ(ast.enums[0].values[0].value, 0);
    EXPECT_EQ(ast.enums[0].values[1].value, 1);
    EXPECT_EQ(ast.enums[0].values[2].value, 5);
    EXPECT_EQ(ast.enums[1].underlying, TYPE_INT16);
    EXPECT_EQ(ast.enums[1].values[0].value, -2);
    EXPECT_EQ(ast.enums[1].values[1].value, -1);
    EXPECT_EQ(ast.enums[1].values[2].value, 0);
    EXPECT_EQ(ast.enums[2].underlying, TYPE_INT32);
    ASSERT_EQ(ast.unions.size(), 1u);
    EXPECT_EQ(ast.unions[0].tag_enum.custom_name, "PayloadTag");
    ASSERT_EQ(ast.unions[0].branches.size(), 2u);
    EXPECT_EQ(ast.unions[0].branches[0].tag_value, 1);
    EXPECT_EQ(ast.unions[0].branches[1].tag_value, 2);
}

TEST(IdlCompilerTest, SemanticRejectsInvalidEnumAndUnionDeclarations) {
    struct Case { const char* source; const char* needle; };
    const Case cases[] = {
        { "package demo; enum E { }", "at least one value" },
        { "package demo; enum E : int64 { A = 0 }", "Expected enum underlying type" },
        { "package demo; enum E { A = 1, A = 2 }", "duplicate value name" },
        { "package demo; enum E { A = 1, B = 1 }", "duplicate value" },
        { "package demo; enum E : uint8 { A = -1 }", "out of range" },
        { "package demo; enum E : uint8 { A = 255, B }", "out of range" },
        { "package demo; enum E { true = 0 }", "non-keyword identifier" },
        { "package demo; union U : Missing { int32 a = A; }", "unknown enum" },
        { "package demo; struct E { int32 x; } union U : E { int32 a = A; }", "is not an enum" },
        { "package demo; enum T { A = 1 } union U : T { int32 a = A; }", "no value 0 member" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { int32 a = 1; }", "enum member identifier" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { int32 a = B; }", "is not a member" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { int32 a = Other.A; }", "does not refer to bound enum" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { int32 a = demo.T.other.A; }", "too long" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { int32 a = U; }", "reserved for Unset" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { int32 a = A; int32 b = A; }", "duplicate branch tag value" },
        { "package demo; enum T { U = 0, A = 1, B = 2 } union U : T { int32 a = A; int32 a = B; }", "duplicate branch name" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { void a = A; }", "cannot use void" },
        { "package demo; enum T { U = 0, A = 1 } service S { int32 f(); } union U : T { S a = A; }", "non-struct type" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { int32 tag_ = A; }", "reserved or invalid" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { int32 storage_ = A; }", "reserved or invalid" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { int32 destroy_at = A; }", "reserved or invalid" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { }", "at least one branch" },
        { "package demo; struct A { U u; } enum T { U = 0, A = 1 } union U : T { A a = A; }", "cycle" },
        { "package demo; enum T { U = 0, A = 1 } union U : T { U a = A; }", "cycle" }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        AstFile ast;
        ParseContext ctx;
        std::string error;
        EXPECT_FALSE(parseAndValidate(cases[i].source, ast, ctx, error)) << cases[i].source;
        EXPECT_NE(error.find(cases[i].needle), std::string::npos)
            << "case " << i << ": " << error;
    }
}

TEST(IdlCompilerTest, SemanticAllowsArrayOfUnionAndNestedUnionButRejectsArrayCycleOnlyWhenByValue) {
    const std::string source =
        "package demo;\n"
        "enum T : uint8 { UNSET = 0, ONE = 1, TWO = 2 }\n"
        "union Leaf : T { int32 value = ONE; }\n"
        "union Holder : T { array<Leaf> leaves = ONE; array<array<Leaf>> matrix = TWO; }\n"
        "struct Box { Leaf leaf; Holder holder; array<Holder> holders; array<Leaf> leaves; }\n"
        "topic Event { Box box; Holder holder; }\n"
        "service Api { Holder exchange(Holder input); Leaf leaf(); array<Holder> holders(); }\n";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(source, ast, ctx, error)) << error;
    ASSERT_EQ(ast.unions.size(), 2u);
    ASSERT_EQ(ast.structs.size(), 1u);
    EXPECT_EQ(ast.structs[0].fields[0].type.custom_kind, CUSTOM_UNION);
    EXPECT_EQ(ast.structs[0].fields[2].type.element_type->custom_kind, CUSTOM_UNION);
    EXPECT_EQ(ast.services[0].methods[0].return_type.custom_kind, CUSTOM_UNION);
    EXPECT_EQ(ast.services[0].methods[2].return_type.element_type->custom_kind, CUSTOM_UNION);
}

TEST(IdlCompilerTest, ParserAcceptsQualifiedUnionTags) {
    const std::string source =
        "package demo;\n"
        "enum T : uint8 { U = 0, A = 1, B = 2, C = 3 }\n"
        "union U : T {\n"
        "    int32 a = T.A;\n"
        "    int32 b = demo.T.B;\n"
        "    int32 c = demo.C;\n"
        "}\n";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(source, ast, ctx, error)) << error;
    ASSERT_EQ(ast.unions.size(), 1u);
    ASSERT_EQ(ast.unions[0].branches.size(), 3u);
    EXPECT_EQ(ast.unions[0].branches[0].tag_qualifier, "T");
    EXPECT_EQ(ast.unions[0].branches[0].tag_member, "A");
    EXPECT_EQ(ast.unions[0].branches[0].tag_value, 1);
    EXPECT_EQ(ast.unions[0].branches[1].tag_qualifier, "demo.T");
    EXPECT_EQ(ast.unions[0].branches[1].tag_member, "B");
    EXPECT_EQ(ast.unions[0].branches[1].tag_value, 2);
    EXPECT_EQ(ast.unions[0].branches[2].tag_qualifier, "demo");
    EXPECT_EQ(ast.unions[0].branches[2].tag_member, "C");
    EXPECT_EQ(ast.unions[0].branches[2].tag_value, 3);
}

TEST(IdlCompilerTest, SemanticRejectsCEnumConstantNameCollisions) {
    const char* cases[] = {
        "package demo; enum A_B : uint8 { C = 0 } enum A : uint8 { ZERO = 0, B_C = 1 }",
        "package demo; enum Mode : uint8 { A = 0 } enum MODE : uint8 { ZERO = 0, A = 1 }"
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        AstFile ast;
        ParseContext ctx;
        std::string error;
        EXPECT_FALSE(parseAndValidate(cases[i], ast, ctx, error)) << cases[i];
        EXPECT_NE(error.find("C enum constant name collision"), std::string::npos) << error;
    }
}

TEST(IdlCompilerTest, SemanticEnumUnionMultiFileImportClosureAndVisibility) {
    const std::string dir = "/tmp/omni-idlc_test_enum_union_files";
    removeTree(dir);
    ensureDir(dir);
    writeTextFile(dir + "/a_tag.bidl",
        "package demo;\n"
        "enum ATag : uint8 { A_ZERO = 0, A_ONE = 1 }\n");
    writeTextFile(dir + "/b_type.bidl",
        "package demo;\n"
        "import \"a_tag.bidl\";\n"
        "union BData : ATag { int32 value = A_ONE; }\n");
    writeTextFile(dir + "/common.bidl",
        "package common;\n"
        "enum RemoteTag : uint8 { REMOTE_ZERO = 0, REMOTE_DATA = 1 }\n"
        "struct Data { int32 x; }\n");
    writeTextFile(dir + "/holder.bidl",
        "package demo;\n"
        "import \"a_tag.bidl\";\n"
        "import \"b_type.bidl\";\n"
        "import \"common.bidl\";\n"
        "union RemoteU : common.RemoteTag { common.Data data = common.RemoteTag.REMOTE_DATA; }\n"
        "struct Holder { ATag tag; BData data; RemoteU remote; array<BData> list; }\n");
    writeTextFile(dir + "/good.bidl",
        "package demo;\n"
        "import \"a_tag.bidl\";\n"
        "import \"b_type.bidl\";\n"
        "union Good : ATag { BData data = A_ONE; }\n");
    writeTextFile(dir + "/entry_good.bidl",
        "package demo;\n"
        "import \"holder.bidl\";\n"
        "import \"good.bidl\";\n");

    {
        ParseContext ctx;
        AstFile ast;
        ASSERT_TRUE(parseSourceFile(dir + "/entry_good.bidl", ctx, ast));
        std::string error;
        ASSERT_TRUE(validateSemantics(ast, ctx, error)) << error;
        ASSERT_EQ(ctx.loaded_packages["demo"].enums.size(), 1u);
        ASSERT_EQ(ctx.loaded_packages["demo"].unions.size(), 3u);
        bool found_remote = false;
        for (size_t i = 0; i < ctx.loaded_packages["demo"].unions.size(); ++i) {
            const UnionDef& un = ctx.loaded_packages["demo"].unions[i];
            if (un.name == "RemoteU") {
                found_remote = true;
                ASSERT_EQ(un.branches.size(), 1u);
                EXPECT_EQ(un.branches[0].tag_qualifier, "common.RemoteTag");
                EXPECT_EQ(un.branches[0].tag_value, 1);
            }
        }
        EXPECT_TRUE(found_remote);
    }

    // 绑定 enum 来自未 import 的同包文件：文件级可见性必须拒绝
    writeTextFile(dir + "/leak_tag.bidl",
        "package demo;\n"
        "union LeakTag : ATag { int32 value = A_ONE; }\n");
    writeTextFile(dir + "/entry_leak_tag.bidl",
        "package demo;\n"
        "import \"a_tag.bidl\";\n"
        "import \"leak_tag.bidl\";\n");
    {
        ParseContext ctx;
        AstFile ast;
        ASSERT_TRUE(parseSourceFile(dir + "/entry_leak_tag.bidl", ctx, ast));
        std::string error;
        ASSERT_FALSE(validateSemantics(ast, ctx, error));
        EXPECT_NE(error.find("without importing it"), std::string::npos) << error;
        EXPECT_NE(error.find("bound enum"), std::string::npos) << error;
    }

    // 分支类型来自未 import 的同包文件：文件级可见性必须拒绝
    writeTextFile(dir + "/leak_branch.bidl",
        "package demo;\n"
        "import \"a_tag.bidl\";\n"
        "union LeakBranch : ATag { BData data = A_ONE; }\n");
    writeTextFile(dir + "/entry_leak_branch.bidl",
        "package demo;\n"
        "import \"a_tag.bidl\";\n"
        "import \"b_type.bidl\";\n"
        "import \"leak_branch.bidl\";\n");
    {
        ParseContext ctx;
        AstFile ast;
        ASSERT_TRUE(parseSourceFile(dir + "/entry_leak_branch.bidl", ctx, ast));
        std::string error;
        ASSERT_FALSE(validateSemantics(ast, ctx, error));
        EXPECT_NE(error.find("without importing it"), std::string::npos) << error;
        EXPECT_NE(error.find("branch 'data'"), std::string::npos) << error;
    }
    removeTree(dir);
}

TEST(IdlCompilerTest, EnumUnionTypeHashSemantics) {
    const std::string enum_v1 =
        "package demo; enum E : uint8 { ZERO = 0, ONE = 1 } "
        "enum T : uint8 { U = 0, A = 1, B = 2 } "
        "union U : T { int32 code = A; string text = B; } "
        "topic Event { E e; U u; }";
    const std::string enum_added =
        "package demo; enum E : uint8 { ZERO = 0, ONE = 1, EXTRA = 7 } "
        "enum T : uint8 { U = 0, A = 1, B = 2 } "
        "union U : T { int32 code = A; string text = B; } "
        "topic Event { E e; U u; }";
    const std::string enum_underlying_changed =
        "package demo; enum E : uint16 { ZERO = 0, ONE = 1 } "
        "enum T : uint8 { U = 0, A = 1, B = 2 } "
        "union U : T { int32 code = A; string text = B; } "
        "topic Event { E e; U u; }";
    const std::string union_tag_changed =
        "package demo; enum E : uint8 { ZERO = 0, ONE = 1 } "
        "enum T : uint8 { U = 0, A = 1, B = 3 } "
        "union U : T { int32 code = A; string text = B; } "
        "topic Event { E e; U u; }";
    const std::string union_branch_name_changed =
        "package demo; enum E : uint8 { ZERO = 0, ONE = 1 } "
        "enum T : uint8 { U = 0, A = 1, B = 2 } "
        "union U : T { int32 code = A; string renamed = B; } "
        "topic Event { E e; U u; }";
    const std::string union_bound_enum_changed =
        "package demo; enum E : uint8 { ZERO = 0, ONE = 1 } "
        "enum T : uint16 { U = 0, A = 1, B = 2 } "
        "union U : T { int32 code = A; string text = B; } "
        "topic Event { E e; U u; }";

    auto hashOf = [](const std::string& src, uint32_t& enum_hash, uint32_t& topic_hash,
                     std::string& error) -> bool {
        AstFile ast;
        ParseContext ctx;
        if (!parseAndValidate(src, ast, ctx, error)) return false;
        std::set<std::string> visited;
        enum_hash = hashTypeRef(ast.topics[0].fields[0].type, ast, ctx, visited);
        topic_hash = computeTopicHash(ast.topics[0], ast, ctx);
        return true;
    };
    uint32_t e1 = 0, t1 = 0, e2 = 0, t2 = 0;
    std::string err;
    ASSERT_TRUE(hashOf(enum_v1, e1, t1, err)) << err;
    ASSERT_TRUE(hashOf(enum_added, e2, t2, err)) << err;
    EXPECT_EQ(e1, e2);
    EXPECT_EQ(t1, t2);
    ASSERT_TRUE(hashOf(enum_underlying_changed, e2, t2, err)) << err;
    EXPECT_NE(e1, e2);
    EXPECT_NE(t1, t2);
    ASSERT_TRUE(hashOf(union_tag_changed, e2, t2, err)) << err;
    EXPECT_NE(t1, t2);
    ASSERT_TRUE(hashOf(union_branch_name_changed, e2, t2, err)) << err;
    EXPECT_NE(t1, t2);
    ASSERT_TRUE(hashOf(union_bound_enum_changed, e2, t2, err)) << err;
    EXPECT_NE(t1, t2);
}

TEST(IdlCompilerTest, CodegenCppAndCEnumUnionPatterns) {
    const std::string source =
        "package demo;\n"
        "enum Mode : uint8 { OFFLINE = 0, ONLINE, FAULT = 5 }\n"
        "enum PayloadTag : uint8 {\n"
        "    PAYLOAD_UNSET = 0, PAYLOAD_CODE = 1, PAYLOAD_TEXT = 2,\n"
        "    PAYLOAD_BLOB = 3, PAYLOAD_MODES = 4, PAYLOAD_DATA = 5,\n"
        "    PAYLOAD_PAYLOAD = 6\n"
        "}\n"
        "struct SensorData { int32 sensor_id; Mode mode; }\n"
        "union Payload : PayloadTag {\n"
        "    int32 code = PAYLOAD_CODE;\n"
        "    string text = PAYLOAD_TEXT;\n"
        "    bytes blob = PAYLOAD_BLOB;\n"
        "    array<Mode> modes = PAYLOAD_MODES;\n"
        "    SensorData data = PAYLOAD_DATA;\n"
        "}\n"
        "union Outer : PayloadTag { Payload payload = PAYLOAD_PAYLOAD; }\n"
        "struct Envelope { Payload payload; Mode mode; array<Payload> payloads; }\n"
        "topic Status { Payload payload; Mode mode; }\n"
        "service Echo {\n"
        "    Payload echo(Payload value);\n"
        "    Mode getMode(Mode value);\n"
        "    array<Payload> list(array<Payload> values);\n"
        "}\n";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(source, ast, ctx, error)) << error;

    const std::string dir = "/tmp/omni-idlc_test_codegen_enum_union";
    removeTree(dir);
    ensureDir(dir);
    CppCodeGen cpp_gen;
    CCodeGen c_gen;
    ASSERT_TRUE(cpp_gen.generate(ast, dir, "eu", ctx));
    ASSERT_TRUE(c_gen.generate(ast, dir, "eu", ctx));

    const std::string cpp_h = readFile(dir + "/eu.h");
    const std::string cpp_c = readFile(dir + "/eu.cpp");
    const std::string c_h = readFile(dir + "/eu_c.h");
    const std::string c_c = readFile(dir + "/eu.c");

    EXPECT_NE(cpp_h.find("enum class Mode : std::uint8_t {"), std::string::npos);
    EXPECT_NE(cpp_h.find("OFFLINE = 0"), std::string::npos);
    EXPECT_NE(cpp_h.find("ONLINE = 1"), std::string::npos);
    EXPECT_NE(cpp_h.find("FAULT = 5"), std::string::npos);
    EXPECT_NE(cpp_h.find("class Payload {"), std::string::npos);
    EXPECT_NE(cpp_h.find("using Tag = ::demo::PayloadTag;"), std::string::npos);
    EXPECT_NE(cpp_h.find("int32_t* get_code() noexcept"), std::string::npos);
    EXPECT_NE(cpp_h.find("const std::string* get_text() const noexcept"), std::string::npos);
    EXPECT_NE(cpp_h.find("std::aligned_storage<"), std::string::npos);
    EXPECT_NE(cpp_h.find("Payload(const Payload& other);"), std::string::npos);
    EXPECT_NE(cpp_h.find("Payload(Payload&& other) noexcept;"), std::string::npos);
    EXPECT_NE(cpp_h.find("Payload& operator=(const Payload& other);"), std::string::npos);
    EXPECT_NE(cpp_h.find("void set_text(std::string value);"), std::string::npos);
    EXPECT_NE(cpp_h.find("std::string& emplace_text();"), std::string::npos);
    EXPECT_EQ(cpp_h.find("std::string& text();"), std::string::npos);
    EXPECT_NE(cpp_h.find("bool is_code() const noexcept"), std::string::npos);
    EXPECT_NE(cpp_h.find("bool serialize(omnibinder::Buffer& buf) const;"), std::string::npos);
    EXPECT_NE(cpp_h.find("bool deserialize(omnibinder::Buffer& buf);"), std::string::npos);
    EXPECT_LT(cpp_h.find("class Payload {"), cpp_h.find("struct Envelope {"));

    EXPECT_NE(cpp_c.find("Payload::Payload(const Payload& other)"), std::string::npos);
    EXPECT_NE(cpp_c.find("Payload::Payload(Payload&& other) noexcept"), std::string::npos);
    EXPECT_NE(cpp_c.find("destroy_at<std::string>(&storage_)"), std::string::npos);
    EXPECT_NE(cpp_c.find("std::string& Payload::emplace_text()"), std::string::npos);
    EXPECT_NE(cpp_c.find("new (&storage_) std::string(std::move(value));"), std::string::npos);
    EXPECT_NE(cpp_c.find("const size_t start = buf.writePosition();"), std::string::npos);
    EXPECT_NE(cpp_c.find("buf.setWritePosition(start); return false;"), std::string::npos);
    EXPECT_NE(cpp_c.find("if (!buf.writeUint8(static_cast<std::uint8_t>(mode)))"), std::string::npos);
    EXPECT_NE(cpp_c.find("buf.tryReadUint8(enum_value_0)"), std::string::npos);
    EXPECT_NE(cpp_c.find("static_cast<std::uint8_t>(tag_)"), std::string::npos);
    EXPECT_NE(cpp_c.find("if (!buf.writeUint8(tag_value)) { buf.setWritePosition(start); return false; }"), std::string::npos);
    EXPECT_NE(cpp_c.find("if (!buf.tryReadUint8(tag_value)) return false;"), std::string::npos);
    EXPECT_NE(cpp_c.find("default: return false;"), std::string::npos);
    EXPECT_NE(cpp_c.find("enum_value_0"), std::string::npos);
    EXPECT_NE(cpp_c.find("case ::demo::PayloadTag::PAYLOAD_CODE:"), std::string::npos);

    EXPECT_NE(c_h.find("typedef uint8_t demo_Mode;"), std::string::npos);
    EXPECT_NE(c_h.find("DEMO_MODE_OFFLINE = 0,"), std::string::npos);
    EXPECT_NE(c_h.find("DEMO_PAYLOADTAG_PAYLOAD_BLOB = 3"), std::string::npos);
    EXPECT_NE(c_h.find("typedef struct demo_Payload {"), std::string::npos);
    EXPECT_NE(c_h.find("demo_PayloadTag tag;"), std::string::npos);
    EXPECT_NE(c_h.find("struct { uint8_t* data; uint32_t len; } blob;"), std::string::npos);
    EXPECT_NE(c_h.find("demo_demo_Mode_array modes;"), std::string::npos);
    EXPECT_NE(c_h.find("struct demo_SensorData data;"), std::string::npos);
    EXPECT_NE(c_h.find("void demo_Payload_set_text(demo_Payload* self, const char* value);"),
              std::string::npos);
    EXPECT_NE(c_h.find("int demo_Payload_serialize(const demo_Payload* self, omni_buffer_t* buf);"),
              std::string::npos);
    EXPECT_NE(c_h.find("const char* demo_Payload_tag_name(const demo_Payload* self);"),
              std::string::npos);
    EXPECT_NE(c_h.find("int demo_SensorData_copy(demo_SensorData* self, const demo_SensorData* other);"),
              std::string::npos);
    EXPECT_NE(c_h.find("int demo_Payload_copy(demo_Payload* self, const demo_Payload* other);"),
              std::string::npos);
    EXPECT_LT(c_h.find("typedef struct demo_Payload {"), c_h.find("typedef struct demo_Outer {"));
    EXPECT_NE(c_c.find("omni_strdup(value)"), std::string::npos);
    EXPECT_NE(c_c.find("omni_buffer_mark_error(buf, OMNI_ERR_SERIALIZE)"), std::string::npos);
    EXPECT_NE(c_c.find("demo_Payload_set_text"), std::string::npos);
    EXPECT_NE(c_c.find("case DEMO_PAYLOADTAG_PAYLOAD_DATA:"), std::string::npos);
    // 复合分支 setter 直接调用生成的 _copy，不依赖临时 Buffer/序列化。
    EXPECT_NE(c_c.find("demo_SensorData_copy(&tmp, value)"), std::string::npos);
    EXPECT_NE(c_c.find("self->value.data = tmp;"), std::string::npos);
    EXPECT_NE(c_c.find("int demo_SensorData_copy(demo_SensorData* self, const demo_SensorData* other)"),
              std::string::npos);
    EXPECT_NE(c_c.find("*self = *other;"), std::string::npos);
    EXPECT_NE(c_c.find("omni_buffer_set_write_position(buf, start);"), std::string::npos);
}

TEST(IdlCompilerTest, CodegenCppTagNamedTypesCompile) {
    struct Case {
        const char* source;
        const char* base;
        const char* needle;
        const char* absent;
    };
    const Case cases[] = {
        { "package demo; enum Tag : uint8 { UNSET = 0, VALUE = 1 } "
          "union Payload : Tag { int32 value = VALUE; }",
          "enum_tag", "using Tag = ::demo::Tag;", NULL },
        { "package demo; enum Kind : uint8 { UNSET = 0, VALUE = 1 } "
          "union Tag : Kind { int32 value = VALUE; }",
          "union_tag", "class Tag {", "using Tag =" }
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        AstFile ast;
        ParseContext ctx;
        std::string error;
        ASSERT_TRUE(parseAndValidate(cases[i].source, ast, ctx, error)) << error;
        const std::string dir = std::string("/tmp/omni-idlc_test_tag_names_") + cases[i].base;
        removeTree(dir);
        ensureDir(dir);
        CppCodeGen cpp_gen;
        CCodeGen c_gen;
        ASSERT_TRUE(cpp_gen.generate(ast, dir, cases[i].base, ctx));
        ASSERT_TRUE(c_gen.generate(ast, dir, cases[i].base, ctx));
        const std::string header = readFile(dir + "/" + cases[i].base + ".h");
        EXPECT_NE(header.find(cases[i].needle), std::string::npos);
        if (cases[i].absent != NULL) {
            EXPECT_EQ(header.find(cases[i].absent), std::string::npos);
        }
#if defined(OMNI_SOURCE_DIR) && defined(OMNI_TEST_CXX) && defined(OMNI_TEST_CC)
        const std::string cpp_cmd = std::string(OMNI_TEST_CXX) +
            " -std=c++11 -Wall -Wextra -Wpedantic -Werror -I \"" + OMNI_SOURCE_DIR +
            "/include\" -I \"" + dir + "\" -c \"" + dir + "/" + cases[i].base + ".cpp\" -o \"" +
            dir + "/" + cases[i].base + ".o\"";
        ASSERT_EQ(system(cpp_cmd.c_str()), 0) << cpp_cmd;
        const std::string c_cmd = std::string(OMNI_TEST_CC) +
            " -std=c11 -Wall -Wextra -Wpedantic -Werror -I \"" + OMNI_SOURCE_DIR +
            "/include\" -I \"" + dir + "\" -c \"" + dir + "/" + cases[i].base + ".c\" -o \"" +
            dir + "/" + cases[i].base + "_c.o\"";
        ASSERT_EQ(system(c_cmd.c_str()), 0) << c_cmd;
#endif
    }
}

TEST(IdlCompilerTest, CodegenOrdersArrayOnlyUnionAndStructDependencies) {
    const std::string source =
        "package demo;\n"
        "enum T : uint8 { UNSET = 0, ONE = 1 }\n"
        "union Payload : T { int32 value = ONE; }\n"
        "struct ViaArray { array<Payload> payloads; }\n"
        "struct ViaNestedArray { array<array<Payload>> payloads; }\n"
        "struct ViaStructArray { array<ViaArray> items; }\n";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(source, ast, ctx, error)) << error;

    const std::string dir = "/tmp/omni-idlc_test_codegen_array_only_order";
    removeTree(dir);
    ensureDir(dir);
    CppCodeGen cpp_gen;
    CCodeGen c_gen;
    ASSERT_TRUE(cpp_gen.generate(ast, dir, "array_only", ctx));
    ASSERT_TRUE(c_gen.generate(ast, dir, "array_only", ctx));
    const std::string cpp_h = readFile(dir + "/array_only.h");
    const std::string c_h = readFile(dir + "/array_only_c.h");

    // C++ 的 std::vector<Payload> 允许不完整元素类型：值类型前置声明必须
    // 先于只经数组引用 union 的 struct。
    ASSERT_NE(cpp_h.find("class Payload {"), std::string::npos);
    ASSERT_NE(cpp_h.find("struct ViaArray {"), std::string::npos);
    ASSERT_NE(cpp_h.find("class Payload;"), std::string::npos);
    ASSERT_NE(cpp_h.find("struct ViaArray;"), std::string::npos);
    ASSERT_NE(cpp_h.find("struct ViaNestedArray;"), std::string::npos);
    ASSERT_NE(cpp_h.find("struct ViaStructArray;"), std::string::npos);
    EXPECT_LT(cpp_h.find("class Payload;"), cpp_h.find("struct ViaArray {"));
    EXPECT_LT(cpp_h.find("class Payload;"), cpp_h.find("class Payload {"));
    EXPECT_LT(cpp_h.find("struct ViaArray;"), cpp_h.find("struct ViaArray {"));
    // C 的数组结构体是包含指针的独立类型，前置声明后无需完整元素定义。
    ASSERT_NE(c_h.find("typedef struct demo_Payload {"), std::string::npos);
    ASSERT_NE(c_h.find("typedef struct demo_ViaArray {"), std::string::npos);
    ASSERT_NE(c_h.find("struct demo_Payload;"), std::string::npos);
    ASSERT_NE(c_h.find("struct demo_ViaArray;"), std::string::npos);
    ASSERT_NE(c_h.find("struct demo_ViaNestedArray;"), std::string::npos);
    ASSERT_NE(c_h.find("struct demo_ViaStructArray;"), std::string::npos);
}

TEST(IdlCompilerTest, CodegenCEnumAllUnderlyingBoundariesArePedanticClean) {
    const std::string source =
        "package demo;\n"
        "enum I8 : int8 { I8_MIN = -128, I8_ZERO = 0, I8_MAX = 127 }\n"
        "enum U8 : uint8 { U8_ZERO = 0, U8_MAX = 255 }\n"
        "enum I16 : int16 { I16_MIN = -32768, I16_ZERO = 0, I16_MAX = 32767 }\n"
        "enum U16 : uint16 { U16_ZERO = 0, U16_MAX = 65535 }\n"
        "enum I32 : int32 { I32_MIN = -2147483648, I32_ZERO = 0, I32_MAX = 2147483647 }\n"
        "enum U32 : uint32 { U32_ZERO = 0, U32_HALF = 2147483647, "
        "U32_OVER = 2147483648, U32_MAX = 4294967295 }\n"
        "union Boundary : U32 { uint32 value = U32_MAX; }\n"
        "struct Holder { U32 tag; Boundary boundary; }\n";
    AstFile ast;
    ParseContext ctx;
    std::string error;
    ASSERT_TRUE(parseAndValidate(source, ast, ctx, error)) << error;
    ASSERT_FALSE(ast.enums.empty());
    EXPECT_EQ(ast.enums[4].values[0].value, -2147483648LL);
    EXPECT_EQ(ast.enums[5].values[3].value, 4294967295LL);

    const std::string dir = "/tmp/omni-idlc_test_codegen_enum_boundaries";
    removeTree(dir);
    ensureDir(dir);
    CppCodeGen cpp_gen;
    CCodeGen c_gen;
    ASSERT_TRUE(cpp_gen.generate(ast, dir, "bounds", ctx));
    ASSERT_TRUE(c_gen.generate(ast, dir, "bounds", ctx));

    const std::string c_h = readFile(dir + "/bounds_c.h");
    EXPECT_NE(c_h.find("enum {\n    DEMO_I8_I8_MIN = -128"), std::string::npos);
    EXPECT_NE(c_h.find("DEMO_I32_I32_MIN = -2147483648"), std::string::npos);
    EXPECT_NE(c_h.find("DEMO_U32_U32_ZERO = 0"), std::string::npos);
    EXPECT_NE(c_h.find("DEMO_U32_U32_HALF = 2147483647"), std::string::npos);
    EXPECT_NE(c_h.find("#define DEMO_U32_U32_OVER ((uint32_t)2147483648u)"),
              std::string::npos);
    EXPECT_NE(c_h.find("#define DEMO_U32_U32_MAX ((uint32_t)4294967295u)"),
              std::string::npos);
    EXPECT_EQ(c_h.find("    DEMO_U32_U32_MAX ="), std::string::npos);
    const std::string cpp_h = readFile(dir + "/bounds.h");
    EXPECT_NE(cpp_h.find("enum class U32 : std::uint32_t {"), std::string::npos);
    EXPECT_NE(cpp_h.find("U32_MAX = 4294967295"), std::string::npos);

#if defined(OMNI_SOURCE_DIR) && defined(OMNI_TEST_CC)
    const std::string cmd = std::string("cd ") + dir + " && " + OMNI_TEST_CC +
        " -std=c99 -Wall -Wextra -pedantic -Werror -I \"" + OMNI_SOURCE_DIR +
        "/include\" -c bounds.c -o bounds.o";
    ASSERT_EQ(system(cmd.c_str()), 0) << cmd;
#endif
}
