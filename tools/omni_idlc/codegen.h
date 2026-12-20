/**************************************************************************************************
 * @file        codegen.h
 * @brief       代码生成公共工具
 * @details     omnic 编译器 C++ 和 C 代码生成器的公共基础设施，包括 FNV-1a 32 位
 *              哈希函数（与运行时 omnibinder::fnv1a_32 一致）、AST 类型到 C++/C
 *              类型名的映射函数，以及引用传递类型的判断辅助。
 *
 * @author      taoist.luo
 * @version     1.0.0
 * @date        2025-05-20
 *
 * Copyright (c) 2025 taoist.luo (https://github.com/TaoistLuo/OmniBinder)
 *
 * MIT License
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in all
 * copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *************************************************************************************************/
#ifndef BINDERC_CODEGEN_H
#define BINDERC_CODEGEN_H

#include "ast.h"
#include "parser.h"
#include <string>
#include <sstream>
#include <ostream>
#include <set>
#include <cctype>

namespace omnic {

/* @brief 把文件基名转成合法的 C 标识符片段（非字母数字一律替换为下划线并大写）
 * @note  用于生成头文件 include guard：仅替换 '.' 会让含 '-' 等字符的基名
 *        （如 sensor-a.bidl）产出非法 guard 宏，多个头文件可能折叠成同一宏而互相吞并 */
inline std::string sanitizeIdentifierPrefix(const std::string& name) {
    std::string out = name;
    for (size_t i = 0; i < out.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(out[i]);
        out[i] = static_cast<char>(std::isalnum(c) ? std::toupper(c) : '_');
    }
    return out;
}

/* @brief FNV-1a 32 位哈希
 * @param[in] str 输入字符串
 * @return 哈希值
 * @note 与运行时一致
 */
inline uint32_t fnv1a_hash(const std::string& str) {
    uint32_t hash = 0x811c9dc5u;
    for (size_t i = 0; i < str.size(); ++i) {
        hash ^= static_cast<uint8_t>(str[i]);
        hash *= 0x01000193u;
    }
    return hash;
}

/* @brief FNV-1a 组合：将 4 字节整数值混入已有哈希
 * @param[in] hash 已有哈希值
 * @param[in] value 待混入的 4 字节整数值
 * @return 组合后的哈希值
 */
inline uint32_t fnv1a_combine(uint32_t hash, uint32_t value) {
    hash ^= (value & 0xFFu);
    hash *= 0x01000193u;
    hash ^= ((value >> 8) & 0xFFu);
    hash *= 0x01000193u;
    hash ^= ((value >> 16) & 0xFFu);
    hash *= 0x01000193u;
    hash ^= ((value >> 24) & 0xFFu);
    hash *= 0x01000193u;
    return hash;
}

/* @brief 生成文件头 banner
 * @param[in,out] os 输出流
 * @param[in] generated_name 生成文件名
 * @param[in] source_idl 源 IDL 名
 * @param[in] brief 文件简要说明
 * @param[in] details 文件详细说明
 * @note C / C++ codegen 共用
 */
inline void emitGeneratedFileBanner(std::ostream& os,
                                    const std::string& generated_name,
                                    const std::string& source_idl,
                                    const char* brief,
                                    const char* details) {
    os << "/**************************************************************************************************\n";
    os << " * @file        " << generated_name << "\n";
    os << " * @brief       " << brief << "\n";
    os << " * @details     " << details << "\n";
    os << " *              Source IDL: " << source_idl << "\n";
    os << " *              This file is auto-generated. DO NOT EDIT MANUALLY.\n";
    os << " *\n";
    os << " * Copyright (c) 2025 taoist.luo (https://github.com/TaoistLuo/OmniBinder)\n";
    os << " *\n";
    os << " * MIT License\n";
    os << " *\n";
    os << " * Permission is hereby granted, free of charge, to any person obtaining a copy\n";
    os << " * of this software and associated documentation files (the \"Software\"), to deal\n";
    os << " * in the Software without restriction, including without limitation the rights\n";
    os << " * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell\n";
    os << " * copies of the Software, and to permit persons to whom the Software is\n";
    os << " * furnished to do so, subject to the following conditions:\n";
    os << " *\n";
    os << " * The above copyright notice and this permission notice shall be included in all\n";
    os << " * copies or substantial portions of the Software.\n";
    os << " *\n";
    os << " * THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR\n";
    os << " * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,\n";
    os << " * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE\n";
    os << " * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER\n";
    os << " * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,\n";
    os << " * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE\n";
    os << " * SOFTWARE.\n";
    os << " *************************************************************************************************/\n";
}

/* @brief 类型最小线长
 * @param[in] type 类型引用
 * @return 最小线长（字节）
 * @note C / C++ codegen 共用
 */
inline size_t minimumWireSize(const TypeRef& type) {
    switch (type.primitive) {
    case TYPE_BOOL:
    case TYPE_INT8:
    case TYPE_UINT8: return 1;
    case TYPE_INT16:
    case TYPE_UINT16: return 2;
    case TYPE_INT32:
    case TYPE_UINT32:
    case TYPE_FLOAT32:
    case TYPE_STRING:
    case TYPE_BYTES:
    case TYPE_ARRAY: return 4;
    case TYPE_INT64:
    case TYPE_UINT64:
    case TYPE_FLOAT64: return 8;
    case TYPE_CUSTOM:
        if (type.custom_kind == CUSTOM_ENUM) {
            switch (type.enum_underlying) {
            case TYPE_INT8:
            case TYPE_UINT8: return 1;
            case TYPE_INT16:
            case TYPE_UINT16: return 2;
            case TYPE_INT32:
            case TYPE_UINT32: return 4;
            default: return 0;
            }
        }
        return 0;
    default: return 0;
    }
}

/* @brief 计算单个方法的哈希
 * @param[in] m 方法定义
 * @param[in] ast 方法所属的 AST
 * @param[in] context 全量解析上下文（展开导入包类型）
 * @return 方法哈希
 * @note 由 method_name + param_type + return_type 组成
 */
uint32_t computeMethodHash(const MethodDef& m, const AstFile& ast,
                           const ParseContext& context);

/* @brief 计算话题的哈希
 * @param[in] t 话题定义
 * @param[in] ast 话题所属的 AST
 * @param[in] context 全量解析上下文（展开导入包类型）
 * @return 话题哈希
 * @note 由 topic_name + 按声明顺序的全部字段类型组成
 */
uint32_t computeTopicHash(const TopicDef& t, const AstFile& ast,
                          const ParseContext& context);

/* @brief 获取 C++ 类型名
 * @param[in] type 类型引用
 * @return C++ 类型名
 */
std::string cppTypeName(const TypeRef& type);

/* @brief 获取 C 类型名
 * @param[in] type 类型引用
 * @param[in] pkg 包名
 * @return C 类型名
 */
std::string cTypeName(const TypeRef& type, const std::string& pkg);

/* @brief 判断类型是否需要引用传递
 * @param[in] type 类型引用
 * @return 需要引用传递返回 true
 */
bool isReferenceType(const TypeRef& type);

/* @brief 获取基础类型的短名称
 * @param[in] p 基础类型
 * @return 短名称
 * @note 用于哈希计算
 */
inline const char* primitiveHashName(PrimitiveType p) {
    switch (p) {
    case TYPE_BOOL:    return "bool";
    case TYPE_INT8:    return "int8";
    case TYPE_UINT8:   return "uint8";
    case TYPE_INT16:   return "int16";
    case TYPE_UINT16:  return "uint16";
    case TYPE_INT32:   return "int32";
    case TYPE_UINT32:  return "uint32";
    case TYPE_INT64:   return "int64";
    case TYPE_UINT64:  return "uint64";
    case TYPE_FLOAT32: return "float";
    case TYPE_FLOAT64: return "double";
    case TYPE_STRING:  return "string";
    case TYPE_BYTES:   return "bytes";
    case TYPE_VOID:    return "void";
    default:           return "void";
    }
}

/* @brief 查找自定义类型所属的 AST
 * @param[in] owner 当前 AST（包内类型直接使用）
 * @param[in] context 全量解析上下文（含导入包）
 * @param[in] package 目标包名
 * @return AST 指针；找不到返回 NULL
 */
inline const AstFile* findTypeAst(const AstFile& owner, const ParseContext& context,
                                  const std::string& package) {
    if (owner.package_name == package) {
        return &owner;
    }
    std::map<std::string, AstFile>::const_iterator it =
        context.loaded_packages.find(package);
    return it == context.loaded_packages.end() ? NULL : &it->second;
}

/* @brief 在包 AST 中查找枚举定义 */
inline const EnumDef* findEnumDef(const AstFile& owner, const ParseContext& context,
                                  const std::string& package, const std::string& name) {
    const AstFile* ast = findTypeAst(owner, context, package);
    if (!ast) return NULL;
    for (size_t i = 0; i < ast->enums.size(); ++i) {
        if (ast->enums[i].name == name) return &ast->enums[i];
    }
    return NULL;
}

/* @brief 在包 AST 中查找 union 定义 */
inline const UnionDef* findUnionDef(const AstFile& owner, const ParseContext& context,
                                    const std::string& package, const std::string& name) {
    const AstFile* ast = findTypeAst(owner, context, package);
    if (!ast) return NULL;
    for (size_t i = 0; i < ast->unions.size(); ++i) {
        if (ast->unions[i].name == name) return &ast->unions[i];
    }
    return NULL;
}

/* @brief 生成 C 枚举常量名：<PKG>_<ENUM>_<VALUE>（三段均大写） */
inline std::string cEnumConstantName(const std::string& pkg, const std::string& enum_name,
                                     const std::string& value_name) {
    return sanitizeIdentifierPrefix(pkg) + "_" +
           sanitizeIdentifierPrefix(enum_name) + "_" +
           sanitizeIdentifierPrefix(value_name);
}

/* @brief 值类型定义顺序（struct/topic/union 混合拓扑序，用于 C/C++ 头文件生成） */
enum ValueTypeOrderKind { VALUE_TYPE_STRUCT, VALUE_TYPE_TOPIC, VALUE_TYPE_UNION };
struct ValueTypeOrderEntry {
    ValueTypeOrderKind kind;
    size_t index;
};

struct ValueTypeOrderBuilder {
    const AstFile& ast;
    std::map<std::string, size_t> structs;
    std::map<std::string, size_t> topics;
    std::map<std::string, size_t> unions;
    std::map<std::string, int> states;
    std::vector<ValueTypeOrderEntry> order;

    explicit ValueTypeOrderBuilder(const AstFile& a) : ast(a) {
        for (size_t i = 0; i < ast.structs.size(); ++i)
            structs[ast.structs[i].name] = i;
        for (size_t i = 0; i < ast.topics.size(); ++i)
            topics[ast.topics[i].name] = i;
        for (size_t i = 0; i < ast.unions.size(); ++i)
            unions[ast.unions[i].name] = i;
    }

    void visitRef(const TypeRef& type) {
        if (type.isArray()) {
            // C++ 的 array<T> 是 std::vector<T>，C 的数组结构体持有 T*
            // 并依赖前置声明；数组是间接容器，不计入完整按值依赖。
            return;
        }
        if (!type.isCustom()) return;
        if (!type.package_name.empty() && type.package_name != ast.package_name) return;
        std::map<std::string, size_t>::const_iterator s = structs.find(type.custom_name);
        if (s != structs.end()) { visitStruct(s->second); return; }
        std::map<std::string, size_t>::const_iterator t = topics.find(type.custom_name);
        if (t != topics.end()) { visitTopic(t->second); return; }
        std::map<std::string, size_t>::const_iterator u = unions.find(type.custom_name);
        if (u != unions.end()) visitUnion(u->second);
    }

    void visitStruct(size_t index) {
        const std::string key = "S|" + ast.structs[index].name;
        if (states[key] == 2) return;
        if (states[key] == 1) return; // 环已由语义校验拒绝
        states[key] = 1;
        for (size_t i = 0; i < ast.structs[index].fields.size(); ++i)
            visitRef(ast.structs[index].fields[i].type);
        states[key] = 2;
        ValueTypeOrderEntry e; e.kind = VALUE_TYPE_STRUCT; e.index = index;
        order.push_back(e);
    }

    void visitTopic(size_t index) {
        const std::string key = "T|" + ast.topics[index].name;
        if (states[key] == 2) return;
        if (states[key] == 1) return;
        states[key] = 1;
        for (size_t i = 0; i < ast.topics[index].fields.size(); ++i)
            visitRef(ast.topics[index].fields[i].type);
        states[key] = 2;
        ValueTypeOrderEntry e; e.kind = VALUE_TYPE_TOPIC; e.index = index;
        order.push_back(e);
    }

    void visitUnion(size_t index) {
        const std::string key = "U|" + ast.unions[index].name;
        if (states[key] == 2) return;
        if (states[key] == 1) return;
        states[key] = 1;
        for (size_t i = 0; i < ast.unions[index].branches.size(); ++i)
            visitRef(ast.unions[index].branches[i].type);
        states[key] = 2;
        ValueTypeOrderEntry e; e.kind = VALUE_TYPE_UNION; e.index = index;
        order.push_back(e);
    }

    std::vector<ValueTypeOrderEntry> build() {
        for (size_t i = 0; i < ast.structs.size(); ++i) visitStruct(i);
        for (size_t i = 0; i < ast.topics.size(); ++i) visitTopic(i);
        for (size_t i = 0; i < ast.unions.size(); ++i) visitUnion(i);
        return order;
    }
};

inline std::vector<ValueTypeOrderEntry> orderedValueTypes(const AstFile& ast) {
    ValueTypeOrderBuilder builder(ast);
    return builder.build();
}

/* @brief 获取包生成代码的输出基名（不含 .h/.cpp 后缀）
 * @param[in] context 全量解析上下文
 * @param[in] package 目标包名
 * @return 单文件包返回源文件基名（保持既有输出名）；多文件包默认返回 "<package>.bidl" */
inline std::string packageOutputBasename(const ParseContext& context,
                                         const std::string& package) {
    std::map<std::string, std::string>::const_iterator out =
        context.package_output_basenames.find(package);
    if (out != context.package_output_basenames.end() && !out->second.empty()) {
        return out->second;
    }
    std::map<std::string, AstFile>::const_iterator loaded =
        context.loaded_packages.find(package);
    if (loaded != context.loaded_packages.end()) {
        const std::string& path = loaded->second.file_path;
        size_t slash = path.find_last_of("/\\");
        std::string base = slash == std::string::npos ? path : path.substr(slash + 1);
        if (!base.empty()) return base;
    }
    return package + ".bidl";
}

/* @brief 递归计算类型布局哈希
 * @param[in] t 类型引用
 * @param[in] ast 当前类型所属 AST（字段相对包解析基准）
 * @param[in] context 全量解析上下文，用于展开导入包中的结构体
 * @param[in,out] visited 已展开类型的 FQN 集合，防止递归类型无限展开
 * @return 类型布局哈希
 * @note 字段名/变量名不参与哈希；仅按声明顺序哈希字段类型。
 *       自定义类型哈希 FQN，并递归展开其字段类型，因此任意深度的
 *       类型布局变化都会传播到包含它的方法/topic hash。
 */
inline uint32_t hashTypeRef(const TypeRef& t, const AstFile& ast,
                            const ParseContext& context,
                            std::set<std::string>& visited) {
    switch (t.primitive) {
    case TYPE_ARRAY:
        if (t.element_type) {
            return fnv1a_combine(fnv1a_hash("[]"),
                                 hashTypeRef(*t.element_type, ast, context, visited));
        }
        return fnv1a_hash("[]");
    case TYPE_CUSTOM: {
        const std::string package = t.package_name.empty() ? ast.package_name
                                                           : t.package_name;
        const std::string fqn = package + "." + t.custom_name;
        uint32_t hash = fnv1a_hash(fqn);

        // 递归类型：只保留类型身份，不再展开同一条引用链，避免无限递归。
        if (visited.find(fqn) != visited.end()) {
            return hash;
        }

        const AstFile* type_ast = findTypeAst(ast, context, package);
        if (!type_ast) {
            return hash;
        }

        // enum：只包含类型身份 + 底层类型，不包含值列表，新增枚举值不改变既有 hash。
        for (size_t i = 0; i < type_ast->enums.size(); ++i) {
            if (type_ast->enums[i].name == t.custom_name) {
                hash = fnv1a_combine(hash, fnv1a_hash("enum"));
                hash = fnv1a_combine(hash,
                    fnv1a_hash(primitiveHashName(type_ast->enums[i].underlying)));
                return hash;
            }
        }

        // union：包含绑定 enum 的身份/底层类型以及全部分支签名（含分支名、tag 名与数值）。
        for (size_t i = 0; i < type_ast->unions.size(); ++i) {
            const UnionDef& definition = type_ast->unions[i];
            if (definition.name != t.custom_name) continue;
            visited.insert(fqn);
            hash = fnv1a_combine(hash, fnv1a_hash("union"));
            const std::string tag_package = definition.tag_enum.package_name.empty()
                ? package : definition.tag_enum.package_name;
            hash = fnv1a_combine(hash,
                fnv1a_hash(tag_package + "." + definition.tag_enum.custom_name));
            const EnumDef* bound_enum = findEnumDef(*type_ast, context, tag_package,
                                                    definition.tag_enum.custom_name);
            PrimitiveType underlying = bound_enum
                ? bound_enum->underlying : definition.tag_enum.enum_underlying;
            hash = fnv1a_combine(hash, fnv1a_hash(primitiveHashName(underlying)));
            hash = fnv1a_combine(hash,
                static_cast<uint32_t>(definition.branches.size()));
            for (size_t j = 0; j < definition.branches.size(); ++j) {
                const UnionBranchDef& branch = definition.branches[j];
                hash = fnv1a_combine(hash, fnv1a_hash(branch.name));
                hash = fnv1a_combine(hash, fnv1a_hash(branch.tag_member));
                hash = fnv1a_combine(hash, static_cast<uint32_t>(branch.tag_value));
                hash = fnv1a_combine(hash,
                    hashTypeRef(branch.type, *type_ast, context, visited));
            }
            return hash;
        }

        const StructDef* definition = NULL;
        for (size_t i = 0; i < type_ast->structs.size(); ++i) {
            if (type_ast->structs[i].name == t.custom_name) {
                definition = &type_ast->structs[i];
                break;
            }
        }
        if (!definition) {
            return hash;
        }

        visited.insert(fqn);
        for (size_t i = 0; i < definition->fields.size(); ++i) {
            hash = fnv1a_combine(hash,
                hashTypeRef(definition->fields[i].type, *type_ast, context, visited));
        }
        return hash;
    }
    default:
        return fnv1a_hash(primitiveHashName(t.primitive));
    }
}

inline uint32_t computeMethodHash(const MethodDef& m, const AstFile& ast,
                                  const ParseContext& context) {
    std::set<std::string> visited;
    uint32_t hash = fnv1a_hash(m.name);
    if (m.has_param) {
        hash = fnv1a_combine(hash, hashTypeRef(m.param.type, ast, context, visited));
    }
    hash = fnv1a_combine(hash, hashTypeRef(m.return_type, ast, context, visited));
    return hash;
}

inline uint32_t computeTopicHash(const TopicDef& t, const AstFile& ast,
                                 const ParseContext& context) {
    std::set<std::string> visited;
    uint32_t hash = fnv1a_hash(t.name);
    for (size_t i = 0; i < t.fields.size(); ++i) {
        hash = fnv1a_combine(hash,
            hashTypeRef(t.fields[i].type, ast, context, visited));
    }
    return hash;
}

} // namespace omnic

#endif // BINDERC_CODEGEN_H
