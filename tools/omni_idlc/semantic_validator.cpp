#include "semantic_validator.h"

#include <algorithm>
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
        "virtual", "void", "volatile", "wchar_t", "while"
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

enum DeclarationKind { DECL_STRUCT, DECL_TOPIC, DECL_SERVICE };
typedef std::map<std::string, DeclarationKind> DeclarationMap;
typedef std::map<std::string, const StructDef*> StructMap;

std::string qualifiedName(const AstFile& ast, const TypeRef& type) {
    return (type.package_name.empty() ? ast.package_name : type.package_name) +
           "." + type.custom_name;
}

bool addDeclaration(const AstFile& ast, const std::string& name,
                    DeclarationKind kind, DeclarationMap& declarations,
                    std::string& error) {
    if (isLanguageKeyword(name)) {
        error = "declaration name '" + ast.package_name + "." + name + "' is a language keyword";
        return false;
    }
    const std::string qualified = ast.package_name + "." + name;
    if (!declarations.insert(std::make_pair(qualified, kind)).second) {
        error = "duplicate declaration '" + qualified + "'";
        return false;
    }
    return true;
}

bool collectDeclarations(const AstFile& ast, DeclarationMap& declarations,
                         std::string& error) {
    for (size_t i = 0; i < ast.structs.size(); ++i)
        if (!addDeclaration(ast, ast.structs[i].name, DECL_STRUCT, declarations, error)) return false;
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

bool validateValueType(const AstFile& ast, const TypeRef& type,
                       const DeclarationMap& declarations,
                       const std::string& where, bool allow_void,
                       size_t nesting, size_t& traversal, std::string& error) {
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
                                 nesting + 1, traversal, error);
    }
    if (!type.isCustom()) return true;
    const std::string qualified = qualifiedName(ast, type);
    DeclarationMap::const_iterator found = declarations.find(qualified);
    if (found == declarations.end()) {
        error = where + " references unknown or non-imported type '" + qualified + "'";
        return false;
    }
    if (found->second != DECL_STRUCT) {
        error = where + " references non-struct type '" + qualified + "'";
        return false;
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
            const FieldDef& field = ast.structs[i].fields[j];
            if (!fields.insert(field.name).second) { error = "struct '" + ast.structs[i].name + "' has duplicate field '" + field.name + "'"; return false; }
            if (!validateValueType(ast, field.type, declarations, "struct '" + ast.structs[i].name + "' field '" + field.name + "'", false, 0, traversal, error)) return false;
        }
        if (!validateFieldNames("struct", ast.structs[i].name, ast.structs[i].fields, error)) return false;
    }
    for (size_t i = 0; i < ast.topics.size(); ++i) {
        std::set<std::string> fields;
        for (size_t j = 0; j < ast.topics[i].fields.size(); ++j) {
            const FieldDef& field = ast.topics[i].fields[j];
            if (!fields.insert(field.name).second) { error = "topic '" + ast.topics[i].name + "' has duplicate field '" + field.name + "'"; return false; }
            if (!validateValueType(ast, field.type, declarations, "topic '" + ast.topics[i].name + "' field '" + field.name + "'", false, 0, traversal, error)) return false;
        }
        if (!validateFieldNames("topic", ast.topics[i].name, ast.topics[i].fields, error)) return false;
    }
    for (size_t i = 0; i < ast.services.size(); ++i) {
        const ServiceDef& service = ast.services[i];
        std::set<std::string> methods;
        for (size_t j = 0; j < service.methods.size(); ++j) {
            const MethodDef& method = service.methods[j];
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
            if (found->second != DECL_TOPIC) { error = "service '" + service.name + "' publishes non-topic '" + qualified + "'"; return false; }
        }
    }
    return orderStructs(ast, traversal, error);
}

bool visitQualified(const std::string& name, const StructMap& structs,
                     std::map<std::string, int>& states,
                     size_t depth, size_t& traversal, std::string& error) {
    if (depth > IDLC_MAX_STRUCT_DEPENDENCY_DEPTH) { error = "semantic dependency depth limit exceeded"; return false; }
    if (++traversal > IDLC_MAX_SEMANTIC_TRAVERSAL) { error = "semantic traversal limit exceeded"; return false; }
    if (states[name] == 2) return true;
    if (states[name] == 1) { error = "by-value struct cycle involving '" + name + "'"; return false; }
    states[name] = 1;
    const StructDef& def = *structs.find(name)->second;
    const std::string package_name = name.substr(0, name.rfind('.'));
    for (size_t i = 0; i < def.fields.size(); ++i) {
        const TypeRef& type = def.fields[i].type;
        if (!type.isCustom()) continue;
        const std::string target = (type.package_name.empty() ? package_name : type.package_name) + "." + type.custom_name;
        if (structs.find(target) != structs.end() && !visitQualified(target, structs, states, depth + 1, traversal, error)) return false;
    }
    states[name] = 2;
    return true;
}

bool validateCycles(const std::map<std::string, AstFile>& packages,
                    size_t& traversal, std::string& error) {
    StructMap structs;
    for (std::map<std::string, AstFile>::const_iterator p = packages.begin(); p != packages.end(); ++p)
        for (size_t i = 0; i < p->second.structs.size(); ++i) structs[p->first + "." + p->second.structs[i].name] = &p->second.structs[i];
    std::map<std::string, int> states;
    for (StructMap::const_iterator it = structs.begin(); it != structs.end(); ++it)
        if (!visitQualified(it->first, structs, states, 0, traversal, error)) return false;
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
