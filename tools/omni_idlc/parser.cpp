#include "parser.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#ifndef _WIN32
  #include <climits>
#endif

namespace omnic {

// ---------------------------------------------------------------------------
// 路径工具
// ---------------------------------------------------------------------------

static std::string getDirectory(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    if (pos == std::string::npos) return ".";
    return path.substr(0, pos);
}

static bool isAbsolutePath(const std::string& path) {
    if (path.empty()) return false;
#ifdef _WIN32
    // X:\ 或 X:/
    if (path.size() >= 3 && isalpha(path[0]) && path[1] == ':' &&
        (path[2] == '/' || path[2] == '\\'))
        return true;
    // UNC 路径
    if (path.size() >= 2 && path[0] == '\\' && path[1] == '\\')
        return true;
#endif
    return path[0] == '/';
}

std::string Parser::resolvePath(const std::string& import_path) {
    if (isAbsolutePath(import_path)) {
        return import_path;
    }
    return base_dir_ + "/" + import_path;
}

std::string Parser::normalizePath(const std::string& path) {
#ifdef _WIN32
    char resolved[260];  // MAX_PATH
    if (_fullpath(resolved, path.c_str(), 260)) {
        return std::string(resolved);
    }
#else
    char resolved[PATH_MAX];
    if (realpath(path.c_str(), resolved)) {
        return std::string(resolved);
    }
#endif
    // 回退：返回原始路径
    return path;
}

// ---------------------------------------------------------------------------
// 构造函数
// ---------------------------------------------------------------------------

Parser::Parser(Lexer& lexer, ParseContext& ctx, const std::string& file_path)
    : Parser(lexer, ctx, file_path, 0) {}

Parser::Parser(Lexer& lexer, ParseContext& ctx, const std::string& file_path,
               size_t import_depth)
    : lexer_(lexer)
    , has_error_(false)
    , ctx_(&ctx)
    , file_path_(file_path)
    , base_dir_(getDirectory(file_path))
    , saw_import_(false)
    , saw_declaration_(false)
    , import_depth_(import_depth)
{
    if (lexer_.sourceSize() > IDLC_MAX_SOURCE_BYTES_PER_FILE ||
        ctx_->total_source_bytes > IDLC_MAX_TOTAL_SOURCE_BYTES - lexer_.sourceSize()) {
        error("IDL source size limit exceeded");
    } else {
        ctx_->total_source_bytes += lexer_.sourceSize();
    }
    current_ = lexer_.nextToken();
}

Parser::Parser(Lexer& lexer)
    : lexer_(lexer)
    , has_error_(false)
    , ctx_(&default_ctx_)
    , file_path_("")
    , base_dir_(".")
    , saw_import_(false)
    , saw_declaration_(false)
    , import_depth_(0)
{
    if (lexer_.sourceSize() > IDLC_MAX_SOURCE_BYTES_PER_FILE) {
        error("IDL source size limit exceeded");
    } else {
        ctx_->total_source_bytes += lexer_.sourceSize();
    }
    current_ = lexer_.nextToken();
}

// ---------------------------------------------------------------------------
// 基础解析工具
// ---------------------------------------------------------------------------

Token Parser::expect(TokenType type) {
    if (current_.type != type) {
        errorAtCurrent("Expected '" + std::string(tokenTypeToString(type)) +
                       "' but got '" + tokenTypeToString(current_.type) +
                       "' ('" + current_.value + "')");
        return current_;
    }
    Token tok = current_;
    current_ = lexer_.nextToken();
    return tok;
}

void Parser::error(const std::string& msg) {
    has_error_ = true;
    if (!file_path_.empty()) {
        error_msg_ = file_path_ + ": " + msg;
    } else {
        error_msg_ = msg;
    }
}

void Parser::errorAtCurrent(const std::string& expected) {
    char buf[320];
    if (current_.type == TOK_ERROR) {
        snprintf(buf, sizeof(buf), "%s at line %d:%d",
                 lexer_.errorMessage().c_str(), current_.line, current_.column);
    } else {
        snprintf(buf, sizeof(buf), "%s at line %d:%d",
                 expected.c_str(), current_.line, current_.column);
    }
    error(buf);
}

// ---------------------------------------------------------------------------
// 类型注册
// ---------------------------------------------------------------------------

void Parser::registerTypes(const AstFile& ast) {
    const std::string& pkg = ast.package_name;
    
    for (size_t i = 0; i < ast.structs.size(); ++i) {
        const std::string name = pkg + "." + ast.structs[i].name;
        ctx_->type_registry[name] = pkg;
    }

    for (size_t i = 0; i < ast.enums.size(); ++i) {
        const std::string name = pkg + "." + ast.enums[i].name;
        ctx_->type_registry[name] = pkg;
    }

    for (size_t i = 0; i < ast.unions.size(); ++i) {
        const std::string name = pkg + "." + ast.unions[i].name;
        ctx_->type_registry[name] = pkg;
    }
    
    for (size_t i = 0; i < ast.topics.size(); ++i) {
        const std::string name = pkg + "." + ast.topics[i].name;
        ctx_->type_registry[name] = pkg;
    }
    
    for (size_t i = 0; i < ast.services.size(); ++i) {
        const std::string name = pkg + "." + ast.services[i].name;
        ctx_->type_registry[name] = pkg;
    }
}

// ---------------------------------------------------------------------------
// 主解析入口
// ---------------------------------------------------------------------------

bool Parser::parse(AstFile& ast) {
    ast.file_path = file_path_;
    
    // 将当前文件加入 processing_files（用于循环依赖检测）
    std::string normalized_self;
    if (!file_path_.empty()) {
        normalized_self = normalizePath(file_path_);
        // 同一文件已被本次上下文（显式输入或 import）加载：复用原片段，避免重复合并声明
        std::map<std::string, AstFile>::const_iterator already =
            ctx_->file_asts.find(normalized_self);
        if (already != ctx_->file_asts.end()) {
            ast = already->second;
            return true;
        }
        ctx_->processing_files.insert(normalized_self);
    }
    
    while (current_.type != TOK_EOF && !has_error_) {
        switch (current_.type) {
        case TOK_PACKAGE:  parsePackage(ast); break;
        case TOK_IMPORT:   parseImport(ast); break;
        case TOK_STRUCT:   saw_declaration_ = true; parseStruct(ast); break;
        case TOK_ENUM:     saw_declaration_ = true; parseEnum(ast); break;
        case TOK_UNION:    saw_declaration_ = true; parseUnion(ast); break;
        case TOK_TOPIC:    saw_declaration_ = true; parseTopic(ast); break;
        case TOK_SERVICE:  saw_declaration_ = true; parseService(ast); break;
        default:
            errorAtCurrent("Unexpected token '" + current_.value + "'");
            break;
        }
    }
    
    if (!has_error_) {
        // 注册当前文件的类型到全局类型表
        registerTypes(ast);

        // 保存文件级片段（即使 package 为空也保存，供语义校验定位头部错误）
        const std::string file_key = normalized_self.empty() ? file_path_ : normalized_self;
        if (!file_key.empty()) {
            ctx_->file_asts[file_key] = ast;
            if (!ast.package_name.empty()) {
                ctx_->file_to_package[file_key] = ast.package_name;
            }
        }

        // 同一 package 的多个文件是同一逻辑包的作用域片段：合并为包级 AST
        if (!ast.package_name.empty()) {
            std::vector<std::string>& files = ctx_->package_files[ast.package_name];
            if (file_key.empty() ||
                std::find(files.begin(), files.end(), file_key) == files.end()) {
                files.push_back(file_key);
            }

            AstFile& merged = ctx_->loaded_packages[ast.package_name];
            if (merged.package_name.empty()) {
                merged.package_name = ast.package_name;
                merged.file_path = ast.file_path;
                merged.package_declaration_count = 1;
                merged.imports_before_declarations = true;
                merged.package_before_imports_and_declarations = true;
            }
            merged.structs.insert(merged.structs.end(), ast.structs.begin(), ast.structs.end());
            merged.enums.insert(merged.enums.end(), ast.enums.begin(), ast.enums.end());
            merged.unions.insert(merged.unions.end(), ast.unions.begin(), ast.unions.end());
            merged.topics.insert(merged.topics.end(), ast.topics.begin(), ast.topics.end());
            merged.services.insert(merged.services.end(), ast.services.begin(), ast.services.end());
            for (size_t i = 0; i < ast.imports.size(); ++i) {
                if (std::find(merged.imports.begin(), merged.imports.end(), ast.imports[i])
                    == merged.imports.end()) {
                    merged.imports.push_back(ast.imports[i]);
                }
            }
            for (size_t i = 0; i < ast.imported_packages.size(); ++i) {
                if (std::find(merged.imported_packages.begin(), merged.imported_packages.end(),
                              ast.imported_packages[i]) == merged.imported_packages.end()) {
                    merged.imported_packages.push_back(ast.imported_packages[i]);
                }
            }
        }
    }
    
    // 解析完成，从 processing_files 中移除
    if (!normalized_self.empty()) ctx_->processing_files.erase(normalized_self);
    
    return !has_error_;
}

// ---------------------------------------------------------------------------
// package / import 解析
// ---------------------------------------------------------------------------

bool Parser::parsePackage(AstFile& ast) {
    ++ast.package_declaration_count;
    if (saw_import_ || saw_declaration_) {
        ast.package_before_imports_and_declarations = false;
    }
    expect(TOK_PACKAGE);
    Token name = expect(TOK_IDENTIFIER);
    expect(TOK_SEMICOLON);
    ast.package_name = name.value;
    return !has_error_;
}

bool Parser::parseImport(AstFile& ast) {
    saw_import_ = true;
    if (saw_declaration_) {
        ast.imports_before_declarations = false;
    }
    expect(TOK_IMPORT);
    Token path_tok = expect(TOK_STRING);
    expect(TOK_SEMICOLON);
    if (has_error_) return false;
    
    std::string import_path = path_tok.value;
    ast.imports.push_back(import_path);
    
    // 解析路径
    std::string resolved = resolvePath(import_path);
    std::string normalized = normalizePath(resolved);
    // 已加载？跳过
    std::map<std::string, std::string>::const_iterator known =
        ctx_->file_to_package.find(normalized);
    if (known != ctx_->file_to_package.end()) {
        ast.imported_packages.push_back(known->second);
        ast.imported_files.push_back(normalized);
        return true;
    }
    
    // 循环依赖检测
    if (ctx_->processing_files.find(normalized) != ctx_->processing_files.end()) {
        error("Circular import detected: " + import_path);
        return false;
    }
    if (import_depth_ >= IDLC_MAX_IMPORT_DEPTH) {
        error("import depth limit exceeded");
        return false;
    }
    if (ctx_->import_file_count >= IDLC_MAX_IMPORT_FILES) {
        error("import file limit exceeded");
        return false;
    }
    
    // 读取文件
    std::ifstream ifs(resolved.c_str());
    if (!ifs.is_open()) {
        error("Cannot open imported file: " + resolved);
        return false;
    }
    ifs.seekg(0, std::ios::end);
    const std::streamoff source_size = ifs.tellg();
    if (source_size < 0 ||
        static_cast<unsigned long long>(source_size) > IDLC_MAX_SOURCE_BYTES_PER_FILE ||
        static_cast<unsigned long long>(source_size) >
            IDLC_MAX_TOTAL_SOURCE_BYTES - ctx_->total_source_bytes) {
        error("Imported IDL source size limit exceeded: " + resolved);
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    std::stringstream ss;
    ss << ifs.rdbuf();
    std::string source = ss.str();
    ifs.close();
    
    // 记录文件路径（用于 dep-file）
    ++ctx_->import_file_count;
    ctx_->all_files.push_back(normalized);
    
    // 递归解析（共享同一个 ParseContext）
    // parse() 内部会自动处理 processing_files 的插入和移除
    Lexer dep_lexer(source);
    Parser dep_parser(dep_lexer, *ctx_, resolved, import_depth_ + 1);
    AstFile dep_ast;
    
    if (!dep_parser.parse(dep_ast)) {
        has_error_ = true;
        error_msg_ = dep_parser.errorMessage();
        return false;
    }
    
    // 记录文件到包名的映射（parse() 已保存片段；此处保持与原流程一致）
    ctx_->file_to_package[normalized] = dep_ast.package_name;
    ast.imported_packages.push_back(dep_ast.package_name);
    ast.imported_files.push_back(normalized);

    return true;
}

// ---------------------------------------------------------------------------
// struct / topic / service 解析
// ---------------------------------------------------------------------------

bool Parser::parseStruct(AstFile& ast) {
    expect(TOK_STRUCT);
    Token name = expect(TOK_IDENTIFIER);
    expect(TOK_LBRACE);
    
    StructDef s;
    s.name = name.value;
    
    while (current_.type != TOK_RBRACE && current_.type != TOK_EOF && !has_error_) {
        FieldDef field;
        if (parseField(field)) {
            s.fields.push_back(field);
        }
    }
    if (!has_error_) expect(TOK_RBRACE);
    ast.structs.push_back(s);
    return !has_error_;
}

bool Parser::parseEnumLiteral(int64_t& value) {
    bool negative = false;
    if (current_.type == TOK_MINUS) {
        negative = true;
        current_ = lexer_.nextToken();
    }
    if (current_.type != TOK_NUMBER) {
        errorAtCurrent("Expected integer enum literal");
        return false;
    }
    const std::string text = (negative ? "-" : "") + current_.value;
    char* end = NULL;
    errno = 0;
    long long parsed = strtoll(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0') {
        errorAtCurrent("Enum literal out of signed 64-bit range");
        return false;
    }
    value = static_cast<int64_t>(parsed);
    current_ = lexer_.nextToken();
    return true;
}

bool Parser::parseEnum(AstFile& ast) {
    expect(TOK_ENUM);
    Token name = expect(TOK_IDENTIFIER);
    EnumDef def;
    def.name = name.value;

    if (current_.type == TOK_COLON) {
        current_ = lexer_.nextToken();
        switch (current_.type) {
        case TOK_INT8:   def.underlying = TYPE_INT8; break;
        case TOK_UINT8:  def.underlying = TYPE_UINT8; break;
        case TOK_INT16:  def.underlying = TYPE_INT16; break;
        case TOK_UINT16: def.underlying = TYPE_UINT16; break;
        case TOK_INT32:  def.underlying = TYPE_INT32; break;
        case TOK_UINT32: def.underlying = TYPE_UINT32; break;
        default:
            errorAtCurrent("Expected enum underlying type "
                           "(int8, uint8, int16, uint16, int32 or uint32)");
            return false;
        }
        current_ = lexer_.nextToken();
    }

    expect(TOK_LBRACE);
    bool have_previous = false;
    int64_t previous = 0;
    while (!has_error_ && current_.type != TOK_RBRACE && current_.type != TOK_EOF) {
        if (current_.type != TOK_IDENTIFIER) {
            errorAtCurrent("Expected enum value name");
            break;
        }
        EnumValueDef value;
        value.name = current_.value;
        current_ = lexer_.nextToken();
        if (current_.type == TOK_EQUAL) {
            current_ = lexer_.nextToken();
            if (!parseEnumLiteral(value.value)) break;
        } else if (!have_previous) {
            value.value = 0;
        } else {
            if (previous == 9223372036854775807LL) {
                errorAtCurrent("Enum auto-increment overflows signed 64-bit range");
                break;
            }
            value.value = previous + 1;
        }
        previous = value.value;
        have_previous = true;
        def.values.push_back(value);

        if (current_.type == TOK_COMMA) {
            current_ = lexer_.nextToken();
            if (current_.type == TOK_RBRACE) break;
            continue;
        }
        break;
    }
    if (!has_error_) expect(TOK_RBRACE);
    if (!has_error_ && current_.type == TOK_SEMICOLON) {
        current_ = lexer_.nextToken();
    }
    ast.enums.push_back(def);
    return !has_error_;
}

bool Parser::parseUnion(AstFile& ast) {
    expect(TOK_UNION);
    Token name = expect(TOK_IDENTIFIER);
    UnionDef def;
    def.name = name.value;

    expect(TOK_COLON);
    if (current_.type != TOK_IDENTIFIER) {
        errorAtCurrent("Expected enum type name after union ':'");
        return false;
    }
    def.tag_enum.primitive = TYPE_CUSTOM;
    std::string first_name = current_.value;
    current_ = lexer_.nextToken();
    if (current_.type == TOK_DOT) {
        current_ = lexer_.nextToken();
        if (current_.type != TOK_IDENTIFIER) {
            error("Expected enum type name after '" + first_name + ".'");
            return false;
        }
        def.tag_enum.package_name = first_name;
        def.tag_enum.custom_name = current_.value;
        current_ = lexer_.nextToken();
    } else {
        def.tag_enum.custom_name = first_name;
    }

    expect(TOK_LBRACE);
    while (!has_error_ && current_.type != TOK_RBRACE && current_.type != TOK_EOF) {
        UnionBranchDef branch;
        if (!parseType(branch.type)) break;
        Token branch_name = expect(TOK_IDENTIFIER);
        branch.name = branch_name.value;
        expect(TOK_EQUAL);
        if (current_.type != TOK_IDENTIFIER) {
            errorAtCurrent("Union branch tag must be an enum member identifier, "
                           "not a numeric literal or other token");
            break;
        }
        // 支持 MEMBER、Enum.MEMBER、pkg.Enum.MEMBER（以及 pkg.MEMBER 简写）；
        // 限定前缀交由语义校验确认确实指向绑定的 enum。
        std::vector<std::string> tag_parts;
        tag_parts.push_back(current_.value);
        current_ = lexer_.nextToken();
        while (!has_error_ && current_.type == TOK_DOT) {
            current_ = lexer_.nextToken();
            if (current_.type != TOK_IDENTIFIER) {
                errorAtCurrent("Expected enum member identifier after '.' in union branch tag");
                break;
            }
            tag_parts.push_back(current_.value);
            if (tag_parts.size() > 3) {
                error("Union branch tag qualifier is too long (expected MEMBER, Enum.MEMBER or pkg.Enum.MEMBER)");
                break;
            }
            current_ = lexer_.nextToken();
        }
        if (has_error_) break;
        branch.tag_member = tag_parts.back();
        for (size_t k = 0; k + 1 < tag_parts.size(); ++k) {
            if (k > 0) branch.tag_qualifier += ".";
            branch.tag_qualifier += tag_parts[k];
        }
        expect(TOK_SEMICOLON);
        if (has_error_) break;
        def.branches.push_back(branch);
    }
    if (!has_error_) expect(TOK_RBRACE);
    if (!has_error_ && current_.type == TOK_SEMICOLON) {
        current_ = lexer_.nextToken();
    }
    ast.unions.push_back(def);
    return !has_error_;
}

bool Parser::parseTopic(AstFile& ast) {
    expect(TOK_TOPIC);
    Token name = expect(TOK_IDENTIFIER);
    TopicDef t;
    t.name = name.value;

    // 可选 keyed by uint32|uint64 <key_name>；无 key 时隐式 key 为 0。
    if (!has_error_ && current_.type == TOK_IDENTIFIER && current_.value == "keyed") {
        current_ = lexer_.nextToken();
        if (current_.type != TOK_IDENTIFIER || current_.value != "by") {
            errorAtCurrent("Expected 'by' after 'keyed'");
            return false;
        }
        current_ = lexer_.nextToken();
        if (current_.type == TOK_UINT32) t.key_type = TYPE_UINT32;
        else if (current_.type == TOK_UINT64) t.key_type = TYPE_UINT64;
        else {
            errorAtCurrent("Expected 'uint32' or 'uint64' after 'keyed by'");
            return false;
        }
        current_ = lexer_.nextToken();
        Token key_name = expect(TOK_IDENTIFIER);
        t.key_name = key_name.value;
    }

    expect(TOK_LBRACE);
    
    while (current_.type != TOK_RBRACE && current_.type != TOK_EOF && !has_error_) {
        FieldDef field;
        if (parseField(field)) {
            t.fields.push_back(field);
        }
    }
    expect(TOK_RBRACE);
    ast.topics.push_back(t);
    return !has_error_;
}

bool Parser::parseService(AstFile& ast) {
    expect(TOK_SERVICE);
    Token name = expect(TOK_IDENTIFIER);
    expect(TOK_LBRACE);
    
    ServiceDef svc;
    svc.name = name.value;
    
    while (current_.type != TOK_RBRACE && current_.type != TOK_EOF && !has_error_) {
        if (current_.type == TOK_PUBLISHES) {
            current_ = lexer_.nextToken();
            Token topic = expect(TOK_IDENTIFIER);
            uint32_t period_ms = 0;
            if (!has_error_ && current_.type == TOK_PERIOD) {
                current_ = lexer_.nextToken();
                if (current_.type != TOK_NUMBER) {
                    errorAtCurrent("Expected period milliseconds number after 'period'");
                    break;
                }
                uint64_t value = 0;
                bool overflow = false;
                for (size_t i = 0; i < current_.value.size(); ++i) {
                    const char ch = current_.value[i];
                    if (ch < '0' || ch > '9') {
                        overflow = true;
                        break;
                    }
                    value = value * 10u + static_cast<uint64_t>(ch - '0');
                    if (value > 0xFFFFFFFFull) {
                        overflow = true;
                        break;
                    }
                }
                if (overflow) {
                    char msg[160];
                    snprintf(msg, sizeof(msg), "period out of uint32 range at line %d:%d",
                             current_.line, current_.column);
                    error(msg);
                    break;
                }
                period_ms = static_cast<uint32_t>(value);
                current_ = lexer_.nextToken();
            }
            expect(TOK_SEMICOLON);
            svc.publishes.push_back(topic.value);
            svc.publish_periods.push_back(period_ms);
        } else {
            MethodDef method;
            if (parseMethod(method)) {
                svc.methods.push_back(method);
            }
        }
    }
    expect(TOK_RBRACE);
    ast.services.push_back(svc);
    return !has_error_;
}

// ---------------------------------------------------------------------------
// field / method / type 解析
// ---------------------------------------------------------------------------

bool Parser::parseField(FieldDef& field) {
    if (!parseType(field.type)) return false;
    Token name = expect(TOK_IDENTIFIER);
    field.name = name.value;
    expect(TOK_SEMICOLON);
    return !has_error_;
}

bool Parser::parseMethod(MethodDef& method) {
    if (!parseType(method.return_type)) return false;
    Token name = expect(TOK_IDENTIFIER);
    method.name = name.value;
    expect(TOK_LPAREN);
    
    method.has_param = false;
    if (current_.type != TOK_RPAREN) {
        method.has_param = true;
        if (!parseType(method.param.type)) return false;
        Token pname = expect(TOK_IDENTIFIER);
        method.param.name = pname.value;
    }
    expect(TOK_RPAREN);
    expect(TOK_SEMICOLON);
    return !has_error_;
}

bool Parser::parseType(TypeRef& type, size_t nesting) {
    if (nesting >= IDLC_MAX_TYPE_NESTING) {
        error("type nesting limit exceeded");
        return false;
    }
    switch (current_.type) {
    case TOK_BOOL:    type.primitive = TYPE_BOOL; break;
    case TOK_INT8:    type.primitive = TYPE_INT8; break;
    case TOK_UINT8:   type.primitive = TYPE_UINT8; break;
    case TOK_INT16:   type.primitive = TYPE_INT16; break;
    case TOK_UINT16:  type.primitive = TYPE_UINT16; break;
    case TOK_INT32:   type.primitive = TYPE_INT32; break;
    case TOK_UINT32:  type.primitive = TYPE_UINT32; break;
    case TOK_INT64:   type.primitive = TYPE_INT64; break;
    case TOK_UINT64:  type.primitive = TYPE_UINT64; break;
    case TOK_FLOAT32: type.primitive = TYPE_FLOAT32; break;
    case TOK_FLOAT64: type.primitive = TYPE_FLOAT64; break;
    case TOK_STRING_TYPE: type.primitive = TYPE_STRING; break;
    case TOK_BYTES:   type.primitive = TYPE_BYTES; break;
    case TOK_VOID:    type.primitive = TYPE_VOID; break;
    case TOK_ARRAY:
        type.primitive = TYPE_ARRAY;
        current_ = lexer_.nextToken();
        expect(TOK_LANGLE);
        type.element_type = new TypeRef();
        if (!parseType(*type.element_type, nesting + 1)) return false;
        expect(TOK_RANGLE);
        return !has_error_;
    case TOK_IDENTIFIER: {
        type.primitive = TYPE_CUSTOM;
        std::string first_name = current_.value;
        current_ = lexer_.nextToken();
        
        // 检查是否是 pkg.Type 跨包引用
        if (current_.type == TOK_DOT) {
            current_ = lexer_.nextToken();  // 消费 '.'
            if (current_.type != TOK_IDENTIFIER) {
                error("Expected type name after '" + first_name + ".'");
                return false;
            }
            type.package_name = first_name;
            type.custom_name = current_.value;
            current_ = lexer_.nextToken();  // 消费类型名
        } else {
            type.custom_name = first_name;
        }
        return !has_error_;
    }
    default: {
        const std::string got = current_.value.empty()
            ? std::string(tokenTypeToString(current_.type))
            : current_.value;
        errorAtCurrent("Expected type, got '" + got + "'");
        return false;
    }
    }
    current_ = lexer_.nextToken();
    return !has_error_;
}

} // namespace omnic
