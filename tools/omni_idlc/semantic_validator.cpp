#include "semantic_validator.h"
#include "naming.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <map>
#include <set>
#include <vector>

namespace omnic {
namespace {

static const size_t IDLC_MAX_SEMANTIC_TRAVERSAL = 1048576u;
static const size_t IDLC_MAX_STRUCT_DEPENDENCY_DEPTH = 64u;

// 生成代码内部的固定局部名/出参名。data 不在此列：C stub 内部已改名为 stub_data。
static bool isReservedGeneratedName(const std::string& name) {
    static const char* const kReserved[] = {
        "p", "req", "resp", "result", "result_len", "out", "user_data", "stub_data"
    };
    for (size_t i = 0; i < sizeof(kReserved) / sizeof(kReserved[0]); ++i) {
        if (name == kReserved[i]) return true;
    }
    return false;
}

// C/C++ 关键字：IDL 标识符原样进入生成代码（C++ 结构体名/成员/方法名），命中即产出非法代码
static bool isLanguageKeyword(const std::string& name) {
    static const char* const kKeywords[] = {
        "asm", "auto", "bool", "break", "case", "catch", "char", "class", "const",
        "const_cast", "continue", "default", "delete", "do", "double", "dynamic_cast",
        "else", "enum", "explicit", "export", "extern", "false", "float", "for",
        "friend", "goto", "if", "inline", "int", "long", "mutable", "namespace",
        "new", "operator", "private", "protected", "public", "register",
        "reinterpret_cast", "return", "short", "signed", "sizeof", "static",
        "static_cast", "struct", "switch", "template", "this", "throw", "true",
        "try", "typedef", "typeid", "typename", "union", "unsigned", "using",
        "virtual", "void", "volatile", "wchar_t", "while",
        "alignas", "alignof", "char16_t", "char32_t", "constexpr", "decltype",
        "noexcept", "nullptr", "static_assert", "thread_local",
        "and", "and_eq", "bitand", "bitor", "compl", "not", "not_eq",
        "or", "or_eq", "xor", "xor_eq",
        "restrict", "_Alignas", "_Alignof", "_Atomic", "_Bool", "_Complex",
        "_Generic", "_Imaginary", "_Noreturn", "_Static_assert", "_Thread_local"
    };
    for (size_t i = 0; i < sizeof(kKeywords) / sizeof(kKeywords[0]); ++i) {
        if (name == kKeywords[i]) return true;
    }
    return false;
}

// 生成代码为结构体/话题类型固定提供的成员函数名（C++ 侧）
static bool isReservedStructMember(const std::string& name) {
    return name == "serialize" || name == "deserialize";
}

static bool validateFieldNames(const std::string& owner_kind, const std::string& owner_name,
                               const std::vector<FieldDef>& fields, std::string& error) {
    std::set<std::string> names;
    for (size_t j = 0; j < fields.size(); ++j) names.insert(fields[j].name);
    for (size_t j = 0; j < fields.size(); ++j) {
        const FieldDef& field = fields[j];
        if (isLanguageKeyword(field.name) || isReservedStructMember(field.name)) {
            error = owner_kind + " '" + owner_name + "' field '" + field.name + "' is reserved by generated code";
            return false;
        }
        if ((field.type.primitive == TYPE_STRING || field.type.primitive == TYPE_BYTES)
            && names.find(field.name + "_len") != names.end()) {
            error = owner_kind + " '" + owner_name + "' field '" + field.name + "' collides with generated '<field>_len' member";
            return false;
        }
    }
    return true;
}

enum DeclarationKind { DECL_STRUCT, DECL_TOPIC, DECL_SERVICE, DECL_ENUM, DECL_UNION };
struct DeclarationInfo {
    DeclarationKind kind;
    PrimitiveType   enum_underlying;
    DeclarationInfo() : kind(DECL_STRUCT), enum_underlying(TYPE_INT32) {}
    DeclarationInfo(DeclarationKind k, PrimitiveType u = TYPE_INT32)
        : kind(k), enum_underlying(u) {}
};
typedef std::map<std::string, DeclarationInfo> DeclarationMap;

static bool isSupportedEnumUnderlying(PrimitiveType type) {
    return type == TYPE_INT8 || type == TYPE_UINT8 || type == TYPE_INT16 ||
           type == TYPE_UINT16 || type == TYPE_INT32 || type == TYPE_UINT32;
}

static bool isValidIdentifier(const std::string& name) {
    if (name.empty()) return false;
    const unsigned char first = static_cast<unsigned char>(name[0]);
    if (!(std::isalpha(first) || first == '_')) return false;
    for (size_t i = 1; i < name.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(name[i]);
        if (!(std::isalnum(c) || c == '_')) return false;
    }
    return true;
}

// C/C++ 保留标识符：双下划线或"下划线+大写字母"开头由编译器/标准库占用。
static bool isImplementationReservedIdentifier(const std::string& name) {
    if (name.size() >= 2 && name[0] == '_'
        && (name[1] == '_' || std::isupper(static_cast<unsigned char>(name[1])))) {
        return true;
    }
    return false;
}

// key 名会原样成为生成的 C/C++ Update 成员，宏会在预处理期展开而破坏生成代码。
// 只拒绝生成头文件可见或常见的标准宏；不能因为名字全大写就拒绝合法的业务命名（如 ID）。
static bool isReservedTopicKeyMacroName(const std::string& name, const AstFile& ast,
                                        const std::map<std::string, AstFile>& packages) {
    static const char* const kStandardAndProjectMacros[] = {
        "NULL", "EOF", "offsetof", "errno", "stdin", "stdout", "stderr", "omni_impl",
        "BUFSIZ", "FILENAME_MAX", "FOPEN_MAX", "L_tmpnam", "TMP_MAX",
        "SEEK_SET", "SEEK_CUR", "SEEK_END", "EXIT_SUCCESS", "EXIT_FAILURE",
        "RAND_MAX", "MB_CUR_MAX", "MB_LEN_MAX",
        "CHAR_BIT", "SCHAR_MIN", "SCHAR_MAX", "UCHAR_MAX", "CHAR_MIN", "CHAR_MAX",
        "SHRT_MIN", "SHRT_MAX", "USHRT_MAX", "INT_MIN", "INT_MAX", "UINT_MAX",
        "LONG_MIN", "LONG_MAX", "ULONG_MAX", "LLONG_MIN", "LLONG_MAX", "ULLONG_MAX",
        "INT8_MIN", "INT16_MIN", "INT32_MIN", "INT64_MIN",
        "INT8_MAX", "INT16_MAX", "INT32_MAX", "INT64_MAX",
        "UINT8_MAX", "UINT16_MAX", "UINT32_MAX", "UINT64_MAX",
        "INT_LEAST8_MIN", "INT_LEAST16_MIN", "INT_LEAST32_MIN", "INT_LEAST64_MIN",
        "INT_LEAST8_MAX", "INT_LEAST16_MAX", "INT_LEAST32_MAX", "INT_LEAST64_MAX",
        "UINT_LEAST8_MAX", "UINT_LEAST16_MAX", "UINT_LEAST32_MAX", "UINT_LEAST64_MAX",
        "INT_FAST8_MIN", "INT_FAST16_MIN", "INT_FAST32_MIN", "INT_FAST64_MIN",
        "INT_FAST8_MAX", "INT_FAST16_MAX", "INT_FAST32_MAX", "INT_FAST64_MAX",
        "UINT_FAST8_MAX", "UINT_FAST16_MAX", "UINT_FAST32_MAX", "UINT_FAST64_MAX",
        "INTMAX_MIN", "INTMAX_MAX", "UINTMAX_MAX",
        "INTPTR_MIN", "INTPTR_MAX", "UINTPTR_MAX",
        "PTRDIFF_MIN", "PTRDIFF_MAX", "SIG_ATOMIC_MIN", "SIG_ATOMIC_MAX",
        "SIZE_MAX", "WCHAR_MIN", "WCHAR_MAX", "WINT_MIN", "WINT_MAX"
    };
    for (size_t i = 0;
         i < sizeof(kStandardAndProjectMacros) / sizeof(kStandardAndProjectMacros[0]); ++i) {
        if (name == kStandardAndProjectMacros[i]) return true;
    }
    if (name.compare(0, 5, "OMNI_") == 0 || name.compare(0, 11, "OMNIBINDER_") == 0) {
        return true;
    }

    // 生成 C 头文件中的 <pkg>_<Topic>_TOPIC_ID / _TOPIC_IDL_HASH 宏（含被导入包）。
    for (std::map<std::string, AstFile>::const_iterator pit = packages.begin();
         pit != packages.end(); ++pit) {
        for (size_t i = 0; i < pit->second.topics.size(); ++i) {
            const std::string base = pit->second.package_name + "_"
                + pit->second.topics[i].name + "_TOPIC";
            if (name == base + "_ID" || name == base + "_IDL_HASH") return true;
        }
    }
    for (size_t i = 0; i < ast.topics.size(); ++i) {
        const std::string base = ast.package_name + "_" + ast.topics[i].name + "_TOPIC";
        if (name == base + "_ID" || name == base + "_IDL_HASH") return true;
    }
    return false;
}

static bool isReservedUnionMember(const std::string& name) {
    return name == "serialize" || name == "deserialize" || name == "clear" ||
           name == "tag" || name == "Tag" || name == "tag_" ||
           name == "storage_" || name == "destroy_at" ||
           name.compare(0, 3, "is_") == 0 || name.compare(0, 4, "set_") == 0;
}

static CustomTypeKind declarationToCustomKind(DeclarationKind kind) {
    switch (kind) {
    case DECL_STRUCT: return CUSTOM_STRUCT;
    case DECL_TOPIC: return CUSTOM_TOPIC;
    case DECL_ENUM: return CUSTOM_ENUM;
    case DECL_UNION: return CUSTOM_UNION;
    default: return CUSTOM_UNKNOWN;
    }
}

std::string qualifiedName(const AstFile& ast, const TypeRef& type) {
    return (type.package_name.empty() ? ast.package_name : type.package_name) +
           "." + type.custom_name;
}

bool addDeclaration(const AstFile& ast, const std::string& name,
                    DeclarationKind kind, DeclarationMap& declarations,
                    std::string& error, PrimitiveType enum_underlying = TYPE_INT32) {
    if (isLanguageKeyword(name)) {
        error = "declaration name '" + ast.package_name + "." + name + "' is a language keyword";
        return false;
    }
    const std::string qualified = ast.package_name + "." + name;
    if (!declarations.insert(std::make_pair(
            qualified, DeclarationInfo(kind, enum_underlying))).second) {
        error = "duplicate declaration '" + qualified + "'";
        return false;
    }
    return true;
}

bool collectDeclarations(const AstFile& ast, DeclarationMap& declarations,
                         std::string& error) {
    for (size_t i = 0; i < ast.structs.size(); ++i)
        if (!addDeclaration(ast, ast.structs[i].name, DECL_STRUCT, declarations, error)) return false;
    for (size_t i = 0; i < ast.enums.size(); ++i)
        if (!addDeclaration(ast, ast.enums[i].name, DECL_ENUM, declarations, error,
                            ast.enums[i].underlying)) return false;
    for (size_t i = 0; i < ast.unions.size(); ++i)
        if (!addDeclaration(ast, ast.unions[i].name, DECL_UNION, declarations, error)) return false;
    for (size_t i = 0; i < ast.topics.size(); ++i)
        if (!addDeclaration(ast, ast.topics[i].name, DECL_TOPIC, declarations, error)) return false;
    for (size_t i = 0; i < ast.services.size(); ++i)
        if (!addDeclaration(ast, ast.services[i].name, DECL_SERVICE, declarations, error)) return false;
    return true;
}

bool collectVisiblePackages(const std::string& package_name,
                            const std::map<std::string, AstFile>& packages,
                            std::set<std::string>& visible, size_t& traversal,
                            std::string& error) {
    if (++traversal > IDLC_MAX_SEMANTIC_TRAVERSAL) {
        error = "semantic traversal limit exceeded";
        return false;
    }
    if (!visible.insert(package_name).second) return true;
    std::map<std::string, AstFile>::const_iterator found = packages.find(package_name);
    if (found == packages.end()) return true;
    for (size_t i = 0; i < found->second.imported_packages.size(); ++i) {
        if (packages.find(found->second.imported_packages[i]) == packages.end()) {
            error = "package '" + package_name + "' has unresolved import package '" +
                    found->second.imported_packages[i] + "'";
            return false;
        }
        if (!collectVisiblePackages(found->second.imported_packages[i], packages,
                                    visible, traversal, error)) return false;
    }
    return true;
}

bool buildVisibleDeclarations(const AstFile& ast,
                              const std::map<std::string, AstFile>& packages,
                              DeclarationMap& declarations, size_t& traversal,
                              std::string& error) {
    std::set<std::string> visible;
    if (!collectVisiblePackages(ast.package_name, packages, visible, traversal, error)) return false;
    for (std::set<std::string>::const_iterator it = visible.begin(); it != visible.end(); ++it) {
        std::map<std::string, AstFile>::const_iterator package = packages.find(*it);
        if (package != packages.end() &&
            !collectDeclarations(package->second, declarations, error)) return false;
    }
    return true;
}

static const EnumDef* findEnumDefinition(const std::map<std::string, AstFile>& packages,
                                         const std::string& package,
                                         const std::string& name) {
    std::map<std::string, AstFile>::const_iterator it = packages.find(package);
    if (it == packages.end()) return NULL;
    for (size_t i = 0; i < it->second.enums.size(); ++i) {
        if (it->second.enums[i].name == name) return &it->second.enums[i];
    }
    return NULL;
}

static bool validateValueType(const AstFile& ast, TypeRef& type,
                              const DeclarationMap& declarations,
                              const std::string& where, bool allow_void,
                              size_t nesting, size_t& traversal, std::string& error,
                              bool allow_topic);

static bool enumRange(PrimitiveType underlying, int64_t& min_value, int64_t& max_value) {
    switch (underlying) {
    case TYPE_INT8:   min_value = -128; max_value = 127; return true;
    case TYPE_UINT8:  min_value = 0; max_value = 255; return true;
    case TYPE_INT16:  min_value = -32768; max_value = 32767; return true;
    case TYPE_UINT16: min_value = 0; max_value = 65535; return true;
    case TYPE_INT32:  min_value = -2147483648LL; max_value = 2147483647LL; return true;
    case TYPE_UINT32: min_value = 0; max_value = 4294967295LL; return true;
    default: return false;
    }
}

static bool validateEnumDef(const AstFile& ast, const EnumDef& def, std::string& error) {
    const std::string owner = "enum '" + ast.package_name + "." + def.name + "'";
    if (def.values.empty()) {
        error = owner + " must declare at least one value";
        return false;
    }
    if (!isSupportedEnumUnderlying(def.underlying)) {
        error = owner + " has unsupported underlying type";
        return false;
    }
    int64_t min_value = 0;
    int64_t max_value = 0;
    enumRange(def.underlying, min_value, max_value);
    std::set<std::string> names;
    std::set<int64_t> values;
    bool has_zero = false;
    for (size_t i = 0; i < def.values.size(); ++i) {
        const EnumValueDef& value = def.values[i];
        if (!isValidIdentifier(value.name) || isLanguageKeyword(value.name)) {
            error = owner + " value '" + value.name +
                    "' must be a valid non-keyword identifier";
            return false;
        }
        if (!names.insert(value.name).second) {
            error = owner + " has duplicate value name '" + value.name + "'";
            return false;
        }
        if (value.value < min_value || value.value > max_value) {
            char buf[96];
            snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(value.value));
            error = owner + " value '" + value.name + "' = " + buf +
                    " is out of range for underlying type";
            return false;
        }
        if (!values.insert(value.value).second) {
            char buf[128];
            snprintf(buf, sizeof(buf), "enum '%s.%s' has duplicate value %lld",
                     ast.package_name.c_str(), def.name.c_str(),
                     static_cast<long long>(value.value));
            error = buf;
            return false;
        }
        if (value.value == 0) has_zero = true;
    }
    if (!has_zero) {
        error = owner + " has no value 0 member for default initialization";
        return false;
    }
    return true;
}

/* @brief 校验生成的 C 枚举常量名在全量包集合中唯一
 * @note C 常量位于同一全局标识符空间；`<PKG>_<ENUM>_<VALUE>` 的拼接
 *       在枚举/值名含下划线或跨包组合时可能碰撞。与其生成无法编译的
 *       C 头文件，不如在 idlc 阶段给出明确的声明来源。
 */
static bool validateCEnumConstantNames(const std::map<std::string, AstFile>& packages,
                                       std::string& error) {
    struct ConstantOwner {
        std::string package;
        std::string enum_name;
        std::string value_name;
    };
    std::map<std::string, ConstantOwner> seen;
    for (std::map<std::string, AstFile>::const_iterator pit = packages.begin();
         pit != packages.end(); ++pit) {
        const AstFile& ast = pit->second;
        for (size_t i = 0; i < ast.enums.size(); ++i) {
            const EnumDef& def = ast.enums[i];
            for (size_t j = 0; j < def.values.size(); ++j) {
                const std::string constant = cEnumConstantName(
                    ast.package_name, def.name, def.values[j].name);
                std::map<std::string, ConstantOwner>::const_iterator found =
                    seen.find(constant);
                if (found != seen.end()) {
                    error = "C enum constant name collision: '" + constant +
                            "' generated by '" + found->second.package + "." +
                            found->second.enum_name + "." + found->second.value_name +
                            "' and '" + ast.package_name + "." + def.name + "." +
                            def.values[j].name + "'";
                    return false;
                }
                ConstantOwner owner;
                owner.package = ast.package_name;
                owner.enum_name = def.name;
                owner.value_name = def.values[j].name;
                seen[constant] = owner;
            }
        }
    }
    return true;
}

static bool validateUnionDef(AstFile& ast, UnionDef& def,
                             const std::map<std::string, AstFile>& packages,
                             const DeclarationMap& declarations,
                             size_t& traversal, std::string& error) {
    const std::string owner = "union '" + ast.package_name + "." + def.name + "'";
    const std::string tag_package = def.tag_enum.package_name.empty()
        ? ast.package_name : def.tag_enum.package_name;
    const std::string tag_qualified = tag_package + "." + def.tag_enum.custom_name;
    DeclarationMap::const_iterator tag_decl = declarations.find(tag_qualified);
    if (tag_decl == declarations.end()) {
        error = owner + " binds unknown enum '" + tag_qualified + "'";
        return false;
    }
    if (tag_decl->second.kind != DECL_ENUM) {
        error = owner + " bound type '" + tag_qualified + "' is not an enum";
        return false;
    }
    const EnumDef* tag_enum = findEnumDefinition(packages, tag_package,
                                                def.tag_enum.custom_name);
    if (!tag_enum) {
        error = owner + " cannot resolve bound enum '" + tag_qualified + "'";
        return false;
    }
    def.tag_enum.custom_kind = CUSTOM_ENUM;
    def.tag_enum.enum_underlying = tag_enum->underlying;

    if (def.branches.empty()) {
        error = owner + " must declare at least one branch";
        return false;
    }

    std::set<std::string> names;
    std::set<int64_t> tag_values;
    for (size_t i = 0; i < def.branches.size(); ++i) {
        UnionBranchDef& branch = def.branches[i];
        if (!isValidIdentifier(branch.name) || isLanguageKeyword(branch.name) ||
            isReservedUnionMember(branch.name) || branch.name == def.name) {
            error = owner + " branch name '" + branch.name +
                    "' is reserved or invalid in generated code";
            return false;
        }
        if (!names.insert(branch.name).second) {
            error = owner + " has duplicate branch name '" + branch.name + "'";
            return false;
        }
        const EnumValueDef* tag_value = NULL;
        for (size_t j = 0; j < tag_enum->values.size(); ++j) {
            if (tag_enum->values[j].name == branch.tag_member) {
                tag_value = &tag_enum->values[j];
                break;
            }
        }
        if (!tag_value) {
            error = owner + " branch '" + branch.name + "' tag '" + branch.tag_member +
                    "' is not a member of bound enum '" + tag_qualified + "'";
            return false;
        }
        if (!branch.tag_qualifier.empty() &&
            branch.tag_qualifier != tag_qualified &&
            branch.tag_qualifier != def.tag_enum.custom_name &&
            branch.tag_qualifier != tag_package) {
            error = owner + " branch '" + branch.name + "' tag qualifier '" +
                    branch.tag_qualifier + "' does not refer to bound enum '" +
                    tag_qualified + "'";
            return false;
        }
        if (tag_value->value == 0) {
            error = owner + " branch '" + branch.name + "' tag '" + branch.tag_member +
                    "' has value 0, which is reserved for Unset";
            return false;
        }
        branch.tag_value = tag_value->value;
        if (!tag_values.insert(branch.tag_value).second) {
            char buf[160];
            snprintf(buf, sizeof(buf),
                     "union '%s.%s' has duplicate branch tag value %lld",
                     ast.package_name.c_str(), def.name.c_str(),
                     static_cast<long long>(branch.tag_value));
            error = buf;
            return false;
        }
        if (!validateValueType(ast, branch.type, declarations,
                               owner + " branch '" + branch.name + "'", false,
                               0, traversal, error, true)) return false;
    }
    return true;
}

bool validateValueType(const AstFile& ast, TypeRef& type,
                       const DeclarationMap& declarations,
                       const std::string& where, bool allow_void,
                       size_t nesting, size_t& traversal, std::string& error,
                       bool allow_topic = false) {
    if (++traversal > IDLC_MAX_SEMANTIC_TRAVERSAL) {
        error = "semantic traversal limit exceeded";
        return false;
    }
    if (nesting >= IDLC_MAX_TYPE_NESTING) {
        error = where + " exceeds type nesting limit";
        return false;
    }
    if (type.isVoid()) {
        if (allow_void) return true;
        error = where + " cannot use void";
        return false;
    }
    if (type.isArray()) {
        if (type.element_type == NULL) {
            error = where + " has an array with no element type";
            return false;
        }
        return validateValueType(ast, *type.element_type, declarations,
                                 where + " array element", false,
                                 nesting + 1, traversal, error, allow_topic);
    }
    if (!type.isCustom()) return true;
    const std::string qualified = qualifiedName(ast, type);
    DeclarationMap::const_iterator found = declarations.find(qualified);
    if (found == declarations.end()) {
        error = where + " references unknown or non-imported type '" + qualified + "'";
        return false;
    }
    const DeclarationKind kind = found->second.kind;
    const bool allowed = kind == DECL_STRUCT || kind == DECL_ENUM || kind == DECL_UNION ||
                         (allow_topic && kind == DECL_TOPIC);
    if (!allowed) {
        error = where + " references non-struct type '" + qualified + "'";
        return false;
    }
    type.custom_kind = declarationToCustomKind(kind);
    if (kind == DECL_ENUM) {
        type.enum_underlying = found->second.enum_underlying;
    }
    return true;
}

bool visitLocalStruct(size_t index, const AstFile& ast,
                      const std::map<std::string, size_t>& local,
                      std::vector<int>& states, std::vector<size_t>& order,
                      size_t depth, size_t& traversal, std::string& error) {
    if (depth > IDLC_MAX_STRUCT_DEPENDENCY_DEPTH) { error = "semantic dependency depth limit exceeded"; return false; }
    if (++traversal > IDLC_MAX_SEMANTIC_TRAVERSAL) { error = "semantic traversal limit exceeded"; return false; }
    if (states[index] == 2) return true;
    if (states[index] == 1) { error = "by-value struct cycle involving '" + ast.package_name + "." + ast.structs[index].name + "'"; return false; }
    states[index] = 1;
    for (size_t i = 0; i < ast.structs[index].fields.size(); ++i) {
        const TypeRef& type = ast.structs[index].fields[i].type;
        if (!type.isCustom() || (!type.package_name.empty() && type.package_name != ast.package_name)) continue;
        std::map<std::string, size_t>::const_iterator dep = local.find(type.custom_name);
        if (dep != local.end() && !visitLocalStruct(dep->second, ast, local, states, order, depth + 1, traversal, error)) return false;
    }
    states[index] = 2;
    order.push_back(index);
    return true;
}

bool orderStructs(AstFile& ast, size_t& traversal, std::string& error) {
    std::map<std::string, size_t> local;
    for (size_t i = 0; i < ast.structs.size(); ++i) local[ast.structs[i].name] = i;
    std::vector<int> states(ast.structs.size(), 0);
    std::vector<size_t> order;
    for (size_t i = 0; i < ast.structs.size(); ++i)
        if (!visitLocalStruct(i, ast, local, states, order, 0, traversal, error)) return false;
    std::vector<StructDef> sorted;
    for (size_t i = 0; i < order.size(); ++i) sorted.push_back(ast.structs[order[i]]);
    ast.structs.swap(sorted);
    return true;
}

std::string fileDisplayName(const std::string& path) {
    size_t pos = path.find_last_of("/\\");
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

bool validateFileHeader(const AstFile& ast, std::string& error) {
    if (ast.package_declaration_count == 0 || ast.package_name.empty()) { error = ast.file_path + ": package declaration is required"; return false; }
    if (ast.package_declaration_count > 1) { error = ast.file_path + ": package may be declared only once"; return false; }
    if (!ast.package_before_imports_and_declarations) { error = ast.file_path + ": package must appear before imports and declarations"; return false; }
    if (!ast.imports_before_declarations) { error = ast.file_path + ": imports must appear before declarations"; return false; }
    return true;
}

bool collectReachableFiles(const ParseContext& ctx, const std::string& file,
                           std::set<std::string>& reachable, size_t& traversal,
                           std::string& error) {
    if (!reachable.insert(file).second) return true;
    if (++traversal > IDLC_MAX_SEMANTIC_TRAVERSAL) { error = "semantic traversal limit exceeded"; return false; }
    std::map<std::string, AstFile>::const_iterator it = ctx.file_asts.find(file);
    if (it == ctx.file_asts.end()) return true;
    for (size_t i = 0; i < it->second.imported_files.size(); ++i) {
        if (!collectReachableFiles(ctx, it->second.imported_files[i], reachable,
                                   traversal, error)) return false;
    }
    return true;
}

bool checkTypeImportVisibility(const TypeRef& type, const std::string& file_key,
                               const std::string& file_package, const ParseContext& ctx,
                               const std::map<std::string, std::string>& owners,
                               const std::set<std::string>& reachable_files,
                               const std::set<std::string>& reachable_packages,
                               const std::string& where, std::string& error) {
    if (type.isArray()) {
        if (!type.element_type) return true;
        return checkTypeImportVisibility(*type.element_type, file_key, file_package,
                                         ctx, owners, reachable_files, reachable_packages,
                                         where + " array element", error);
    }
    if (!type.isCustom()) return true;
    const std::string target_package = type.package_name.empty() ? file_package
                                                                  : type.package_name;
    const std::string qualified = target_package + "." + type.custom_name;
    std::map<std::string, std::string>::const_iterator owner = owners.find(qualified);
    if (owner == owners.end()) return true;  // 未知/重复类型由包级声明校验负责报错
    if (target_package == file_package) {
        if (owner->second != file_key
            && reachable_files.find(owner->second) == reachable_files.end()) {
            error = "file '" + fileDisplayName(file_key) + "' " + where +
                    " uses type '" + qualified + "' from '" +
                    fileDisplayName(owner->second) + "' without importing it";
            return false;
        }
    } else if (reachable_packages.find(target_package) == reachable_packages.end()) {
        error = "file '" + fileDisplayName(file_key) + "' " + where +
                " uses cross-package type '" + qualified + "' without importing package '" +
                target_package + "'";
        return false;
    }
    return true;
}

bool validateFileImportVisibility(const ParseContext& ctx, std::string& error) {
    if (ctx.file_asts.empty()) return true;

    // 记录每个声明所在的文件（同包重复声明已在包级校验中报错）
    std::map<std::string, std::string> owners;
    for (std::map<std::string, std::vector<std::string> >::const_iterator pit =
             ctx.package_files.begin(); pit != ctx.package_files.end(); ++pit) {
        for (size_t fi = 0; fi < pit->second.size(); ++fi) {
            const std::string& file = pit->second[fi];
            std::map<std::string, AstFile>::const_iterator fit = ctx.file_asts.find(file);
            if (fit == ctx.file_asts.end()) continue;
            const AstFile& fragment = fit->second;
            const std::string& pkg = fragment.package_name;
            for (size_t i = 0; i < fragment.structs.size(); ++i)
                owners[pkg + "." + fragment.structs[i].name] = file;
            for (size_t i = 0; i < fragment.enums.size(); ++i)
                owners[pkg + "." + fragment.enums[i].name] = file;
            for (size_t i = 0; i < fragment.unions.size(); ++i)
                owners[pkg + "." + fragment.unions[i].name] = file;
            for (size_t i = 0; i < fragment.topics.size(); ++i)
                owners[pkg + "." + fragment.topics[i].name] = file;
            for (size_t i = 0; i < fragment.services.size(); ++i)
                owners[pkg + "." + fragment.services[i].name] = file;
        }
    }

    size_t traversal = 0;
    for (std::map<std::string, AstFile>::const_iterator fit = ctx.file_asts.begin();
         fit != ctx.file_asts.end(); ++fit) {
        const std::string& file_key = fit->first;
        const AstFile& fragment = fit->second;
        const std::string& file_package = fragment.package_name;
        if (file_package.empty()) continue;

        std::set<std::string> reachable_files;
        if (!collectReachableFiles(ctx, file_key, reachable_files, traversal, error)) return false;
        std::set<std::string> reachable_packages;
        for (std::set<std::string>::const_iterator rit = reachable_files.begin();
             rit != reachable_files.end(); ++rit) {
            std::map<std::string, AstFile>::const_iterator rf = ctx.file_asts.find(*rit);
            if (rf != ctx.file_asts.end() && !rf->second.package_name.empty())
                reachable_packages.insert(rf->second.package_name);
        }

        // 该文件声明中引用的自定义类型 / publishes 引用必须在本文件或 import 闭包可见
        for (size_t i = 0; i < fragment.structs.size(); ++i) {
            const StructDef& st = fragment.structs[i];
            for (size_t j = 0; j < st.fields.size(); ++j) {
                if (!checkTypeImportVisibility(
                        st.fields[j].type, file_key, file_package, ctx, owners,
                        reachable_files, reachable_packages,
                        "struct '" + st.name + "' field '" + st.fields[j].name + "'", error))
                    return false;
            }
        }
        for (size_t i = 0; i < fragment.topics.size(); ++i) {
            const TopicDef& tp = fragment.topics[i];
            for (size_t j = 0; j < tp.fields.size(); ++j) {
                if (!checkTypeImportVisibility(
                        tp.fields[j].type, file_key, file_package, ctx, owners,
                        reachable_files, reachable_packages,
                        "topic '" + tp.name + "' field '" + tp.fields[j].name + "'", error))
                    return false;
            }
        }
        for (size_t i = 0; i < fragment.unions.size(); ++i) {
            const UnionDef& un = fragment.unions[i];
            const std::string where = "union '" + un.name + "'";
            if (!checkTypeImportVisibility(un.tag_enum, file_key, file_package, ctx,
                                           owners, reachable_files, reachable_packages,
                                           where + " bound enum", error)) return false;
            for (size_t j = 0; j < un.branches.size(); ++j) {
                if (!checkTypeImportVisibility(
                        un.branches[j].type, file_key, file_package, ctx, owners,
                        reachable_files, reachable_packages,
                        where + " branch '" + un.branches[j].name + "'", error))
                    return false;
            }
        }
        for (size_t i = 0; i < fragment.services.size(); ++i) {
            const ServiceDef& svc = fragment.services[i];
            for (size_t j = 0; j < svc.methods.size(); ++j) {
                const MethodDef& m = svc.methods[j];
                const std::string where = "service '" + svc.name + "' method '" + m.name + "'";
                if (!checkTypeImportVisibility(m.return_type, file_key, file_package, ctx,
                                               owners, reachable_files, reachable_packages,
                                               where + " return type", error)) return false;
                if (m.has_param && !checkTypeImportVisibility(
                        m.param.type, file_key, file_package, ctx, owners,
                        reachable_files, reachable_packages,
                        where + " parameter type", error)) return false;
            }
            for (size_t j = 0; j < svc.publishes.size(); ++j) {
                const std::string qualified = file_package + "." + svc.publishes[j];
                std::map<std::string, std::string>::const_iterator owner =
                    owners.find(qualified);
                if (owner != owners.end() && owner->second != file_key
                    && reachable_files.find(owner->second) == reachable_files.end()) {
                    error = "file '" + fileDisplayName(file_key) + "' service '" + svc.name +
                            "' publishes topic '" + qualified + "' from '" +
                            fileDisplayName(owner->second) + "' without importing it";
                    return false;
                }
            }
        }
    }
    return true;
}

std::string annotateDuplicateDeclarationError(const std::string& error,
                                              const ParseContext& ctx) {
    const std::string marker = "duplicate declaration '";
    size_t pos = error.find(marker);
    if (pos == std::string::npos) return error;
    size_t start = pos + marker.size();
    size_t end = error.find('\'', start);
    if (end == std::string::npos) return error;
    const std::string qualified = error.substr(start, end - start);
    size_t dot = qualified.rfind('.');
    if (dot == std::string::npos) return error;
    const std::string pkg = qualified.substr(0, dot);
    const std::string name = qualified.substr(dot + 1);
    std::vector<std::string> files;
    for (std::map<std::string, AstFile>::const_iterator fit = ctx.file_asts.begin();
         fit != ctx.file_asts.end(); ++fit) {
        const AstFile& fragment = fit->second;
        if (fragment.package_name != pkg) continue;
        bool found = false;
        for (size_t i = 0; i < fragment.structs.size(); ++i)
            if (fragment.structs[i].name == name) found = true;
        for (size_t i = 0; i < fragment.enums.size(); ++i)
            if (fragment.enums[i].name == name) found = true;
        for (size_t i = 0; i < fragment.unions.size(); ++i)
            if (fragment.unions[i].name == name) found = true;
        for (size_t i = 0; i < fragment.topics.size(); ++i)
            if (fragment.topics[i].name == name) found = true;
        for (size_t i = 0; i < fragment.services.size(); ++i)
            if (fragment.services[i].name == name) found = true;
        if (found) {
            const std::string display = fileDisplayName(fit->first);
            if (std::find(files.begin(), files.end(), display) == files.end())
                files.push_back(display);
        }
    }
    if (files.size() < 2) return error;
    std::string suffix = " (defined in ";
    for (size_t i = 0; i < files.size(); ++i) {
        if (i > 0) suffix += ", ";
        suffix += files[i];
    }
    suffix += ")";
    return error + suffix;
}

bool validateFile(AstFile& ast, const std::map<std::string, AstFile>& packages,
                  size_t& traversal, std::string& error, bool check_header = true) {
    if (check_header && !validateFileHeader(ast, error)) return false;

    DeclarationMap declarations;
    if (!buildVisibleDeclarations(ast, packages, declarations, traversal, error)) return false;
    for (size_t i = 0; i < ast.structs.size(); ++i) {
        std::set<std::string> fields;
        for (size_t j = 0; j < ast.structs[i].fields.size(); ++j) {
            FieldDef& field = ast.structs[i].fields[j];
            if (!fields.insert(field.name).second) { error = "struct '" + ast.structs[i].name + "' has duplicate field '" + field.name + "'"; return false; }
            if (!validateValueType(ast, field.type, declarations, "struct '" + ast.structs[i].name + "' field '" + field.name + "'", false, 0, traversal, error)) return false;
        }
        if (!validateFieldNames("struct", ast.structs[i].name, ast.structs[i].fields, error)) return false;
    }
    for (size_t i = 0; i < ast.topics.size(); ++i) {
        if (ast.topics[i].key_type != TYPE_VOID) {
            if (ast.topics[i].key_type != TYPE_UINT32 && ast.topics[i].key_type != TYPE_UINT64) {
                error = "topic '" + ast.topics[i].name + "' keyed by only supports uint32 or uint64";
                return false;
            }
            if (!isValidIdentifier(ast.topics[i].key_name)
                || isLanguageKeyword(ast.topics[i].key_name)
                || isImplementationReservedIdentifier(ast.topics[i].key_name)) {
                error = "topic '" + ast.topics[i].name + "' key name '" + ast.topics[i].key_name + "' is not a valid non-keyword identifier";
                return false;
            }
            const std::string& kn = ast.topics[i].key_name;
            if (kn == "version" || kn == "reset" || kn == "snapshot"
                || kn == "snapshot_end" || kn == "removed" || kn == "value"
                || kn == "flags" || kn == "publisher_service" || kn == "instance_id") {
                error = "topic '" + ast.topics[i].name + "' key name '" + kn
                    + "' conflicts with generated Update members";
                return false;
            }
            if (isReservedTopicKeyMacroName(kn, ast, packages)) {
                error = "topic '" + ast.topics[i].name + "' key name '" + kn
                    + "' conflicts with a preprocessor macro or reserved macro-style name";
                return false;
            }
            if (kn == ast.topics[i].name + "Update") {
                error = "topic '" + ast.topics[i].name + "' key name '" + kn
                    + "' conflicts with generated Update type name";
                return false;
            }
        }
        std::set<std::string> fields;
        for (size_t j = 0; j < ast.topics[i].fields.size(); ++j) {
            FieldDef& field = ast.topics[i].fields[j];
            if (!fields.insert(field.name).second) { error = "topic '" + ast.topics[i].name + "' has duplicate field '" + field.name + "'"; return false; }
            if (!validateValueType(ast, field.type, declarations, "topic '" + ast.topics[i].name + "' field '" + field.name + "'", false, 0, traversal, error)) return false;
        }
        if (!validateFieldNames("topic", ast.topics[i].name, ast.topics[i].fields, error)) return false;
    }
    for (size_t i = 0; i < ast.enums.size(); ++i) {
        if (!validateEnumDef(ast, ast.enums[i], error)) return false;
    }
    for (size_t i = 0; i < ast.unions.size(); ++i) {
        if (!validateUnionDef(ast, ast.unions[i], packages, declarations,
                              traversal, error)) return false;
    }
    for (size_t i = 0; i < ast.services.size(); ++i) {
        ServiceDef& service = ast.services[i];
        std::set<std::string> methods;
        for (size_t j = 0; j < service.methods.size(); ++j) {
            MethodDef& method = service.methods[j];
            if (!methods.insert(method.name).second) { error = "service '" + service.name + "' has duplicate method '" + method.name + "'"; return false; }
            if (isLanguageKeyword(method.name)) { error = "service '" + service.name + "' method name '" + method.name + "' is a language keyword"; return false; }
            if (method.has_param && (isReservedGeneratedName(method.param.name) || isLanguageKeyword(method.param.name))) { error = "service '" + service.name + "' method '" + method.name + "' parameter name '" + method.param.name + "' is reserved by generated code"; return false; }
            if (!validateValueType(ast, method.return_type, declarations, "service '" + service.name + "' method '" + method.name + "' return type", true, 0, traversal, error)) return false;
            if (method.has_param && !validateValueType(ast, method.param.type, declarations, "service '" + service.name + "' method '" + method.name + "' parameter '" + method.param.name + "'", false, 0, traversal, error)) return false;
        }
        std::set<std::string> published;
        for (size_t j = 0; j < service.publishes.size(); ++j) {
            if (!published.insert(service.publishes[j]).second) { error = "service '" + service.name + "' has duplicate publishes entry '" + service.publishes[j] + "'"; return false; }
            const std::string qualified = ast.package_name + "." + service.publishes[j];
            DeclarationMap::const_iterator found = declarations.find(qualified);
            if (found == declarations.end()) { error = "service '" + service.name + "' publishes unknown topic '" + qualified + "'"; return false; }
            if (found->second.kind != DECL_TOPIC) { error = "service '" + service.name + "' publishes non-topic '" + qualified + "'"; return false; }
        }
    }
    return orderStructs(ast, traversal, error);
}

struct ValueTypeNode {
    const StructDef* structure;
    const TopicDef*  topic;
    const UnionDef*  union_def;
    ValueTypeNode() : structure(NULL), topic(NULL), union_def(NULL) {}
};
typedef std::map<std::string, ValueTypeNode> ValueTypeMap;

void collectValueEdges(const ValueTypeNode& node, std::vector<const TypeRef*>& edges) {
    if (node.structure) {
        for (size_t i = 0; i < node.structure->fields.size(); ++i)
            edges.push_back(&node.structure->fields[i].type);
    }
    if (node.topic) {
        for (size_t i = 0; i < node.topic->fields.size(); ++i)
            edges.push_back(&node.topic->fields[i].type);
    }
    if (node.union_def) {
        for (size_t i = 0; i < node.union_def->branches.size(); ++i)
            edges.push_back(&node.union_def->branches[i].type);
    }
}

bool visitQualified(const std::string& name, const ValueTypeMap& values,
                     std::map<std::string, int>& states,
                     size_t depth, size_t& traversal, std::string& error) {
    if (depth > IDLC_MAX_STRUCT_DEPENDENCY_DEPTH) { error = "semantic dependency depth limit exceeded"; return false; }
    if (++traversal > IDLC_MAX_SEMANTIC_TRAVERSAL) { error = "semantic traversal limit exceeded"; return false; }
    if (states[name] == 2) return true;
    if (states[name] == 1) { error = "by-value struct cycle involving '" + name + "'"; return false; }
    states[name] = 1;
    const std::string package_name = name.substr(0, name.rfind('.'));
    std::vector<const TypeRef*> edges;
    collectValueEdges(values.find(name)->second, edges);
    for (size_t i = 0; i < edges.size(); ++i) {
        const TypeRef& type = *edges[i];
        if (!type.isCustom()) continue;
        const std::string target = (type.package_name.empty() ? package_name : type.package_name) + "." + type.custom_name;
        if (values.find(target) != values.end() && !visitQualified(target, values, states, depth + 1, traversal, error)) return false;
    }
    states[name] = 2;
    return true;
}

bool validateCycles(const std::map<std::string, AstFile>& packages,
                    size_t& traversal, std::string& error) {
    ValueTypeMap values;
    for (std::map<std::string, AstFile>::const_iterator p = packages.begin(); p != packages.end(); ++p) {
        for (size_t i = 0; i < p->second.structs.size(); ++i) {
            ValueTypeNode node;
            node.structure = &p->second.structs[i];
            values[p->first + "." + p->second.structs[i].name] = node;
        }
        for (size_t i = 0; i < p->second.topics.size(); ++i) {
            ValueTypeNode node;
            node.topic = &p->second.topics[i];
            values[p->first + "." + p->second.topics[i].name] = node;
        }
        for (size_t i = 0; i < p->second.unions.size(); ++i) {
            ValueTypeNode node;
            node.union_def = &p->second.unions[i];
            values[p->first + "." + p->second.unions[i].name] = node;
        }
    }
    std::map<std::string, int> states;
    for (ValueTypeMap::const_iterator it = values.begin(); it != values.end(); ++it)
        if (!visitQualified(it->first, values, states, 0, traversal, error)) return false;
    return true;
}

} // namespace

bool validateSemantics(AstFile& root, ParseContext& context, std::string& error) {
    std::map<std::string, AstFile> working = context.loaded_packages;
    if (!root.package_name.empty() && working.find(root.package_name) == working.end()) {
        working[root.package_name] = root;
    }
    size_t traversal = 0;

    if (!context.file_asts.empty()) {
        // 逐文件检查 package/import 头部顺序；声明体在合并后的包 AST 上校验
        for (std::map<std::string, AstFile>::const_iterator fit = context.file_asts.begin();
             fit != context.file_asts.end(); ++fit) {
            if (!validateFileHeader(fit->second, error)) return false;
        }
    } else {
        // 手工构造上下文的兼容路径：没有文件级 AST 信息，按旧方式校验
        for (std::map<std::string, AstFile>::iterator it = working.begin();
             it != working.end(); ++it) {
            if (!validateFile(it->second, working, traversal, error, true)) return false;
        }
    }

    if (!context.file_asts.empty()) {
        for (std::map<std::string, AstFile>::iterator it = working.begin();
             it != working.end(); ++it) {
            if (!validateFile(it->second, working, traversal, error, false)) {
                error = annotateDuplicateDeclarationError(error, context);
                return false;
            }
        }
    }
    if (root.package_name.empty()) {
        AstFile root_copy = root;
        if (!validateFile(root_copy, working, traversal, error, true)) return false;
    }

    if (!validateCEnumConstantNames(working, error)) return false;
    if (!validateFileImportVisibility(context, error)) return false;
    if (!validateCycles(working, traversal, error)) return false;

    context.loaded_packages.swap(working);
    if (!root.package_name.empty()) {
        std::map<std::string, AstFile>::const_iterator validated =
            context.loaded_packages.find(root.package_name);
        if (validated != context.loaded_packages.end()) root = validated->second;
    }
    return true;
}

} // namespace omnic
