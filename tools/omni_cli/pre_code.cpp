/**************************************************************************************************
 * @file        pre_code.cpp
 * @brief       omni-cli pre-code 命令辅助实现
 *************************************************************************************************/
#include "pre_code.h"
#include "type_resolver.h"
#include "simple_json.h"

#include <map>
#include <set>
#include <sstream>

namespace omni_cli {

namespace {

const size_t kMaxTemplateDepth = 32;

const omnic::StructDef* findStruct(const omnic::ParseContext& ctx,
                                   const std::string& package,
                                   const std::string& name) {
    std::map<std::string, omnic::AstFile>::const_iterator it =
        ctx.loaded_packages.find(package);
    if (it == ctx.loaded_packages.end()) {
        return NULL;
    }
    const omnic::AstFile& ast = it->second;
    for (size_t i = 0; i < ast.structs.size(); ++i) {
        if (ast.structs[i].name == name) {
            return &ast.structs[i];
        }
    }
    return NULL;
}

const omnic::EnumDef* findEnum(const omnic::ParseContext& ctx,
                               const std::string& package,
                               const std::string& name) {
    std::map<std::string, omnic::AstFile>::const_iterator it =
        ctx.loaded_packages.find(package);
    if (it == ctx.loaded_packages.end()) return NULL;
    const omnic::AstFile& ast = it->second;
    for (size_t i = 0; i < ast.enums.size(); ++i) {
        if (ast.enums[i].name == name) return &ast.enums[i];
    }
    return NULL;
}

const omnic::UnionDef* findUnion(const omnic::ParseContext& ctx,
                                 const std::string& package,
                                 const std::string& name) {
    std::map<std::string, omnic::AstFile>::const_iterator it =
        ctx.loaded_packages.find(package);
    if (it == ctx.loaded_packages.end()) return NULL;
    const omnic::AstFile& ast = it->second;
    for (size_t i = 0; i < ast.unions.size(); ++i) {
        if (ast.unions[i].name == name) return &ast.unions[i];
    }
    return NULL;
}

bool buildValueTemplate(const omnic::ParseContext& ctx,
                        const std::string& package,
                        const omnic::TypeRef& type,
                        size_t depth,
                        std::set<std::string>& active_structs,
                        simple_json::Value& out,
                        std::string& error) {
    if (depth > kMaxTemplateDepth) {
        error = "IDL type nesting too deep for parameter template";
        return false;
    }

    switch (type.primitive) {
    case omnic::TYPE_BOOL:
        out = simple_json::Value(false);
        return true;
    case omnic::TYPE_INT8:
    case omnic::TYPE_UINT8:
    case omnic::TYPE_INT16:
    case omnic::TYPE_UINT16:
    case omnic::TYPE_INT32:
    case omnic::TYPE_UINT32:
    case omnic::TYPE_INT64:
    case omnic::TYPE_UINT64:
        out = simple_json::Value(static_cast<int64_t>(0));
        return true;
    case omnic::TYPE_FLOAT32:
    case omnic::TYPE_FLOAT64:
        out = simple_json::Value(0.0);
        return true;
    case omnic::TYPE_STRING:
        out = simple_json::Value(std::string());
        return true;
    case omnic::TYPE_BYTES:
        error = "type 'bytes' is not supported by JSON call mode";
        return false;
    case omnic::TYPE_ARRAY: {
        simple_json::Value array;
        array.setArray();
        if (type.element_type) {
            // 数组默认填一个示例元素，便于看到元素字段结构；元素无法编码
            // （例如 bytes 或递归结构）时回退为空数组，空数组本身可正常编码。
            simple_json::Value element;
            std::string element_error;
            std::set<std::string> element_active = active_structs;
            if (buildValueTemplate(ctx, package, *type.element_type, depth + 1,
                                   element_active, element, element_error)) {
                array.push(element);
            }
        }
        out = array;
        return true;
    }
    case omnic::TYPE_CUSTOM: {
        const std::string struct_package = type.package_name.empty()
            ? package : type.package_name;
        const std::string qualified = struct_package + "." + type.custom_name;
        const omnic::EnumDef* enumDef = findEnum(ctx, struct_package, type.custom_name);
        if (enumDef) {
            if (enumDef->values.empty()) {
                error = "enum '" + qualified + "' has no values";
                return false;
            }
            out = simple_json::Value(enumDef->values[0].name);
            return true;
        }
        const omnic::UnionDef* unionDef = findUnion(ctx, struct_package, type.custom_name);
        if (unionDef) {
            out.setObject();
            return true;
        }
        if (active_structs.find(qualified) != active_structs.end()) {
            error = "recursive struct '" + qualified +
                    "' cannot be expanded into a finite template";
            return false;
        }
        const omnic::StructDef* def = findStruct(ctx, struct_package, type.custom_name);
        if (!def) {
            error = "struct '" + type.custom_name + "' not found in package '" +
                    struct_package + "'";
            return false;
        }
        active_structs.insert(qualified);
        simple_json::Value object;
        object.setObject();
        for (size_t i = 0; i < def->fields.size(); ++i) {
            const omnic::FieldDef& field = def->fields[i];
            const std::string field_package = field.type.package_name.empty()
                ? struct_package : field.type.package_name;
            simple_json::Value field_value;
            std::string field_error;
            if (!buildValueTemplate(ctx, field_package, field.type, depth + 1,
                                    active_structs, field_value, field_error)) {
                active_structs.erase(qualified);
                error = "field '" + field.name + "' of struct '" + def->name +
                        "': " + field_error;
                return false;
            }
            object.set(field.name, field_value);
        }
        active_structs.erase(qualified);
        out = object;
        return true;
    }
    default:
        error = "unsupported IDL type in parameter template";
        return false;
    }
}

} // namespace

bool buildMethodParamTemplate(const omnic::ParseContext& ctx,
                              const std::string& package,
                              const omnic::TypeRef& type,
                              std::string& arg_out,
                              std::string& error) {
    error.clear();
    arg_out.clear();
    if (type.primitive == omnic::TYPE_BYTES) {
        error = "parameter type 'bytes' is not supported by JSON call mode";
        return false;
    }

    // 标量：沿用 call 命令的 JSON 模式输入约定（标量传裸值，不包 JSON 引号）。
    if (type.primitive == omnic::TYPE_CUSTOM && type.custom_kind == omnic::CUSTOM_ENUM) {
        const std::string enum_package = type.package_name.empty()
            ? package : type.package_name;
        const omnic::EnumDef* enumDef = findEnum(ctx, enum_package, type.custom_name);
        if (!enumDef || enumDef->values.empty()) {
            error = "enum '" + type.custom_name + "' not found or has no values";
            return false;
        }
        arg_out = enumDef->values[0].name;
        return true;
    }
    if (isScalarCliType(type)) {
        switch (type.primitive) {
        case omnic::TYPE_BOOL:
            arg_out = "false";
            break;
        case omnic::TYPE_STRING:
            // 空字符串会导致 call 命令按“未提供参数”处理，模板给一个非空可编辑占位值。
            arg_out = "text";
            break;
        default:
            arg_out = "0";
            break;
        }
        return true;
    }

    simple_json::Value root;
    std::set<std::string> active_structs;
    if (!buildValueTemplate(ctx, package, type, 0, active_structs, root, error)) {
        return false;
    }
    arg_out = root.toString(false, 0);
    return true;
}

bool buildMethodParamTemplateByName(const omnic::ParseContext& ctx,
                                    const std::string& package,
                                    const std::string& type_name,
                                    std::string& arg_out,
                                    std::string& error) {
    error.clear();
    arg_out.clear();
    if (type_name.empty()) {
        error = "parameter type is empty";
        return false;
    }
    omnic::TypeRef type;
    if (!findTypeRef(&ctx, type_name, package, type)) {
        error = "type '" + type_name + "' not found in IDL";
        return false;
    }
    return buildMethodParamTemplate(ctx, package, type, arg_out, error);
}

std::string shellQuoteArgument(const std::string& value) {
    if (value.empty()) {
        return "''";
    }
    bool safe = true;
    for (size_t i = 0; i < value.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(value[i]);
        const bool alnum = (c >= '0' && c <= '9')
            || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        const bool punctuation = c == '_' || c == '@' || c == '%' || c == '+'
            || c == '=' || c == ':' || c == ',' || c == '.' || c == '/'
            || c == '-';
        if (!alnum && !punctuation) {
            safe = false;
            break;
        }
    }
    if (safe) {
        return value;
    }

    std::string quoted;
    quoted.reserve(value.size() + 2);
    quoted += '\'';
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] == '\'') {
            quoted += "'\\''";
        } else {
            quoted += value[i];
        }
    }
    quoted += '\'';
    return quoted;
}

std::string formatPreCodeCommand(const PreCodeInvocation& inv) {
    const std::string program = inv.program.empty() ? "omni-cli" : inv.program;
    std::ostringstream out;
    out << shellQuoteArgument(program)
        << " --ip " << shellQuoteArgument(inv.host)
        << " --port " << static_cast<unsigned int>(inv.port)
        << " --idl " << shellQuoteArgument(inv.idl_path)
        << " --id " << shellQuoteArgument(inv.instance_id)
        << " call " << shellQuoteArgument(inv.service_name)
        << " " << shellQuoteArgument(inv.method_name);
    if (inv.has_param) {
        out << " " << shellQuoteArgument(inv.param_arg);
    }
    return out.str();
}

} // namespace omni_cli
