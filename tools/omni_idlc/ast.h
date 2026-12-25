/**************************************************************************************************
 * @file        ast.h
 * @brief       IDL 抽象语法树定义
 * @details     定义 omnic 编译器的 AST 节点类型，包括基础类型枚举（PrimitiveType）、
 *              类型引用（TypeRef，支持深拷贝的递归结构）、字段/参数/方法/结构体/话题/
 *              服务的定义节点，以及整个 IDL 文件的顶层 AST 容器（AstFile）。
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
#ifndef BINDERC_AST_H
#define BINDERC_AST_H

#include <string>
#include <vector>
#include <stdint.h>

namespace omnic {

// 基础类型枚举
enum PrimitiveType {
    TYPE_BOOL, TYPE_INT8, TYPE_UINT8, TYPE_INT16, TYPE_UINT16,
    TYPE_INT32, TYPE_UINT32, TYPE_INT64, TYPE_UINT64,
    TYPE_FLOAT32, TYPE_FLOAT64, TYPE_STRING, TYPE_BYTES,
    TYPE_VOID, TYPE_CUSTOM, TYPE_ARRAY
};

// 自定义类型实际种类（由 semantic validator 解析后填入 TypeRef）
enum CustomTypeKind {
    CUSTOM_UNKNOWN = 0,
    CUSTOM_STRUCT,
    CUSTOM_TOPIC,
    CUSTOM_ENUM,
    CUSTOM_UNION
};

/**
 * @brief 类型引用
 */
struct TypeRef {
    PrimitiveType primitive;
    std::string   custom_name;   // TYPE_CUSTOM 时使用
    std::string   package_name;  // 跨包引用时使用（如 common.Point 中的 "common"）
    TypeRef*      element_type;  // TYPE_ARRAY 时使用

    // 语义校验阶段解析的缓存，便于代码生成/CLI 直接判断自定义类型种类；
    // 未校验的 AST 保持 CUSTOM_UNKNOWN，旧版 struct 生成行为不受影响。
    CustomTypeKind custom_kind;
    PrimitiveType  enum_underlying; // TYPE_CUSTOM 且 custom_kind==CUSTOM_ENUM 时有效
    int64_t        enum_first_value; // 枚举第一个声明值，用于生成默认构造值
    
    TypeRef() : primitive(TYPE_VOID), element_type(NULL)
              , custom_kind(CUSTOM_UNKNOWN), enum_underlying(TYPE_INT32)
              , enum_first_value(0) {}
    ~TypeRef() { delete element_type; }
    
    /* @brief 拷贝构造函数
     * @param[in] other 源对象
     * @note 深拷贝 element_type
     */
    TypeRef(const TypeRef& other)
        : primitive(other.primitive)
        , custom_name(other.custom_name)
        , package_name(other.package_name)
        , element_type(other.element_type ? new TypeRef(*other.element_type) : NULL)
        , custom_kind(other.custom_kind)
        , enum_underlying(other.enum_underlying)
        , enum_first_value(other.enum_first_value)
    {}
    
    /* @brief 赋值运算符
     * @param[in] other 源对象
     * @return 自身引用
     * @note 深拷贝 element_type
     */
    TypeRef& operator=(const TypeRef& other) {
        if (this != &other) {
            primitive = other.primitive;
            custom_name = other.custom_name;
            package_name = other.package_name;
            custom_kind = other.custom_kind;
            enum_underlying = other.enum_underlying;
            enum_first_value = other.enum_first_value;
            delete element_type;
            element_type = other.element_type ? new TypeRef(*other.element_type) : NULL;
        }
        return *this;
    }
    
    bool isVoid() const { return primitive == TYPE_VOID; }
    bool isCustom() const { return primitive == TYPE_CUSTOM; }
    bool isArray() const { return primitive == TYPE_ARRAY; }
};

/**
 * @brief 字段定义
 */
struct FieldDef {
    TypeRef     type;
    std::string name;
};

/**
 * @brief 结构体定义
 */
struct StructDef {
    std::string name;
    std::vector<FieldDef> fields;
};

/**
 * @brief 枚举值定义
 */
struct EnumValueDef {
    std::string name;
    int64_t     value;
};

/**
 * @brief 枚举定义（顶层类型）
 */
struct EnumDef {
    std::string name;
    PrimitiveType underlying;   // int8/uint8/int16/uint16/int32/uint32，默认 int32
    std::vector<EnumValueDef> values;

    EnumDef() : underlying(TYPE_INT32) {}
};

/**
 * @brief tagged union 分支定义
 */
struct UnionBranchDef {
    TypeRef     type;
    std::string name;
    std::string tag_member; // 绑定 enum 的成员名
    std::string tag_qualifier; // 可选的限定前缀（pkg、Enum 或 pkg.Enum）
    int64_t     tag_value;  // 校验阶段由 tag_member 解析

    UnionBranchDef() : tag_value(0) {}
};

/**
 * @brief tagged union 定义（顶层类型）
 */
struct UnionDef {
    std::string name;
    TypeRef     tag_enum;   // TYPE_CUSTOM，指向绑定 enum
    std::vector<UnionBranchDef> branches;
};

/**
 * @brief 话题定义
 */
struct TopicDef {
    std::string name;
    std::vector<FieldDef> fields;
};

/**
 * @brief 方法参数
 */
struct ParamDef {
    TypeRef     type;
    std::string name;
};

/**
 * @brief 方法定义
 */
struct MethodDef {
    std::string name;
    TypeRef     return_type;
    ParamDef    param;       // 最多一个参数
    bool        has_param;
    
    MethodDef() : has_param(false) {}
};

/**
 * @brief 服务定义
 */
struct ServiceDef {
    std::string name;
    std::vector<MethodDef> methods;
    std::vector<std::string> publishes;       // 发布的话题名
    std::vector<uint32_t>    publish_periods;  // 与 publishes 对齐的周期（ms，0=只发一次）
};

/**
 * @brief 整个 IDL 文件的 AST
 */
struct AstFile {
    std::string package_name;
    std::string file_path;                  // 源文件路径
    std::vector<std::string> imports;       // import 路径列表
    std::vector<std::string> imported_packages; // 解析后的直接导入包列表
    std::vector<std::string> imported_files;    // 解析后的直接导入文件规范路径
    std::vector<StructDef>  structs;
    std::vector<EnumDef>    enums;
    std::vector<UnionDef>   unions;
    std::vector<TopicDef>   topics;
    std::vector<ServiceDef> services;

    // 由 Parser 设置，使声明顺序策略在语义验证阶段仍可检查
    bool imports_before_declarations;
    bool package_before_imports_and_declarations;
    size_t package_declaration_count;

    AstFile()
        : imports_before_declarations(true)
        , package_before_imports_and_declarations(true)
        , package_declaration_count(0) {}
};

} // namespace omnic

#endif // BINDERC_AST_H
