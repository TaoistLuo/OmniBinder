#include "codegen_c.h"
#include "codegen_c_internal.h"
#include <cctype>
#include <vector>

namespace omnic {

static const TopicDef* findTopicDef(const AstFile& ast, const std::string& name) {
    for (size_t i = 0; i < ast.topics.size(); ++i) {
        if (ast.topics[i].name == name) return &ast.topics[i];
    }
    return NULL;
}

/* @brief 获取自定义类型的 C 函数名前缀
 * @param[in] type 类型引用
 * @param[in] pkg 包名
 * @return C 函数名前缀
 * @note 跨包时用 package_name，本包时用 pkg
 */
static std::string cTypePrefix(const TypeRef& type, const std::string& pkg) {
    if (!type.package_name.empty()) {
        return type.package_name + "_" + type.custom_name;
    }
    return pkg + "_" + type.custom_name;
}

static std::string cDestroyPrefix(const TypeRef& type, const std::string& pkg) {
    if (type.isArray()) {
        return cArrayTypeName(type, pkg);
    }
    if (type.isCustom()) {
        return cTypePrefix(type, pkg);
    }
    return std::string();
}

static const char* cScalarReadFunc(const TypeRef& type) {
    if (isCEnumType(type)) return primitiveReadFunc(type.enum_underlying);
    return primitiveReadFunc(type.primitive);
}

static const char* cScalarWriteFunc(const TypeRef& type) {
    if (isCEnumType(type)) return primitiveWriteFunc(type.enum_underlying);
    return primitiveWriteFunc(type.primitive);
}

static void emitScalarRead(std::ostream& os, const TypeRef& type,
                           const std::string& var, const std::string& buf,
                           const std::string& indent) {
    const char* fn = cScalarReadFunc(type);
    if (fn) os << indent << var << " = " << fn << "(" << buf << ");\n";
    else os << indent << var << " = 0;\n";
}

static void emitScalarWrite(std::ostream& os, const TypeRef& type,
                            const std::string& var, const std::string& buf,
                            const std::string& indent) {
    const char* fn = cScalarWriteFunc(type);
    if (fn) os << indent << fn << "(" << buf << ", " << var << ");\n";
}

static void emitPrimitiveRead(std::ostream& os, PrimitiveType p,
                              const std::string& var, const std::string& buf,
                              const std::string& indent) {
    const char* fn = primitiveReadFunc(p);
    if (fn) {
        os << indent << var << " = " << fn << "(" << buf << ");\n";
    } else {
        os << indent << var << " = 0;\n";
    }
}

static void emitPrimitiveWrite(std::ostream& os, PrimitiveType p,
                               const std::string& var, const std::string& buf,
                               const std::string& indent) {
    const char* fn = primitiveWriteFunc(p);
    if (fn) {
        os << indent << fn << "(" << buf << ", " << var << ");\n";
    }
}

static void emitValueInit(std::ostream& os, const TypeRef& type,
                          const std::string& expr, const std::string& pkg,
                          const std::string& indent) {
    if (isCCompositeValueType(type)) {
        os << indent << cDestroyPrefix(type, pkg) << "_init(&" << expr << ");\n";
    }
}

static void emitValueDestroy(std::ostream& os, const TypeRef& type,
                             const std::string& expr, const std::string& pkg,
                             const std::string& indent) {
    if (type.primitive == TYPE_STRING || type.primitive == TYPE_BYTES) {
        os << indent << "if (" << expr << ") { omni_free(" << expr << "); }\n";
    } else if (isCCompositeValueType(type)) {
        os << indent << cDestroyPrefix(type, pkg) << "_destroy(&" << expr << ");\n";
    }
}

/* @brief 生成 C 值类型深拷贝片段
 * @param[in,out] os 输出流
 * @param[in] type 要拷贝的类型
 * @param[in] dst 目标表达式（已初始化/可覆盖的存储）
 * @param[in] src 源表达式
 * @param[in] dst_len 目标长度表达式（仅 bytes 使用）
 * @param[in] src_len 源长度表达式（仅 bytes 使用）
 * @param[in] fail_action 失败时执行的 C 语句（带分号）
 * @note string/bytes 负责新分配，array/custom 调用生成的 *_copy；
 *       目标顶层已 init，失败由调用方 *_copy 的 fail 标签统一清理。
 */
static void emitValueCopy(std::ostream& os, const TypeRef& type,
                          const std::string& dst, const std::string& src,
                          const std::string& dst_len, const std::string& src_len,
                          const std::string& pkg, const std::string& indent,
                          const std::string& fail_action) {
    if (isCEnumType(type)) {
        os << indent << dst << " = " << src << ";\n";
        return;
    }
    if (type.isArray()) {
        os << indent << "if (!" << cArrayTypeName(type, pkg) << "_copy(&" << dst
           << ", &" << src << ")) { " << fail_action << " }\n";
        return;
    }
    if (type.isCustom()) {
        os << indent << "if (!" << cTypePrefix(type, pkg) << "_copy(&" << dst
           << ", &" << src << ")) { " << fail_action << " }\n";
        return;
    }
    if (type.primitive == TYPE_STRING) {
        os << indent << dst << " = NULL;\n";
        os << indent << "if (" << src << ") {\n";
        os << indent << "    " << dst << " = omni_strdup(" << src << ");\n";
        os << indent << "    if (!" << dst << ") { " << fail_action << " }\n";
        os << indent << "}\n";
        return;
    }
    if (type.primitive == TYPE_BYTES) {
        os << indent << dst << " = NULL;\n";
        os << indent << dst_len << " = 0;\n";
        os << indent << "if (" << src_len << " > 0) {\n";
        os << indent << "    if (!" << src << ") { " << fail_action << " }\n";
        os << indent << "    " << dst << " = (uint8_t*)omni_malloc((size_t)"
           << src_len << ");\n";
        os << indent << "    if (!" << dst << ") { " << fail_action << " }\n";
        os << indent << "    memcpy(" << dst << ", " << src << ", " << src_len << ");\n";
        os << indent << "    " << dst_len << " = " << src_len << ";\n";
        os << indent << "}\n";
        return;
    }
    os << indent << dst << " = " << src << ";\n";
}

static void emitValueSerialize(std::ostream& os, const TypeRef& type,
                               const std::string& expr, const std::string& len_expr,
                               const std::string& buf, const std::string& pkg,
                               const std::string& indent,
                               const std::string& fail_action) {
    if (isCEnumType(type)) {
        emitScalarWrite(os, type, expr, buf, indent);
        return;
    }
    if (type.isArray()) {
        os << indent << "if (!" << cArrayTypeName(type, pkg) << "_serialize(&" << expr
           << ", " << buf << ")) { " << fail_action << " }\n";
        return;
    }
    if (type.isCustom()) {
        os << indent << "if (!" << cTypePrefix(type, pkg) << "_serialize(&" << expr
           << ", " << buf << ")) { " << fail_action << " }\n";
        return;
    }
    if (type.primitive == TYPE_STRING) {
        os << indent << "omni_buffer_write_string(" << buf << ", " << expr
           << ", " << expr << " ? (uint32_t)strlen(" << expr << ") : 0);\n";
        return;
    }
    if (type.primitive == TYPE_BYTES) {
        os << indent << "omni_buffer_write_bytes(" << buf << ", " << expr << ", " << len_expr << ");\n";
        return;
    }
    emitPrimitiveWrite(os, type.primitive, expr, buf, indent);
}

static void emitValueDeserialize(std::ostream& os, const TypeRef& type,
                                 const std::string& expr, const std::string& len_expr,
                                 const std::string& buf, const std::string& pkg,
                                 const std::string& indent, const std::string& fail_action) {
    if (isCEnumType(type)) {
        emitScalarRead(os, type, expr, buf, indent);
        os << indent << "if (!omni_buffer_read_ok(" << buf << ")) { " << fail_action << "; }\n";
        return;
    }
    if (type.isArray()) {
        os << indent << "if (!" << cArrayTypeName(type, pkg) << "_deserialize(&" << expr << ", " << buf << ")) { " << fail_action << "; }\n";
        return;
    }
    if (type.isCustom()) {
        os << indent << "if (!" << cTypePrefix(type, pkg) << "_deserialize(&" << expr << ", " << buf << ")) { " << fail_action << "; }\n";
        return;
    }
    if (type.primitive == TYPE_STRING) {
        os << indent << expr << " = omni_buffer_read_string(" << buf << ", NULL);\n";
        os << indent << "if (!omni_buffer_read_ok(" << buf << ")) { " << fail_action << "; }\n";
        return;
    }
    if (type.primitive == TYPE_BYTES) {
        os << indent << expr << " = omni_buffer_read_bytes(" << buf << ", &" << len_expr << ");\n";
        os << indent << "if (!omni_buffer_read_ok(" << buf << ")) { " << fail_action << "; }\n";
        return;
    }
    emitPrimitiveRead(os, type.primitive, expr, buf, indent);
    os << indent << "if (!omni_buffer_read_ok(" << buf << ")) { " << fail_action << "; }\n";
}

static void emitArrayTypeDefinitions(std::ostream& os, const TypeRef& type,
                                     const std::string& pkg) {
    std::string type_name = cArrayTypeName(type, pkg);
    const TypeRef& element = *type.element_type;
    std::string element_type_name = cTypeName(element, pkg);
    const size_t min_wire_size = minimumWireSize(element);
    const bool elementCopyMayFail =
        element.primitive == TYPE_STRING || element.primitive == TYPE_BYTES ||
        element.isArray() || (element.isCustom() && !isCEnumType(element));

    os << "void " << type_name << "_init(" << type_name << "* self) {\n";
    os << "    memset(self, 0, sizeof(*self));\n";
    os << "}\n\n";

    os << "void " << type_name << "_destroy(" << type_name << "* self) {\n";
    if (element.primitive == TYPE_STRING) {
        os << "    uint32_t i = 0;\n";
        os << "    if (self->data) {\n";
        os << "        for (i = 0; i < self->count; ++i) {\n";
        os << "            if (self->data[i]) { omni_free(self->data[i]); }\n";
        os << "        }\n";
        os << "        omni_free(self->data);\n";
        os << "    }\n";
    } else if (element.primitive == TYPE_BYTES) {
        os << "    uint32_t i = 0;\n";
        os << "    if (self->data) {\n";
        os << "        for (i = 0; i < self->count; ++i) {\n";
        os << "            if (self->data[i]) { omni_free(self->data[i]); }\n";
        os << "        }\n";
        os << "        omni_free(self->data);\n";
        os << "    }\n";
        os << "    if (self->lens) { omni_free(self->lens); }\n";
    } else if (isCCompositeValueType(element)) {
        os << "    uint32_t i = 0;\n";
        os << "    if (self->data) {\n";
        os << "        for (i = 0; i < self->count; ++i) {\n";
        emitValueDestroy(os, element, "self->data[i]", pkg, "            ");
        os << "        }\n";
        os << "        omni_free(self->data);\n";
        os << "    }\n";
    } else {
        os << "    if (self->data) { omni_free(self->data); }\n";
    }
    os << "    self->data = NULL;\n";
    if (arrayElementNeedsLengths(element)) {
        os << "    self->lens = NULL;\n";
    }
    os << "    self->count = 0;\n";
    os << "}\n\n";

    os << "int " << type_name << "_copy(" << type_name << "* self, const " << type_name
       << "* other) {\n";
    os << "    uint32_t i = 0;\n";
    os << "    if (!self || !other) { return 0; }\n";
    os << "    if (self == other) { return 1; }\n";
    os << "    " << type_name << "_destroy(self);\n";
    os << "    " << type_name << "_init(self);\n";
    os << "    if (other->count > OMNI_MAX_ARRAY_ELEMENTS) { return 0; }\n";
    os << "    if ((size_t)other->count > (size_t)OMNI_MAX_MESSAGE_SIZE / sizeof("
       << element_type_name << ")) { return 0; }\n";
    os << "    if (other->count == 0) { return 1; }\n";
    os << "    if (!other->data) { return 0; }\n";
    if (arrayElementNeedsLengths(element)) {
        os << "    if (!other->lens) { return 0; }\n";
    }
    os << "    self->data = (" << element_type_name << "*)omni_malloc(sizeof("
       << element_type_name << ") * (size_t)other->count);\n";
    os << "    if (!self->data) { return 0; }\n";
    os << "    memset(self->data, 0, sizeof(" << element_type_name
       << ") * (size_t)other->count);\n";
    os << "    self->count = other->count;\n";
    if (arrayElementNeedsLengths(element)) {
        os << "    self->lens = (uint32_t*)omni_malloc(sizeof(uint32_t) * (size_t)other->count);\n";
        os << "    if (!self->lens) { " << (elementCopyMayFail ? "goto fail;" : "return 0;") << " }\n";
        os << "    memset(self->lens, 0, sizeof(uint32_t) * (size_t)other->count);\n";
    }
    os << "    for (i = 0; i < other->count; ++i) {\n";
    std::string copy_dst_len = arrayElementNeedsLengths(element) ? "self->lens[i]" : "0";
    std::string copy_src_len = arrayElementNeedsLengths(element) ? "other->lens[i]" : "0";
    emitValueCopy(os, element, "self->data[i]", "other->data[i]",
                  copy_dst_len, copy_src_len, pkg, "        ",
                  elementCopyMayFail ? "goto fail;" : "return 0;");
    os << "    }\n";
    os << "    return 1;\n";
    if (elementCopyMayFail) {
        os << "fail:\n";
        os << "    " << type_name << "_destroy(self);\n";
        os << "    " << type_name << "_init(self);\n";
        os << "    return 0;\n";
    }
    os << "}\n\n";

    os << "int " << type_name << "_serialize(const " << type_name << "* self, omni_buffer_t* buf) {\n";
    os << "    if (!self || !buf) { return 0; }\n";
    os << "    const size_t start = omni_buffer_write_position(buf);\n";
    os << "    uint32_t i = 0;\n";
    os << "    omni_buffer_write_uint32(buf, self->count);\n";
    os << "    for (i = 0; i < self->count; ++i) {\n";
    std::string len_expr = arrayElementNeedsLengths(element) ? "self->lens[i]" : "0";
    emitValueSerialize(os, element, "self->data[i]", len_expr, "buf", pkg, "        ",
                       "goto fail;");
    os << "    }\n";
    os << "    if (!omni_buffer_write_ok(buf)) { goto fail; }\n";
    os << "    return 1;\n";
    os << "fail:\n";
    os << "    omni_buffer_set_write_position(buf, start);\n";
    os << "    return 0;\n";
    os << "}\n\n";

    os << "int " << type_name << "_deserialize(" << type_name << "* self, omni_buffer_t* buf) {\n";
    os << "    uint32_t i = 0;\n";
    os << "    if (!self || !buf) { return 0; }\n";
    os << "    " << type_name << "_destroy(self);\n";
    os << "    " << type_name << "_init(self);\n";
    os << "    omni_buffer_clear_error(buf);\n";
    os << "    self->count = omni_buffer_read_uint32(buf);\n";
    os << "    if (!omni_buffer_read_ok(buf)) { goto fail; }\n";
    os << "    if (self->count > OMNI_MAX_ARRAY_ELEMENTS) { omni_buffer_mark_error(buf, OMNI_ERR_DESERIALIZE); goto fail; }\n";
    if (min_wire_size != 0) {
        os << "    if ((size_t)self->count > omni_buffer_remaining(buf) / " << min_wire_size
           << "u) { omni_buffer_mark_error(buf, OMNI_ERR_DESERIALIZE); goto fail; }\n";
    } else {
        os << "    if (self->count > OMNI_MAX_ZERO_WIRE_ARRAY_ELEMENTS) { omni_buffer_mark_error(buf, OMNI_ERR_DESERIALIZE); goto fail; }\n";
    }
    os << "    if ((size_t)self->count > (size_t)OMNI_MAX_MESSAGE_SIZE / sizeof("
       << element_type_name << ")) { omni_buffer_mark_error(buf, OMNI_ERR_DESERIALIZE); goto fail; }\n";
    os << "    if (self->count == 0) {\n";
    os << "        self->data = NULL;\n";
    if (arrayElementNeedsLengths(element)) {
        os << "        self->lens = NULL;\n";
    }
    os << "        return 1;\n";
    os << "    }\n";
    os << "    self->data = (" << element_type_name << "*)omni_malloc(sizeof(" << element_type_name << ") * (size_t)self->count);\n";
    os << "    if (!self->data) { self->count = 0; return 0; }\n";
    os << "    memset(self->data, 0, sizeof(" << element_type_name << ") * (size_t)self->count);\n";
    if (arrayElementNeedsLengths(element)) {
        os << "    self->lens = (uint32_t*)omni_malloc(sizeof(uint32_t) * (size_t)self->count);\n";
        os << "    if (!self->lens) { omni_free(self->data); self->data = NULL; self->count = 0; return 0; }\n";
    }
    os << "    for (i = 0; i < self->count; ++i) {\n";
    if (isCCompositeValueType(element)) {
        emitValueInit(os, element, "self->data[i]", pkg, "        ");
    }
    std::string read_len_expr = arrayElementNeedsLengths(element) ? "self->lens[i]" : "0";
    emitValueDeserialize(os, element, "self->data[i]", read_len_expr, "buf", pkg, "        ", "goto fail");
    os << "    }\n";
    os << "    return 1;\n";
    os << "fail:\n";
    os << "    " << type_name << "_destroy(self);\n";
    os << "    " << type_name << "_init(self);\n";
    os << "    return 0;\n";
    os << "}\n\n";
}

/* @brief 生成 struct/topic 共用的 _init/_destroy 定义
 * @param[in,out] os 输出流
 * @param[in] tname 生成类型名
 * @param[in] fields 字段列表
 * @param[in] pkg 包名
 * @note struct 与 topic 的 init/destroy 完全一致，仅字段来源不同
 */
static void emitInitDestroy(std::ostream& os, const std::string& tname,
                            const std::vector<FieldDef>& fields, const std::string& pkg) {
    os << "void " << tname << "_init(" << tname << "* self) {\n";
    os << "    memset(self, 0, sizeof(*self));\n";
    os << "}\n\n";

    os << "void " << tname << "_destroy(" << tname << "* self) {\n";
    bool has_destroy_logic = false;
    for (size_t j = 0; j < fields.size(); ++j) {
        const FieldDef& f = fields[j];
        if (f.type.primitive == TYPE_STRING || f.type.primitive == TYPE_BYTES) {
            has_destroy_logic = true;
            os << "    if (self->" << f.name << ") { omni_free(self->" << f.name
               << "); self->" << f.name << " = NULL; }\n";
        } else if (f.type.isArray()) {
            has_destroy_logic = true;
            os << "    " << cArrayTypeName(f.type, pkg) << "_destroy(&self->" << f.name << ");\n";
        } else if (f.type.primitive == TYPE_CUSTOM && !isCEnumType(f.type)) {
            has_destroy_logic = true;
            std::string cpkg = f.type.package_name.empty() ? pkg : f.type.package_name;
            os << "    " << cpkg << "_" << f.type.custom_name << "_destroy(&self->" << f.name << ");\n";
        }
    }
    if (!has_destroy_logic) {
        os << "    (void)self;\n";
    }
    os << "}\n\n";
}

/* @brief 判断类型是否可以直接按 C 结构体赋值完成复制
 * @return 仅由标量/enum 与普通嵌套 struct/topic 组成时返回 true
 * @note 不含 string/bytes/array/union，因此复制不会失败且无需逐字段清理。
 */
static bool isCPlainCopyType(const TypeRef& type, const AstFile& owner_ast,
                             const ParseContext& context,
                             std::set<std::string>& active) {
    if (type.isArray()) return false;
    if (type.primitive == TYPE_STRING || type.primitive == TYPE_BYTES ||
        type.primitive == TYPE_VOID) {
        return false;
    }
    if (type.primitive != TYPE_CUSTOM) return true;
    if (isCEnumType(type)) return true;
    if (type.custom_kind == CUSTOM_UNION) return false;
    if (type.custom_kind != CUSTOM_STRUCT && type.custom_kind != CUSTOM_TOPIC) return false;

    const std::string package = type.package_name.empty()
        ? owner_ast.package_name : type.package_name;
    const std::string qualified = package + "." + type.custom_name;
    if (!active.insert(qualified).second) return false;
    const AstFile* ast = findTypeAst(owner_ast, context, package);
    bool plain = false;
    if (ast) {
        const std::vector<FieldDef>* fields = NULL;
        for (size_t i = 0; i < ast->structs.size(); ++i) {
            if (ast->structs[i].name == type.custom_name) {
                fields = &ast->structs[i].fields;
                break;
            }
        }
        if (!fields) {
            for (size_t i = 0; i < ast->topics.size(); ++i) {
                if (ast->topics[i].name == type.custom_name) {
                    fields = &ast->topics[i].fields;
                    break;
                }
            }
        }
        if (fields) {
            plain = true;
            for (size_t i = 0; i < fields->size(); ++i) {
                if (!isCPlainCopyType((*fields)[i].type, *ast, context, active)) {
                    plain = false;
                    break;
                }
            }
        }
    }
    active.erase(qualified);
    return plain;
}

static void emitStructCopy(std::ostream& os, const std::string& type_name,
                           const std::vector<FieldDef>& fields, const std::string& pkg,
                           const AstFile& owner_ast, const ParseContext& context) {
    os << "int " << type_name << "_copy(" << type_name << "* self, const " << type_name
       << "* other) {\n";
    os << "    if (!self || !other) { return 0; }\n";
    bool plain = true;
    for (size_t i = 0; i < fields.size(); ++i) {
        std::set<std::string> active;
        if (!isCPlainCopyType(fields[i].type, owner_ast, context, active)) {
            plain = false;
            break;
        }
    }
    if (plain) {
        if (fields.empty()) {
            os << "    (void)self;\n    (void)other;\n";
        } else {
            os << "    *self = *other;\n";
        }
        os << "    return 1;\n";
        os << "}\n\n";
        return;
    }
    os << "    if (self == other) { return 1; }\n";
    os << "    " << type_name << "_destroy(self);\n";
    os << "    " << type_name << "_init(self);\n";
    for (size_t i = 0; i < fields.size(); ++i) {
        const FieldDef& f = fields[i];
        const std::string dst = std::string("self->") + f.name;
        const std::string src = std::string("other->") + f.name;
        const std::string dst_len = f.type.primitive == TYPE_BYTES ? dst + "_len" : "0";
        const std::string src_len = f.type.primitive == TYPE_BYTES ? src + "_len" : "0";
        emitValueCopy(os, f.type, dst, src, dst_len, src_len, pkg, "    ", "goto fail;");
    }
    os << "    return 1;\n";
    os << "fail:\n";
    os << "    " << type_name << "_destroy(self);\n";
    os << "    " << type_name << "_init(self);\n";
    os << "    return 0;\n";
    os << "}\n\n";
}

static std::string cEnumUnderlyingTypeSource(PrimitiveType p) {
    switch (p) {
    case TYPE_INT8:   return "int8_t";
    case TYPE_UINT8:  return "uint8_t";
    case TYPE_INT16:  return "int16_t";
    case TYPE_UINT16: return "uint16_t";
    case TYPE_INT32:  return "int32_t";
    case TYPE_UINT32: return "uint32_t";
    default:          return "int32_t";
    }
}

static std::string cUnionTagConstant(const UnionDef& u, const UnionBranchDef& branch,
                                     const std::string& pkg) {
    const std::string enum_pkg = u.tag_enum.package_name.empty()
        ? pkg : u.tag_enum.package_name;
    return cEnumConstantName(enum_pkg, u.tag_enum.custom_name, branch.tag_member);
}

void CCodeGen::genUnionSource(const UnionDef& u, const AstFile& ast, std::ostream& os) {
    (void)ast;
    const std::string tname = pkg_ + "_" + u.name;
    const std::string tag_type = cTypeName(u.tag_enum, pkg_);
    const std::string under_type = cEnumUnderlyingTypeSource(u.tag_enum.enum_underlying);
    const char* read_tag = primitiveReadFunc(u.tag_enum.enum_underlying);
    const char* write_tag = primitiveWriteFunc(u.tag_enum.enum_underlying);

    os << "void " << tname << "_init(" << tname << "* self) {\n";
    os << "    if (!self) { return; }\n";
    os << "    memset(self, 0, sizeof(*self));\n";
    os << "}\n\n";

    os << "void " << tname << "_clear(" << tname << "* self) {\n";
    os << "    if (!self) { return; }\n";
    os << "    switch (self->tag) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        os << "    case " << cUnionTagConstant(u, branch, pkg_) << ":\n";
        if (branch.type.primitive == TYPE_STRING) {
            os << "        if (self->value." << branch.name << ") {\n";
            os << "            omni_free(self->value." << branch.name << ");\n";
            os << "            self->value." << branch.name << " = NULL;\n";
            os << "        }\n";
        } else if (branch.type.primitive == TYPE_BYTES) {
            os << "        if (self->value." << branch.name << ".data) {\n";
            os << "            omni_free(self->value." << branch.name << ".data);\n";
            os << "            self->value." << branch.name << ".data = NULL;\n";
            os << "        }\n";
            os << "        self->value." << branch.name << ".len = 0;\n";
        } else if (isCCompositeValueType(branch.type)) {
            os << "        " << cDestroyPrefix(branch.type, pkg_) << "_destroy(&self->value."
               << branch.name << ");\n";
        }
        os << "        break;\n";
    }
    os << "    default: break;\n";
    os << "    }\n";
    os << "    self->tag = (" << tag_type << ")0;\n";
    os << "}\n\n";

    os << "void " << tname << "_destroy(" << tname << "* self) {\n";
    os << "    " << tname << "_clear(self);\n";
    os << "}\n\n";

    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        const std::string tag_const = cUnionTagConstant(u, branch, pkg_);
        os << "void " << tname << "_set_" << branch.name << "(" << tname << "* self, ";
        if (branch.type.primitive == TYPE_STRING) {
            os << "const char* value";
        } else if (branch.type.primitive == TYPE_BYTES) {
            os << "const uint8_t* data, uint32_t len";
        } else if (isCompositePointerType(branch.type)) {
            os << "const " << cDeclaredTypeName(branch.type, pkg_) << "* value";
        } else {
            os << cDeclaredTypeName(branch.type, pkg_) << " value";
        }
        os << ") {\n";
        os << "    if (!self) { return; }\n";
        if (branch.type.primitive == TYPE_STRING) {
            os << "    char* copy;\n";
            os << "    if (!value) { " << tname << "_clear(self); return; }\n";
            os << "    copy = omni_strdup(value);\n";
            os << "    if (!copy) { return; }\n";
            os << "    " << tname << "_clear(self);\n";
            os << "    self->value." << branch.name << " = copy;\n";
        } else if (branch.type.primitive == TYPE_BYTES) {
            os << "    uint8_t* copy = NULL;\n";
            os << "    if (len > 0) {\n";
            os << "        if (!data) { return; }\n";
            os << "        copy = (uint8_t*)omni_malloc((size_t)len);\n";
            os << "        if (!copy) { return; }\n";
            os << "        memcpy(copy, data, len);\n";
            os << "    }\n";
            os << "    " << tname << "_clear(self);\n";
            os << "    self->value." << branch.name << ".data = copy;\n";
            os << "    self->value." << branch.name << ".len = len;\n";
        } else if (isCompositePointerType(branch.type)) {
            const std::string ctype = cTypeName(branch.type, pkg_);
            const std::string cpkg = cDestroyPrefix(branch.type, pkg_);
            os << "    " << ctype << " tmp;\n";
            os << "    if (!value) { " << tname << "_clear(self); return; }\n";
            // 先在独立临时对象完成深拷贝（自别名安全），再替换旧分支；
            // 失败时旧分支保持不变。
            os << "    " << cpkg << "_init(&tmp);\n";
            os << "    if (!" << cpkg << "_copy(&tmp, value)) {\n";
            os << "        " << cpkg << "_destroy(&tmp);\n";
            os << "        return;\n";
            os << "    }\n";
            os << "    " << tname << "_clear(self);\n";
            os << "    self->value." << branch.name << " = tmp;\n";
        } else {
            os << "    " << tname << "_clear(self);\n";
            os << "    self->value." << branch.name << " = value;\n";
        }
        os << "    self->tag = " << tag_const << ";\n";
        os << "}\n\n";

        os << "int " << tname << "_is_" << branch.name << "(const " << tname
           << "* self) {\n";
        os << "    return self && self->tag == " << tag_const << ";\n";
        os << "}\n\n";
    }

    os << "const char* " << tname << "_tag_name(const " << tname << "* self) {\n";
    os << "    if (!self) { return \"UNKNOWN\"; }\n";
    os << "    switch (self->tag) {\n";
    const std::string enum_pkg = u.tag_enum.package_name.empty()
        ? pkg_ : u.tag_enum.package_name;
    const EnumDef* bound_enum = findEnumDef(ast, *context_, enum_pkg,
                                            u.tag_enum.custom_name);
    if (bound_enum) {
        for (size_t i = 0; i < bound_enum->values.size(); ++i) {
            os << "    case " << cEnumConstantName(enum_pkg, bound_enum->name,
                                                   bound_enum->values[i].name)
               << ": return \"" << bound_enum->values[i].name << "\";\n";
        }
    }
    os << "    default: return \"UNKNOWN\";\n";
    os << "    }\n";
    os << "}\n\n";

    os << "int " << tname << "_copy(" << tname << "* self, const " << tname
       << "* other) {\n";
    os << "    if (!self || !other) { return 0; }\n";
    os << "    if (self == other) { return 1; }\n";
    os << "    " << tname << "_destroy(self);\n";
    os << "    " << tname << "_init(self);\n";
    os << "    if (other->tag == 0) { return 1; }\n";
    os << "    switch (other->tag) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        os << "    case " << cUnionTagConstant(u, branch, pkg_) << ": {\n";
        os << "        self->tag = other->tag;\n";
        if (branch.type.primitive == TYPE_STRING) {
            emitValueCopy(os, branch.type,
                          "self->value." + branch.name,
                          "other->value." + branch.name,
                          "0", "0", pkg_, "        ", "goto fail;");
        } else if (branch.type.primitive == TYPE_BYTES) {
            emitValueCopy(os, branch.type,
                          "self->value." + branch.name + ".data",
                          "other->value." + branch.name + ".data",
                          "self->value." + branch.name + ".len",
                          "other->value." + branch.name + ".len",
                          pkg_, "        ", "goto fail;");
        } else if (isCCompositeValueType(branch.type)) {
            emitValueCopy(os, branch.type,
                          "self->value." + branch.name,
                          "other->value." + branch.name,
                          "0", "0", pkg_, "        ", "goto fail;");
        } else {
            os << "        self->value." << branch.name << " = other->value."
               << branch.name << ";\n";
        }
        os << "        return 1;\n";
        os << "    }\n";
    }
    os << "    default: goto fail;\n";
    os << "    }\n";
    os << "fail:\n";
    os << "    " << tname << "_destroy(self);\n";
    os << "    " << tname << "_init(self);\n";
    os << "    return 0;\n";
    os << "}\n\n";

    os << "int " << tname << "_serialize(const " << tname
       << "* self, omni_buffer_t* buf) {\n";
    os << "    if (!self || !buf) { return 0; }\n";
    os << "    const size_t start = omni_buffer_write_position(buf);\n";
    os << "    if (self->tag == 0) {\n";
    os << "        " << write_tag << "(buf, (" << under_type << ")0);\n";
    os << "        if (!omni_buffer_write_ok(buf)) { goto fail; }\n";
    os << "        return 1;\n";
    os << "    }\n";
    os << "    switch (self->tag) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        os << "    case " << cUnionTagConstant(u, branch, pkg_) << ":\n";
        os << "        " << write_tag << "(buf, self->tag);\n";
        if (branch.type.primitive == TYPE_BYTES) {
            emitValueSerialize(os, branch.type,
                               "self->value." + branch.name + ".data",
                               "self->value." + branch.name + ".len",
                               "buf", pkg_, "        ", "goto fail;");
        } else {
            emitValueSerialize(os, branch.type, "self->value." + branch.name,
                               "0", "buf", pkg_, "        ", "goto fail;");
        }
        os << "        if (omni_buffer_error(buf) != 0) { goto fail; }\n";
        os << "        if (!omni_buffer_write_ok(buf)) { goto fail; }\n";
        os << "        return 1;\n";
    }
    os << "    default:\n";
    os << "        omni_buffer_mark_error(buf, OMNI_ERR_SERIALIZE);\n";
    os << "        goto fail;\n";
    os << "    }\n";
    os << "fail:\n";
    os << "    omni_buffer_set_write_position(buf, start);\n";
    os << "    return 0;\n";
    os << "}\n\n";

    os << "int " << tname << "_deserialize(" << tname << "* self, omni_buffer_t* buf) {\n";
    os << "    if (!self || !buf) { return 0; }\n";
    os << "    " << tname << "_destroy(self);\n";
    os << "    " << tname << "_init(self);\n";
    os << "    omni_buffer_clear_error(buf);\n";
    os << "    self->tag = (" << tag_type << ")" << read_tag << "(buf);\n";
    os << "    if (!omni_buffer_read_ok(buf)) { goto fail; }\n";
    os << "    if (self->tag == 0) { return 1; }\n";
    os << "    switch (self->tag) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        os << "    case " << cUnionTagConstant(u, branch, pkg_) << ": {\n";
        if (branch.type.primitive == TYPE_BYTES) {
            emitValueDeserialize(os, branch.type,
                                 "self->value." + branch.name + ".data",
                                 "self->value." + branch.name + ".len",
                                 "buf", pkg_, "        ", "goto fail");
        } else {
            emitValueDeserialize(os, branch.type, "self->value." + branch.name,
                                 "0", "buf", pkg_, "        ", "goto fail");
        }
        os << "        return 1;\n";
        os << "    }\n";
    }
    os << "    default: goto fail;\n";
    os << "    }\n";
    os << "fail:\n";
    os << "    " << tname << "_destroy(self);\n";
    os << "    " << tname << "_init(self);\n";
    os << "    return 0;\n";
    os << "}\n\n";
}

void CCodeGen::generateSource(const AstFile& ast, std::ostream& os, const std::string& filename) {
    std::vector<TypeRef> array_types = collectArrayTypesFromAst(ast, pkg_);
    emitGeneratedFileBanner(os,
                            filename + ".c",
                            filename,
                            "Auto-generated OmniBinder C definitions",
                            "Generated from OmniBinder IDL for C serialization, proxy, and stub implementation glue.");
    os << "#include \"" << filename << "_c.h\"\n";
    os << "#include <string.h>\n#include <stdlib.h>\n\n";

    for (size_t i = 0; i < array_types.size(); ++i) {
        emitArrayTypeDefinitions(os, array_types[i], pkg_);
    }

    // 结构体初始化/销毁/序列化/反序列化
    for (size_t i = 0; i < ast.structs.size(); ++i) {
        const StructDef& s = ast.structs[i];
        const std::string tname = pkg_ + "_" + s.name;
        emitInitDestroy(os, tname, s.fields, pkg_);
        emitStructCopy(os, tname, s.fields, pkg_, ast, *context_);
        emitStructSerialize(tname, s.fields, os);
        emitStructDeserialize(tname, s.fields, os);
    }

    // topic 初始化/销毁/序列化/反序列化
    for (size_t i = 0; i < ast.topics.size(); ++i) {
        const TopicDef& t = ast.topics[i];
        const std::string tname = pkg_ + "_" + t.name;
        emitInitDestroy(os, tname, t.fields, pkg_);
        emitStructCopy(os, tname, t.fields, pkg_, ast, *context_);
        emitStructSerialize(tname, t.fields, os);
        emitStructDeserialize(tname, t.fields, os);
    }

    // union 生命周期/访问器/序列化
    for (size_t i = 0; i < ast.unions.size(); ++i) {
        genUnionSource(ast.unions[i], ast, os);
    }

    // 服务 Stub 与 Proxy 实现
    for (size_t i = 0; i < ast.services.size(); ++i) {
        genServiceStubSource(ast.services[i], ast, os);
        genServiceProxySource(ast.services[i], ast, os);
    }
}

void CCodeGen::genFieldSerialize(const FieldDef& f, const std::string& obj, std::ostream& os) {
    std::string name = obj + f.name;
    std::string len_name = f.type.primitive == TYPE_BYTES ? name + "_len" : "0";
    emitValueSerialize(os, f.type, name, len_name, "buf", pkg_, "    ", "goto fail;");
}

void CCodeGen::genFieldDeserialize(const FieldDef& f, const std::string& obj, std::ostream& os) {
    std::string name = obj + f.name;
    std::string len_name = f.type.primitive == TYPE_BYTES ? name + "_len" : "0";
    emitValueDeserialize(os, f.type, name, len_name, "buf", pkg_, "    ", "goto fail");
}

void CCodeGen::emitStructSerialize(const std::string& type_name,
                                   const std::vector<FieldDef>& fields, std::ostream& os) {
    os << "int " << type_name << "_serialize(const " << type_name << "* self, omni_buffer_t* buf) {\n";
    os << "    if (!self || !buf) { return 0; }\n";
    os << "    const size_t start = omni_buffer_write_position(buf);\n";
    for (size_t i = 0; i < fields.size(); ++i) {
        genFieldSerialize(fields[i], "self->", os);
    }
    os << "    if (!omni_buffer_write_ok(buf)) { goto fail; }\n";
    os << "    return 1;\n";
    os << "fail:\n";
    os << "    omni_buffer_set_write_position(buf, start);\n";
    os << "    return 0;\n";
    os << "}\n\n";
}

void CCodeGen::emitStructDeserialize(const std::string& type_name,
                                     const std::vector<FieldDef>& fields, std::ostream& os) {
    os << "int " << type_name << "_deserialize(" << type_name << "* self, omni_buffer_t* buf) {\n";
    os << "    if (!self || !buf) { return 0; }\n";
    os << "    " << type_name << "_destroy(self);\n";
    os << "    " << type_name << "_init(self);\n";
    os << "    omni_buffer_clear_error(buf);\n";
    for (size_t i = 0; i < fields.size(); ++i) {
        genFieldDeserialize(fields[i], "self->", os);
    }
    os << "    return 1;\n";
    os << "fail:\n";
    os << "    " << type_name << "_destroy(self);\n";
    os << "    " << type_name << "_init(self);\n";
    os << "    return 0;\n";
    os << "}\n\n";
}

// ---- Stub 源码：单方法请求分发片段 ----

static void emitStubParamDeserialize(std::ostream& os, const MethodDef& m, const std::string& pkg) {
    if (!m.has_param) {
        return;
    }
    if (isCompositePointerType(m.param.type)) {
        std::string ptype = cTypeName(m.param.type, pkg);
        std::string ppfx = cDestroyPrefix(m.param.type, pkg);
        os << "        " << ptype << " " << m.param.name << ";\n";
        os << "        " << ppfx << "_init(&" << m.param.name << ");\n";
        os << "        if (!" << ppfx << "_deserialize(&" << m.param.name << ", req)) { " << ppfx << "_destroy(&" << m.param.name << "); omni_buffer_destroy(req); return OMNI_ERR_DESERIALIZE; }\n";
    } else if (m.param.type.primitive == TYPE_STRING) {
        std::string ptype = cTypeName(m.param.type, pkg);
        os << "        " << ptype << " " << m.param.name << " = omni_buffer_read_string(req, NULL);\n";
        os << "        if (!omni_buffer_read_ok(req)) { if (" << m.param.name << ") omni_free(" << m.param.name << "); omni_buffer_destroy(req); return OMNI_ERR_DESERIALIZE; }\n";
    } else if (m.param.type.primitive == TYPE_BYTES) {
        std::string ptype = cTypeName(m.param.type, pkg);
        os << "        " << ptype << " " << m.param.name << " = NULL;\n";
        os << "        uint32_t " << m.param.name << "_len = 0;\n";
        os << "        " << m.param.name << " = omni_buffer_read_bytes(req, &" << m.param.name << "_len);\n";
        os << "        if (!omni_buffer_read_ok(req)) { if (" << m.param.name << ") omni_free(" << m.param.name << "); omni_buffer_destroy(req); return OMNI_ERR_DESERIALIZE; }\n";
    } else {
        std::string ptype = cTypeName(m.param.type, pkg);
        os << "        " << ptype << " " << m.param.name << " = ";
        const char* rfn = cScalarReadFunc(m.param.type);
        if (rfn) {
            os << rfn << "(req);\n";
        } else {
            os << "0;\n";
        }
        os << "        if (!omni_buffer_read_ok(req)) { omni_buffer_destroy(req); return OMNI_ERR_DESERIALIZE; }\n";
    }
}

static void emitStubResultDecl(std::ostream& os, const MethodDef& m, const std::string& pkg) {
    if (m.return_type.isVoid()) {
        return;
    }
    if (isCCompositeValueType(m.return_type)) {
        std::string rtype = cTypeName(m.return_type, pkg);
        std::string rpfx = cDestroyPrefix(m.return_type, pkg);
        os << "        " << rtype << " result;\n";
        os << "        " << rpfx << "_init(&result);\n";
    } else if (m.return_type.primitive == TYPE_STRING) {
        os << "        " << cTypeName(m.return_type, pkg) << " result = NULL;\n";
    } else if (m.return_type.primitive == TYPE_BYTES) {
        os << "        " << cTypeName(m.return_type, pkg) << " result = NULL;\n";
        os << "        uint32_t result_len = 0;\n";
    } else {
        os << "        " << cTypeName(m.return_type, pkg) << " result = 0;\n";
    }
}

static void emitStubCallbackCall(std::ostream& os, const MethodDef& m) {
    os << "        if (stub_data->cbs." << m.name << ") {\n";
    os << "            stub_data->cbs." << m.name << "(";
    bool has_args = false;
    if (m.has_param) {
        if (isCompositePointerType(m.param.type)) {
            os << "&" << m.param.name;
        } else if (m.param.type.primitive == TYPE_BYTES) {
            os << m.param.name << ", " << m.param.name << "_len";
        } else {
            os << m.param.name;
        }
        has_args = true;
    }
    if (!m.return_type.isVoid()) {
        if (has_args) os << ", ";
        if (m.return_type.primitive == TYPE_BYTES) {
            os << "&result, &result_len";
        } else {
            os << "&result";
        }
        has_args = true;
    }
    if (has_args) os << ", ";
    os << "stub_data->cbs.user_data);\n";
    os << "        }\n";
}

static void emitStubSerializeFailureBody(std::ostream& os, const MethodDef& m,
                                         const std::string& pkg,
                                         const std::string& indent,
                                         bool free_result_pointer) {
    if (free_result_pointer) {
        os << indent << "if (result) omni_free(result);\n";
    }
    if (m.has_param && isCompositePointerType(m.param.type)) {
        os << indent << cDestroyPrefix(m.param.type, pkg) << "_destroy(&"
           << m.param.name << ");\n";
    } else if (m.has_param && isCStringLike(m.param.type)) {
        os << indent << "if (" << m.param.name << ") omni_free(" << m.param.name << ");\n";
    }
    os << indent << "omni_buffer_destroy(req);\n";
    os << indent << "return OMNI_ERR_SERIALIZE;\n";
}

static void emitStubResultSerialize(std::ostream& os, const MethodDef& m, const std::string& pkg) {
    if (m.return_type.isVoid()) {
        return;
    }
    if (isCCompositeValueType(m.return_type)) {
        std::string rpfx = cDestroyPrefix(m.return_type, pkg);
        os << "        if (!" << rpfx << "_serialize(&result, response)) {\n";
        os << "            " << rpfx << "_destroy(&result);\n";
        emitStubSerializeFailureBody(os, m, pkg, "            ", false);
        os << "        }\n";
        os << "        " << rpfx << "_destroy(&result);\n";
    } else if (m.return_type.primitive == TYPE_STRING) {
        os << "        omni_buffer_write_string(response, result, result ? (uint32_t)strlen(result) : 0);\n";
        os << "        if (!omni_buffer_write_ok(response)) {\n";
        emitStubSerializeFailureBody(os, m, pkg, "            ", true);
        os << "        }\n";
        os << "        if (result) omni_free(result);\n";
    } else if (m.return_type.primitive == TYPE_BYTES) {
        os << "        omni_buffer_write_bytes(response, result, result_len);\n";
        os << "        if (!omni_buffer_write_ok(response)) {\n";
        emitStubSerializeFailureBody(os, m, pkg, "            ", true);
        os << "        }\n";
        os << "        if (result) omni_free(result);\n";
    } else {
        emitScalarWrite(os, m.return_type, "result", "response", "        ");
        os << "        if (!omni_buffer_write_ok(response)) {\n";
        emitStubSerializeFailureBody(os, m, pkg, "            ", false);
        os << "        }\n";
    }
}

static void emitStubParamCleanup(std::ostream& os, const MethodDef& m, const std::string& pkg) {
    if (m.has_param && isCompositePointerType(m.param.type)) {
        os << "        " << cDestroyPrefix(m.param.type, pkg) << "_destroy(&" << m.param.name << ");\n";
    } else if (m.has_param && isCStringLike(m.param.type)) {
        os << "        if (" << m.param.name << ") omni_free(" << m.param.name << ");\n";
    }
}

void CCodeGen::genServiceStubSource(const ServiceDef& svc, const AstFile& ast, std::ostream& os) {
    std::string prefix = pkg_ + "_" + svc.name;

    // 保存回调的内部结构体
    os << "/* " << svc.name << " Stub internal */\n";
    os << "typedef struct " << prefix << "_stub_data {\n";
    os << "    " << prefix << "_callbacks cbs;\n";
    os << "} " << prefix << "_stub_data;\n\n";

    // onInvoke 分发函数
    os << "static int " << prefix << "_on_invoke(uint32_t method_id,\n";
    os << "    const omni_buffer_t* request, omni_buffer_t* response, void* user_data)\n";
    os << "{\n";
    os << "    " << prefix << "_stub_data* stub_data = (" << prefix << "_stub_data*)user_data;\n";
    os << "    omni_buffer_t* req = omni_buffer_create_from(omni_buffer_data(request), omni_buffer_size(request));\n\n";

    bool first = true;
    for (size_t i = 0; i < svc.methods.size(); ++i) {
        const MethodDef& m = svc.methods[i];
        std::string upper_name = cToSnakeCase(m.name);
        for (size_t j = 0; j < upper_name.size(); ++j)
            upper_name[j] = static_cast<char>(toupper(static_cast<unsigned char>(upper_name[j])));

        if (first) {
            os << "    if (method_id == " << prefix << "_METHOD_" << upper_name << ") {\n";
            first = false;
        } else {
            os << "    } else if (method_id == " << prefix << "_METHOD_" << upper_name << ") {\n";
        }

        emitStubParamDeserialize(os, m, pkg_);
        emitStubResultDecl(os, m, pkg_);
        emitStubCallbackCall(os, m);
        emitStubResultSerialize(os, m, pkg_);
        emitStubParamCleanup(os, m, pkg_);
    }
    if (!svc.methods.empty()) {
        os << "    } else {\n";
        os << "        omni_buffer_destroy(req);\n";
        os << "        return OMNI_ERR_INVOKE_FAILED;\n";
        os << "    }\n";
        os << "    omni_buffer_destroy(req);\n";
        os << "    return 0;\n";
    } else {
        os << "    omni_buffer_destroy(req);\n";
        os << "    return OMNI_ERR_INVOKE_FAILED;\n";
    }
    os << "}\n\n";

    os << "omni_service_t* " << prefix << "_stub_create_from_callbacks(const " << prefix << "_callbacks* cbs) {\n";
    os << "    " << prefix << "_stub_data* stub_data = (" << prefix << "_stub_data*)omni_malloc(sizeof(" << prefix << "_stub_data));\n";
    os << "    if (!stub_data) return NULL;\n";
    os << "    stub_data->cbs = *cbs;\n";
    os << "    omni_service_t* svc = omni_service_create(\"" << svc.name << "\",\n";
    os << "        " << prefix << "_INTERFACE_ID, " << prefix << "_on_invoke, stub_data);\n";

    // 添加方法
    for (size_t i = 0; i < svc.methods.size(); ++i) {
        std::string upper_name = cToSnakeCase(svc.methods[i].name);
        for (size_t j = 0; j < upper_name.size(); ++j)
            upper_name[j] = static_cast<char>(toupper(static_cast<unsigned char>(upper_name[j])));
        std::string param_type_str = svc.methods[i].has_param ? cppTypeName(svc.methods[i].param.type) : "";
        std::string return_type_str = cppTypeName(svc.methods[i].return_type);
        uint32_t idl_hash = computeMethodHash(svc.methods[i], ast, *context_);
        os << "    omni_service_add_method_ex(svc, " << prefix << "_METHOD_" << upper_name
           << ", \"" << svc.methods[i].name << "\", \"" << param_type_str
           << "\", \"" << return_type_str << "\", 0x" << std::hex << idl_hash << std::dec << "u);\n";
    }
    for (size_t i = 0; i < svc.publishes.size(); ++i) {
        const std::string& topic_name = svc.publishes[i];
        uint32_t topic_hash = 0;
        for (size_t j = 0; j < ast.topics.size(); ++j) {
            if (ast.topics[j].name == topic_name) {
                topic_hash = computeTopicHash(ast.topics[j], ast, *context_);
                break;
            }
        }
        const uint32_t period_ms = i < svc.publish_periods.size()
            ? svc.publish_periods[i] : 0u;
        os << "    omni_service_add_topic(svc, \"" << topic_name << "\", 0x"
           << std::hex << topic_hash << std::dec << "u, " << period_ms << "u);\n";
    }
    os << "    return svc;\n";
    os << "}\n\n";

    // _stub_destroy
    os << "void " << prefix << "_stub_destroy(omni_service_t* svc) {\n";
    os << "    void* stub_data = omni_service_get_user_data(svc);\n";
    os << "    omni_service_destroy(svc);\n";
    os << "    omni_free(stub_data);\n";
    os << "}\n\n";

    // Topic 发布/删除辅助函数
    for (size_t i = 0; i < svc.publishes.size(); ++i) {
        const std::string& topic = svc.publishes[i];
        std::string topic_type = pkg_ + "_" + topic;
        const TopicDef* t = findTopicDef(ast, topic);
        const bool keyed = t && t->key_type != TYPE_VOID;
        std::string snake = cToSnakeCase(topic);
        std::string key_decl = keyed
            ? std::string(t->key_type == TYPE_UINT64 ? "uint64_t " : "uint32_t ") + "_omni_key"
            : std::string();
        std::string key_arg = keyed ? (", " + key_decl) : std::string();
        std::string key_value = keyed
            ? std::string("(uint64_t)_omni_key") : std::string("0u");

        os << "int " << prefix << "_publish_" << snake
           << "(omni_runtime_t* _omni_runtime" << key_arg << ", const " << topic_type << "* _omni_value) {\n";
        os << "    if (!_omni_runtime || !_omni_value) return OMNI_ERR_INVALID_PARAM;\n";
        os << "    omni_buffer_t* _omni_buf = omni_buffer_create();\n";
        os << "    if (!_omni_buf) return OMNI_ERR_OUT_OF_MEMORY;\n";
        os << "    if (!" << topic_type << "_serialize(_omni_value, _omni_buf)) {\n";
        os << "        omni_buffer_destroy(_omni_buf);\n";
        os << "        return OMNI_ERR_SERIALIZE;\n";
        os << "    }\n";
        os << "    int _omni_ret = omni_runtime_publish_topic_key(_omni_runtime, \"" << topic
           << "\", " << pkg_ << "_" << topic << "_TOPIC_IDL_HASH, " << key_value
           << ", _omni_buf);\n";
        os << "    omni_buffer_destroy(_omni_buf);\n";
        os << "    return _omni_ret;\n";
        os << "}\n\n";

        os << "int " << prefix << "_remove_" << snake
           << "(omni_runtime_t* _omni_runtime" << key_arg << ") {\n";
        os << "    return omni_runtime_remove_topic_key(_omni_runtime, \"" << topic
           << "\", " << key_value << ");\n";
        os << "}\n\n";
    }
}

// ---- Proxy 源码：生命周期 / 单方法调用 / 订阅 ----

static void emitProxyLifecycleSource(std::ostream& os, const ServiceDef& svc,
                                     const std::string& prefix) {
    os << "static void " << prefix << "_internal_watch_cb(uint64_t watch_id,\n";
    os << "    const char* service_name, const char* host_id, const char* instance_id,\n";
    os << "    int online, void* user_data) {\n";
    os << "    (void)service_name; (void)host_id; (void)instance_id;\n";
    os << "    " << prefix << "_proxy* p = (" << prefix << "_proxy*)user_data;\n";
    os << "    if (!p || watch_id != p->watch_id || online) return;\n";
    os << "    p->connected = 0;\n";
    os << "    if (p->death_callback) {\n";
    os << "        p->death_callback(p->death_user_data);\n";
    os << "    }\n";
    os << "}\n\n";

    os << "void " << prefix << "_proxy_init(" << prefix << "_proxy* p, omni_runtime_t* runtime) {\n";
    os << "    p->runtime = runtime;\n";
    os << "    p->connected = 0;\n";
    os << "    p->auto_reconnect_enabled = 0;\n";
    os << "    p->reconnect_interval_ms = 1000;\n";
    os << "    p->death_callback = NULL;\n";
    os << "    p->death_user_data = NULL;\n";
    os << "    p->watch_id = 0;\n";
    os << "    memset(p->_sub_ctxs, 0, sizeof(p->_sub_ctxs));\n";
    os << "    memset(p->_sub_destroy, 0, sizeof(p->_sub_destroy));\n";
    os << "    memset(p->_sub_topics, 0, sizeof(p->_sub_topics));\n";
    os << "    p->_sub_ctx_count = 0;\n";
    os << "    p->instance_bound = 0;\n";
    os << "    p->instance_host_id[0] = '\\0';\n";
    os << "    p->instance_id[0] = '\\0';\n";
    os << "}\n\n";

    os << "static int " << prefix << "_copy_bounded(char* dst, size_t dst_size, const char* src) {\n";
    os << "    size_t n = src ? strlen(src) : 0;\n";
    os << "    if (n >= dst_size) return -1;\n";
    os << "    if (n > 0) memcpy(dst, src, n);\n";
    os << "    dst[n] = '\\0';\n";
    os << "    return 0;\n";
    os << "}\n\n";

    os << "typedef struct " << prefix << "_first_instance {\n";
    os << "    char host[257];\n";
    os << "    char instance[257];\n";
    os << "    int found;\n";
    os << "} " << prefix << "_first_instance;\n\n";
    os << "static void " << prefix << "_capture_first_instance(\n";
    os << "    const omni_service_instance_t* info, void* user_data) {\n";
    os << "    " << prefix << "_first_instance* first = (" << prefix << "_first_instance*)user_data;\n";
    os << "    if (!info || first->found) return;\n";
    os << "    size_t host_len = strlen(info->host_id ? info->host_id : \"\");\n";
    os << "    if (host_len >= sizeof(first->host)) host_len = sizeof(first->host) - 1;\n";
    os << "    memcpy(first->host, info->host_id ? info->host_id : \"\", host_len);\n";
    os << "    first->host[host_len] = '\\0';\n";
    os << "    size_t instance_len = strlen(info->instance_id ? info->instance_id : \"\");\n";
    os << "    if (instance_len >= sizeof(first->instance)) instance_len = sizeof(first->instance) - 1;\n";
    os << "    memcpy(first->instance, info->instance_id ? info->instance_id : \"\", instance_len);\n";
    os << "    first->instance[instance_len] = '\\0';\n";
    os << "    first->found = 1;\n";
    os << "}\n\n";

    os << "static const char* " << prefix << "_proxy_connection_key(const " << prefix << "_proxy* p) {\n";
    os << "    return p->instance_bound\n";
    os << "        ? omni_runtime_service_connection_key(\"" << svc.name << "\", p->instance_host_id, p->instance_id)\n";
    os << "        : \"" << svc.name << "\";\n";
    os << "}\n\n";

    os << "static int " << prefix << "_proxy_connect(" << prefix << "_proxy* p) {\n";
    os << "    int ret;\n";
    os << "    if (!p || !p->runtime) return -1;\n";
    os << "    p->instance_bound = 0;\n";
    os << "    ret = omni_runtime_connect_service(p->runtime, \"" << svc.name << "\");\n";
    os << "    if (ret == 0) {\n";
    os << "        p->connected = 1;\n";
    os << "        omni_runtime_enable_auto_reconnect(p->runtime, \"" << svc.name << "\", 1);\n";
    os << "        p->auto_reconnect_enabled = 1;\n";
    // 数据面心跳由 omni_runtime_connect_* 内的 Session Hello 自动启动；
    // C proxy 不再用硬编码默认值覆盖用户预先配置的策略。
    os << "        if (p->watch_id == 0) {\n";
    os << "            " << prefix << "_first_instance first;\n";
    os << "            memset(&first, 0, sizeof(first));\n";
    os << "            omni_runtime_list_instances(p->runtime, \"" << svc.name << "\",\n";
    os << "                " << prefix << "_capture_first_instance, &first);\n";
    os << "            omni_service_watch_request_t request = { \"" << svc.name << "\",\n";
    os << "                first.found ? first.host : NULL,\n";
    os << "                first.found ? first.instance : NULL };\n";
    os << "            omni_runtime_watch_services(p->runtime, &request, 1,\n";
    os << "                " << prefix << "_internal_watch_cb, p, &p->watch_id);\n";
    os << "        }\n";
    os << "    }\n";
    os << "    return ret;\n";
    os << "}\n\n";

    os << "static int " << prefix << "_proxy_connect_instance(" << prefix << "_proxy* p,\n";
    os << "    const char* host_id, const char* instance_id) {\n";
    os << "    int ret;\n";
    os << "    if (!p || !p->runtime || !host_id || !instance_id) return -1;\n";
    os << "    if (" << prefix << "_copy_bounded(p->instance_host_id, sizeof(p->instance_host_id), host_id) != 0\n";
    os << "        || " << prefix << "_copy_bounded(p->instance_id, sizeof(p->instance_id), instance_id) != 0) {\n";
    os << "        return -1;\n";
    os << "    }\n";
    os << "    ret = omni_runtime_connect_service_instance(p->runtime, \"" << svc.name << "\",\n";
    os << "        p->instance_host_id, p->instance_id);\n";
    os << "    if (ret == 0) {\n";
    os << "        const char* key = omni_runtime_service_connection_key(\"" << svc.name << "\",\n";
    os << "            p->instance_host_id, p->instance_id);\n";
    os << "        p->connected = 1;\n";
    os << "        p->instance_bound = 1;\n";
    os << "        omni_runtime_enable_auto_reconnect(p->runtime, key, 1);\n";
    os << "        p->auto_reconnect_enabled = 1;\n";
    // 同上：不覆盖用户策略；需要自定义时调用 *_proxy_start_heartbeat。
    os << "        if (p->watch_id == 0) {\n";
    os << "            omni_service_watch_request_t request = { \"" << svc.name << "\",\n";
    os << "                p->instance_host_id, p->instance_id };\n";
    os << "            omni_runtime_watch_services(p->runtime, &request, 1,\n";
    os << "                " << prefix << "_internal_watch_cb, p, &p->watch_id);\n";
    os << "        }\n";
    os << "    }\n";
    os << "    return ret;\n";
    os << "}\n\n";

    os << "int " << prefix << "_proxy_set_instance(" << prefix << "_proxy* p,\n";
    os << "    const char* host_id, const char* instance_id) {\n";
    os << "    if (!p || !instance_id) return -1;\n";
    os << "    if (" << prefix << "_copy_bounded(p->instance_host_id, sizeof(p->instance_host_id), host_id ? host_id : \"\") != 0\n";
    os << "        || " << prefix << "_copy_bounded(p->instance_id, sizeof(p->instance_id), instance_id) != 0) {\n";
    os << "        return -1;\n";
    os << "    }\n";
    os << "    p->instance_bound = 1;\n";
    os << "    p->connected = 0;\n";
    os << "    return 0;\n";
    os << "}\n\n";

    os << "int " << prefix << "_proxy_set_instance_id(" << prefix << "_proxy* p,\n";
    os << "    const char* instance_id) {\n";
    os << "    return " << prefix << "_proxy_set_instance(p, \"\", instance_id);\n";
    os << "}\n\n";

    os << "static int " << prefix << "_proxy_ensure_connected(" << prefix << "_proxy* p) {\n";
    os << "    if (!p || !p->runtime) return -1;\n";
    os << "    if (p->connected) return 0;\n";
    os << "    if (p->instance_bound) {\n";
    os << "        return " << prefix << "_proxy_connect_instance(p, p->instance_host_id, p->instance_id);\n";
    os << "    }\n";
    os << "    return " << prefix << "_proxy_connect(p);\n";
    os << "}\n\n";

    os << "void " << prefix << "_proxy_disconnect(" << prefix << "_proxy* p) {\n";
    os << "    if (!p) return;\n";
    os << "    if (p->instance_bound) {\n";
    os << "        const char* key = omni_runtime_service_connection_key(\"" << svc.name << "\",\n";
    os << "            p->instance_host_id, p->instance_id);\n";
    os << "        omni_runtime_stop_heartbeat(p->runtime, key);\n";
    os << "        if (p->watch_id != 0) {\n";
    os << "            omni_runtime_unwatch_services(p->runtime, p->watch_id);\n";
    os << "            p->watch_id = 0;\n";
    os << "        }\n";
    os << "        omni_runtime_disconnect_service_instance(p->runtime, \"" << svc.name << "\",\n";
    os << "            p->instance_host_id, p->instance_id);\n";
    os << "    } else {\n";
    os << "        omni_runtime_stop_heartbeat(p->runtime, \"" << svc.name << "\");\n";
    os << "        if (p->watch_id != 0) {\n";
    os << "            omni_runtime_unwatch_services(p->runtime, p->watch_id);\n";
    os << "            p->watch_id = 0;\n";
    os << "        }\n";
    os << "        omni_runtime_disconnect_service(p->runtime, \"" << svc.name << "\");\n";
    os << "    }\n";
    os << "    p->connected = 0;\n";
    os << "}\n\n";

    os << "int " << prefix << "_proxy_is_connected(const " << prefix << "_proxy* p) {\n";
    os << "    if (!p) return 0;\n";
    os << "    return p->connected;\n";
    os << "}\n\n";

    os << "void " << prefix << "_proxy_enable_auto_reconnect(" << prefix << "_proxy* p, int enable) {\n";
    os << "    const char* key = " << prefix << "_proxy_connection_key(p);\n";
    os << "    omni_runtime_enable_auto_reconnect(p->runtime, key, enable);\n";
    os << "    p->auto_reconnect_enabled = enable;\n";
    os << "}\n\n";

    os << "void " << prefix << "_proxy_set_reconnect_interval(" << prefix << "_proxy* p, uint32_t interval_ms) {\n";
    os << "    const char* key = " << prefix << "_proxy_connection_key(p);\n";
    os << "    omni_runtime_set_reconnect_interval(p->runtime, key, interval_ms);\n";
    os << "    p->reconnect_interval_ms = interval_ms;\n";
    os << "}\n\n";

    os << "void " << prefix << "_proxy_start_heartbeat(" << prefix << "_proxy* p, uint32_t interval_ms, uint32_t timeout_ms) {\n";
    os << "    const char* key = " << prefix << "_proxy_connection_key(p);\n";
    os << "    omni_runtime_start_heartbeat(p->runtime, key, interval_ms, timeout_ms);\n";
    os << "}\n\n";

    os << "void " << prefix << "_proxy_stop_heartbeat(" << prefix << "_proxy* p) {\n";
    os << "    const char* key = " << prefix << "_proxy_connection_key(p);\n";
    os << "    omni_runtime_stop_heartbeat(p->runtime, key);\n";
    os << "}\n\n";
}

static void emitProxyMethodSource(std::ostream& os, const ServiceDef& svc, const MethodDef& m,
                                  uint32_t iface_id, const std::string& prefix,
                                  const AstFile& ast, const std::string& pkg,
                                  const ParseContext& context) {
    uint32_t mid = fnv1a_hash(m.name);
    std::string fn_name = prefix + "_proxy_" + cToSnakeCase(m.name);

    if (m.return_type.isVoid()) {
        os << "void " << fn_name << "(" << prefix << "_proxy* p";
    } else {
        os << "int " << fn_name << "(" << prefix << "_proxy* p";
    }
    emitProxyMethodParams(os, m, pkg, false);
    os << ") {\n";

    os << "    if (" << prefix << "_proxy_ensure_connected(p) != 0) {\n";
    if (m.return_type.isVoid()) {
        os << "        return;\n";
    } else {
        os << "        return -1;\n";
    }
    os << "    }\n";
    os << "    omni_buffer_t* req = omni_buffer_create();\n";
    if (!m.return_type.isVoid()) {
        os << "    omni_buffer_t* resp = omni_buffer_create();\n";
    }

    // 序列化参数
    if (m.has_param) {
        if (isCompositePointerType(m.param.type)) {
            std::string ppfx = cDestroyPrefix(m.param.type, pkg);
            os << "    if (!" << ppfx << "_serialize(" << m.param.name << ", req)) {\n";
            os << "        omni_buffer_destroy(req);\n";
            if (!m.return_type.isVoid()) os << "        omni_buffer_destroy(resp);\n";
            os << (m.return_type.isVoid() ? "        return;\n" : "        return OMNI_ERR_SERIALIZE;\n");
            os << "    }\n";
        } else if (m.param.type.primitive == TYPE_STRING) {
            os << "    omni_buffer_write_string(req, " << m.param.name << ", "
               << m.param.name << " ? (uint32_t)strlen(" << m.param.name << ") : 0);\n";
        } else if (m.param.type.primitive == TYPE_BYTES) {
            os << "    omni_buffer_write_bytes(req, " << m.param.name << ", " << m.param.name << "_len);\n";
        } else {
            emitScalarWrite(os, m.param.type, m.param.name, "req", "    ");
        }
        os << "    if (!omni_buffer_write_ok(req)) {\n";
        os << "        omni_buffer_destroy(req);\n";
        if (!m.return_type.isVoid()) os << "        omni_buffer_destroy(resp);\n";
        os << (m.return_type.isVoid() ? "        return;\n" : "        return OMNI_ERR_SERIALIZE;\n");
        os << "    }\n";
    }

    uint32_t idl_hash = computeMethodHash(m, ast, context);
    if (m.return_type.isVoid()) {
        os << "    if (p->instance_bound) {\n";
        os << "        omni_runtime_invoke_oneway_instance(p->runtime, \"" << svc.name << "\",\n";
        os << "            p->instance_host_id, p->instance_id,\n";
        os << "            0x" << std::hex << iface_id << std::dec << "u, 0x" << std::hex << mid << std::dec << "u, 0x" << std::hex << idl_hash << std::dec << "u, req);\n";
        os << "    } else {\n";
        os << "        omni_runtime_invoke_oneway(p->runtime, \"" << svc.name << "\",\n";
        os << "            0x" << std::hex << iface_id << std::dec << "u, 0x" << std::hex << mid << std::dec << "u, 0x" << std::hex << idl_hash << std::dec << "u, req);\n";
        os << "    }\n";
    } else {
        os << "    int ret;\n";
        os << "    if (p->instance_bound) {\n";
        os << "        ret = omni_runtime_invoke_instance(p->runtime, \"" << svc.name << "\",\n";
        os << "            p->instance_host_id, p->instance_id,\n";
        os << "            0x" << std::hex << iface_id << std::dec << "u, 0x" << std::hex << mid << std::dec << "u, 0x" << std::hex << idl_hash << std::dec << "u, req, resp, 0);\n";
        os << "    } else {\n";
        os << "        ret = omni_runtime_invoke(p->runtime, \"" << svc.name << "\",\n";
        os << "            0x" << std::hex << iface_id << std::dec << "u, 0x" << std::hex << mid << std::dec << "u, 0x" << std::hex << idl_hash << std::dec << "u, req, resp, 0);\n";
        os << "    }\n";
    }

    // 反序列化结果
    if (!m.return_type.isVoid()) {
        os << "    if (ret == 0 && result) {\n";
        if (isCCompositeValueType(m.return_type)) {
            std::string rpfx = cDestroyPrefix(m.return_type, pkg);
            os << "        " << rpfx << "_init(result);\n";
            os << "        if (!" << rpfx << "_deserialize(result, resp)) { " << rpfx << "_destroy(result); ret = OMNI_ERR_DESERIALIZE; }\n";
        } else if (m.return_type.primitive == TYPE_STRING) {
            os << "        *result = omni_buffer_read_string(resp, NULL);\n";
            os << "        if (!omni_buffer_read_ok(resp)) { if (*result) omni_free(*result); *result = NULL; ret = OMNI_ERR_DESERIALIZE; }\n";
        } else if (m.return_type.primitive == TYPE_BYTES) {
            os << "        *result = omni_buffer_read_bytes(resp, result_len);\n";
            os << "        if (!omni_buffer_read_ok(resp)) { if (*result) omni_free(*result); *result = NULL; if (result_len) *result_len = 0; ret = OMNI_ERR_DESERIALIZE; }\n";
        } else {
            emitScalarRead(os, m.return_type, "*result", "resp", "        ");
            os << "        if (!omni_buffer_read_ok(resp)) { ret = OMNI_ERR_DESERIALIZE; }\n";
        }
        os << "    }\n";
    }

    os << "    omni_buffer_destroy(req);\n";
    if (!m.return_type.isVoid()) {
        os << "    omni_buffer_destroy(resp);\n";
    }

    if (!m.return_type.isVoid()) {
        os << "    return ret;\n";
    }
    os << "}\n\n";
}

static void emitProxySubscribeSource(std::ostream& os, const AstFile& ast,
                                     const std::string& topic,
                                     const std::string& prefix, const std::string& pkg,
                                     const std::string& service_name) {
    const TopicDef* t = findTopicDef(ast, topic);
    const bool keyed = t && t->key_type != TYPE_VOID;
    std::string topic_type = pkg + "_" + topic;
    std::string update_type = topic_type + "Update";
    std::string topic_snake = cToSnakeCase(topic);
    std::string base = prefix + "_" + topic_snake;
    std::string fn_name = prefix + "_proxy_subscribe_" + topic_snake;
    std::string unsub_name = prefix + "_proxy_unsubscribe_" + topic_snake;
    std::string key_c_type = t && t->key_type == TYPE_UINT64 ? "uint64_t" : "uint32_t";

    os << "typedef struct " << base << "_seen {\n";
    os << "    char* publisher_service;\n";
    os << "    char* instance_id;\n";
    os << "    uint64_t key;\n";
    os << "    uint64_t version;\n";
    os << "} " << base << "_seen;\n\n";
    os << "typedef struct " << base << "_sub_ctx {\n";
    os << "    void (*callback)(const " << update_type << "* update, void* user_data);\n";
    os << "    void* user_data;\n";
    os << "    " << base << "_seen* seen;\n";
    os << "    size_t seen_count;\n";
    os << "    size_t seen_capacity;\n";
    os << "} " << base << "_sub_ctx;\n\n";

    os << "static char* " << base << "_dup_str(const char* s) {\n";
    os << "    size_t n;\n";
    os << "    char* copy;\n";
    os << "    if (!s) s = \"\";\n";
    os << "    n = strlen(s) + 1;\n";
    os << "    copy = (char*)omni_malloc(n);\n";
    os << "    if (copy) memcpy(copy, s, n);\n";
    os << "    return copy;\n";
    os << "}\n\n";
    os << "static " << base << "_seen* " << base << "_find_seen(\n";
    os << "    " << base << "_sub_ctx* ctx, const char* publisher_service,\n";
    os << "    const char* instance_id, uint64_t key) {\n";
    os << "    for (size_t i = 0; i < ctx->seen_count; ++i) {\n";
    os << "        if (ctx->seen[i].key == key\n";
    os << "            && strcmp(ctx->seen[i].publisher_service, publisher_service) == 0\n";
    os << "            && strcmp(ctx->seen[i].instance_id, instance_id) == 0) {\n";
    os << "            return &ctx->seen[i];\n";
    os << "        }\n";
    os << "    }\n";
    os << "    return NULL;\n";
    os << "}\n\n";
    os << "static void " << base << "_put_seen(\n";
    os << "    " << base << "_sub_ctx* ctx, const char* publisher_service,\n";
    os << "    const char* instance_id, uint64_t key, uint64_t version) {\n";
    os << "    " << base << "_seen* entry;\n";
    os << "    " << base << "_seen* found = " << base << "_find_seen(\n";
    os << "        ctx, publisher_service, instance_id, key);\n";
    os << "    if (found) { found->version = version; return; }\n";
    os << "    if (ctx->seen_count == ctx->seen_capacity) {\n";
    os << "        size_t next = ctx->seen_capacity == 0 ? 8 : ctx->seen_capacity * 2;\n";
    os << "        " << base << "_seen* grown = (" << base << "_seen*)omni_malloc(\n";
    os << "            next * sizeof(" << base << "_seen));\n";
    os << "        if (!grown) return;\n";
    os << "        if (ctx->seen_count > 0) {\n";
    os << "            memcpy(grown, ctx->seen, ctx->seen_count * sizeof(" << base << "_seen));\n";
    os << "        }\n";
    os << "        if (ctx->seen) omni_free(ctx->seen);\n";
    os << "        ctx->seen = grown;\n";
    os << "        ctx->seen_capacity = next;\n";
    os << "    }\n";
    os << "    entry = &ctx->seen[ctx->seen_count];\n";
    os << "    entry->publisher_service = " << base << "_dup_str(publisher_service);\n";
    os << "    entry->instance_id = " << base << "_dup_str(instance_id);\n";
    os << "    if (!entry->publisher_service || !entry->instance_id) {\n";
    os << "        if (entry->publisher_service) omni_free(entry->publisher_service);\n";
    os << "        if (entry->instance_id) omni_free(entry->instance_id);\n";
    os << "        return;\n";
    os << "    }\n";
    os << "    entry->key = key;\n";
    os << "    entry->version = version;\n";
    os << "    ctx->seen_count++;\n";
    os << "}\n\n";
    os << "static void " << base << "_clear_seen_source(\n";
    os << "    " << base << "_sub_ctx* ctx, const char* publisher_service,\n";
    os << "    const char* instance_id) {\n";
    os << "    size_t i = 0;\n";
    os << "    while (i < ctx->seen_count) {\n";
    os << "        " << base << "_seen* entry = &ctx->seen[i];\n";
    os << "        if (strcmp(entry->publisher_service, publisher_service) == 0\n";
    os << "            && strcmp(entry->instance_id, instance_id) == 0) {\n";
    os << "            omni_free(entry->publisher_service);\n";
    os << "            omni_free(entry->instance_id);\n";
    os << "            ctx->seen[i] = ctx->seen[ctx->seen_count - 1];\n";
    os << "            ctx->seen_count--;\n";
    os << "        } else {\n";
    os << "            ++i;\n";
    os << "        }\n";
    os << "    }\n";
    os << "}\n\n";
    os << "static void " << base << "_destroy_ctx(void* ptr) {\n";
    os << "    " << base << "_sub_ctx* ctx = (" << base << "_sub_ctx*)ptr;\n";
    os << "    if (!ctx) return;\n";
    os << "    if (ctx->seen) {\n";
    os << "        for (size_t i = 0; i < ctx->seen_count; ++i) {\n";
    os << "            omni_free(ctx->seen[i].publisher_service);\n";
    os << "            omni_free(ctx->seen[i].instance_id);\n";
    os << "        }\n";
    os << "        omni_free(ctx->seen);\n";
    os << "    }\n";
    os << "    omni_free(ctx);\n";
    os << "}\n\n";

    os << "static void " << base << "_topic_cb(\n";
    os << "    uint32_t topic_id, const char* publisher_service,\n";
    os << "    const char* host_id, const char* instance_id,\n";
    os << "    uint64_t epoch, uint64_t key, uint64_t version, int flags,\n";
    os << "    const omni_buffer_t* value, void* user_data)\n";
    os << "{\n";
    os << "    (void)topic_id; (void)host_id; (void)epoch;\n";
    os << "    " << base << "_sub_ctx* ctx = (" << base << "_sub_ctx*)user_data;\n";
    os << "    if (!ctx) return;\n";
    os << "    " << update_type << " update;\n";
    os << "    memset(&update, 0, sizeof(update));\n";
    os << "    " << topic_type << "_init(&update.value);\n";
    os << "    update.publisher_service = publisher_service ? publisher_service : \"\";\n";
    os << "    update.instance_id = instance_id ? instance_id : \"\";\n";
    os << "    update.version = version;\n";
    os << "    update.flags = (uint8_t)flags;\n";
    if (keyed) {
        os << "    update." << t->key_name << " = (" << key_c_type << ")key;\n";
    }
    os << "    if (flags & OMNI_TOPIC_FLAG_RESET) {\n";
    os << "        " << base << "_clear_seen_source(ctx, update.publisher_service, update.instance_id);\n";
    os << "        if (ctx->callback) ctx->callback(&update, ctx->user_data);\n";
    os << "        " << topic_type << "_destroy(&update.value);\n";
    os << "        return;\n";
    os << "    }\n";
    os << "    if (flags & OMNI_TOPIC_FLAG_SNAPSHOT_END) {\n";
    os << "        if (ctx->callback) ctx->callback(&update, ctx->user_data);\n";
    os << "        " << topic_type << "_destroy(&update.value);\n";
    os << "        return;\n";
    os << "    }\n";
    os << "    " << base << "_seen* found = " << base << "_find_seen(\n";
    os << "        ctx, update.publisher_service, update.instance_id, key);\n";
    os << "    if (found && version <= found->version) return;\n";
    os << "    if (flags & OMNI_TOPIC_FLAG_REMOVED) {\n";
    os << "        " << base << "_put_seen(ctx, update.publisher_service,\n";
    os << "            update.instance_id, key, version);\n";
    os << "        if (ctx->callback) ctx->callback(&update, ctx->user_data);\n";
    os << "        " << topic_type << "_destroy(&update.value);\n";
    os << "        return;\n";
    os << "    }\n";
    os << "    omni_buffer_t* buf = value ? omni_buffer_create_from(omni_buffer_data(value), omni_buffer_size(value)) : NULL;\n";
    os << "    if (!buf || !" << topic_type << "_deserialize(&update.value, buf)) {\n";
    os << "        if (buf) omni_buffer_destroy(buf);\n";
    os << "        " << topic_type << "_destroy(&update.value);\n";
    os << "        return;\n";
    os << "    }\n";
    os << "    omni_buffer_destroy(buf);\n";
    os << "    " << base << "_put_seen(ctx, update.publisher_service,\n";
    os << "        update.instance_id, key, version);\n";
    os << "    if (ctx->callback) ctx->callback(&update, ctx->user_data);\n";
    os << "    " << topic_type << "_destroy(&update.value);\n";
    os << "}\n\n";

    os << "int " << fn_name << "(" << prefix << "_proxy* p,\n";
    os << "    " << topic_type << "_update_cb callback, void* user_data)\n";
    os << "{\n";
    os << "    if (!p || !p->runtime || !callback) return -1;\n";
    os << "    if (p->_sub_ctx_count >= " << prefix << "_PROXY_MAX_SUBSCRIPTIONS) return -1;\n";
    os << "    for (int i = 0; i < p->_sub_ctx_count; ++i) {\n";
    os << "        if (p->_sub_topics[i] && strcmp(p->_sub_topics[i], \"" << topic << "\") == 0) return -1;\n";
    os << "    }\n";
    os << "    if (" << prefix << "_proxy_ensure_connected(p) != 0) return -1;\n";
    os << "    " << base << "_sub_ctx* ctx = (" << base << "_sub_ctx*)omni_malloc(sizeof(" << base << "_sub_ctx));\n";
    os << "    if (!ctx) return -1;\n";
    os << "    memset(ctx, 0, sizeof(" << base << "_sub_ctx));\n";
    os << "    ctx->callback = callback;\n";
    os << "    ctx->user_data = user_data;\n";
    os << "    if (omni_runtime_subscribe_topic_key_for_service(p->runtime, \"" << service_name
       << "\", \"" << topic << "\", " << pkg << "_" << topic << "_TOPIC_IDL_HASH,\n";
    os << "        " << base << "_topic_cb, ctx) != 0) {\n";
    os << "        " << base << "_destroy_ctx(ctx);\n";
    os << "        return -1;\n";
    os << "    }\n";
    os << "    p->_sub_ctxs[p->_sub_ctx_count] = ctx;\n";
    os << "    p->_sub_destroy[p->_sub_ctx_count] = " << base << "_destroy_ctx;\n";
    os << "    p->_sub_topics[p->_sub_ctx_count] = \"" << topic << "\";\n";
    os << "    p->_sub_ctx_count++;\n";
    os << "    return 0;\n";
    os << "}\n\n";

    os << "int " << unsub_name << "(" << prefix << "_proxy* p)\n";
    os << "{\n";
    os << "    if (!p || !p->runtime) return -1;\n";
    os << "    for (int i = 0; i < p->_sub_ctx_count; ++i) {\n";
    os << "        if (!p->_sub_topics[i] || strcmp(p->_sub_topics[i], \"" << topic << "\") != 0) continue;\n";
    os << "        omni_runtime_unsubscribe_topic_key_for_service(p->runtime, \"" << service_name
       << "\", \"" << topic << "\");\n";
    os << "        if (p->_sub_destroy[i]) p->_sub_destroy[i](p->_sub_ctxs[i]);\n";
    os << "        for (int j = i + 1; j < p->_sub_ctx_count; ++j) {\n";
    os << "            p->_sub_ctxs[j - 1] = p->_sub_ctxs[j];\n";
    os << "            p->_sub_destroy[j - 1] = p->_sub_destroy[j];\n";
    os << "            p->_sub_topics[j - 1] = p->_sub_topics[j];\n";
    os << "        }\n";
    os << "        p->_sub_ctx_count--;\n";
    os << "        p->_sub_ctxs[p->_sub_ctx_count] = NULL;\n";
    os << "        p->_sub_destroy[p->_sub_ctx_count] = NULL;\n";
    os << "        p->_sub_topics[p->_sub_ctx_count] = NULL;\n";
    os << "        return 0;\n";
    os << "    }\n";
    os << "    return 0;\n";
    os << "}\n\n";
}

void CCodeGen::genServiceProxySource(const ServiceDef& svc, const AstFile& ast, std::ostream& os) {
    std::string prefix = pkg_ + "_" + svc.name;
    uint32_t iface_id = fnv1a_hash(pkg_ + "." + svc.name);

    emitProxyLifecycleSource(os, svc, prefix);

    for (size_t i = 0; i < svc.methods.size(); ++i) {
        emitProxyMethodSource(os, svc, svc.methods[i], iface_id, prefix, ast, pkg_, *context_);
    }

    for (size_t i = 0; i < svc.publishes.size(); ++i) {
        emitProxySubscribeSource(os, ast, svc.publishes[i], prefix, pkg_, svc.name);
    }

    os << "void " << prefix << "_proxy_on_service_died(" << prefix << "_proxy* p,\n";
    os << "    void (*callback)(void* user_data), void* user_data)\n";
    os << "{\n";
    os << "    if (!p) return;\n";
    os << "    p->death_callback = callback;\n";
    os << "    p->death_user_data = user_data;\n";
    os << "}\n\n";

    os << "void " << prefix << "_proxy_destroy(" << prefix << "_proxy* p)\n";
    os << "{\n";
    os << "    if (!p) return;\n";
    // 先断开：摘除死亡订阅/心跳/自动重连与数据面连接，避免 proxy 释放后
    // 死亡回调仍持有 user_data=p 访问已销毁对象（UAF）。
    os << "    " << prefix << "_proxy_disconnect(p);\n";
    os << "    for (int i = 0; i < p->_sub_ctx_count; ++i) {\n";
    os << "        if (p->runtime && p->_sub_topics[i]) {\n";
    os << "            omni_runtime_unsubscribe_topic_key_for_service(p->runtime, \"" << svc.name
       << "\", p->_sub_topics[i]);\n";
    os << "        }\n";
    os << "        if (p->_sub_destroy[i]) p->_sub_destroy[i](p->_sub_ctxs[i]);\n";
    os << "        else omni_free(p->_sub_ctxs[i]);\n";
    os << "    }\n";
    os << "    p->_sub_ctx_count = 0;\n";
    os << "    p->runtime = NULL;\n";
    os << "}\n\n";
}

} // namespace omnic
