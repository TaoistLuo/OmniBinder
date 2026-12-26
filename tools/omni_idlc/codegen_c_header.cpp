#include "codegen_c.h"
#include "codegen_c_internal.h"
#include <cctype>
#include <cstdio>
#include <fstream>
#include <vector>

namespace omnic {

static const TopicDef* findTopicDef(const AstFile& ast, const std::string& name) {
    for (size_t i = 0; i < ast.topics.size(); ++i) {
        if (ast.topics[i].name == name) return &ast.topics[i];
    }
    return NULL;
}

static void emitArrayTypeDeclaration(std::ostream& os, const TypeRef& type,
                                     const std::string& pkg) {
    std::string type_name = cArrayTypeName(type, pkg);
    const TypeRef& element = *type.element_type;
    std::string element_decl_type = cDeclaredTypeName(element, pkg);
    os << "typedef struct " << type_name << " {\n";
    os << "    " << element_decl_type << "* data;\n";
    if (arrayElementNeedsLengths(element)) {
        os << "    uint32_t* lens;\n";
    }
    os << "    uint32_t count;\n";
    os << "} " << type_name << ";\n\n";
    os << "void " << type_name << "_init(" << type_name << "* self);\n";
    os << "void " << type_name << "_destroy(" << type_name << "* self);\n";
    os << "int " << type_name << "_copy(" << type_name << "* self, const " << type_name << "* other);\n";
    os << "int " << type_name << "_serialize(const " << type_name << "* self, omni_buffer_t* buf);\n";
    os << "int " << type_name << "_deserialize(" << type_name << "* self, omni_buffer_t* buf);\n\n";
}

/* @brief 生成 stub 回调函数参数列表
 * @param[in,out] os 输出流
 * @param[in] m 方法定义
 * @param[in] pkg 包名
 * @note typedef 与 impl 声明共用同一份签名
 */
static void emitStubHandlerParams(std::ostream& os, const MethodDef& m, const std::string& pkg) {
    bool has_args = false;
    if (m.has_param) {
        if (isCompositePointerType(m.param.type)) {
            os << "const " << cDeclaredTypeName(m.param.type, pkg) << "* " << m.param.name;
        } else if (m.param.type.primitive == TYPE_STRING) {
            os << "const " << cDeclaredTypeName(m.param.type, pkg) << " " << m.param.name;
        } else if (m.param.type.primitive == TYPE_BYTES) {
            os << "const " << cDeclaredTypeName(m.param.type, pkg) << " " << m.param.name << ", uint32_t " << m.param.name << "_len";
        } else {
            os << cDeclaredTypeName(m.param.type, pkg) << " " << m.param.name;
        }
        has_args = true;
    }
    if (!m.return_type.isVoid()) {
        if (has_args) os << ", ";
        if (m.return_type.isArray() || m.return_type.isCustom()) {
            os << cDeclaredTypeName(m.return_type, pkg) << "* result";
        } else if (m.return_type.primitive == TYPE_BYTES) {
            os << cDeclaredTypeName(m.return_type, pkg) << "* result, uint32_t* result_len";
        } else {
            os << cDeclaredTypeName(m.return_type, pkg) << "* result";
        }
        has_args = true;
    }
    if (has_args) os << ", ";
    os << "void* user_data";
}

static std::string cEnumUnderlyingType(PrimitiveType p) {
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

static bool cUnionBranchIsBytes(const TypeRef& type) {
    return type.primitive == TYPE_BYTES;
}

static std::string cUnionSetterParams(const UnionBranchDef& branch, const std::string& pkg) {
    if (branch.type.primitive == TYPE_STRING) return "const char* value";
    if (branch.type.primitive == TYPE_BYTES) return "const uint8_t* data, uint32_t len";
    if (isCompositePointerType(branch.type)) {
        return "const " + cDeclaredTypeName(branch.type, pkg) + "* value";
    }
    return cDeclaredTypeName(branch.type, pkg) + " value";
}

bool CCodeGen::generate(const AstFile& ast, const std::string& output_dir,
                        const std::string& filename, const ParseContext& context) {
    pkg_ = ast.package_name;
    context_ = &context;

    std::string header_path = output_dir + "/" + filename + "_c.h";
    std::string source_path = output_dir + "/" + filename + ".c";

    std::ofstream hdr(header_path.c_str());
    std::ofstream src(source_path.c_str());
    if (!hdr.is_open() || !src.is_open()) return false;

    generateHeader(ast, hdr, filename);
    generateSource(ast, src, filename);
    return true;
}

void CCodeGen::generateHeader(const AstFile& ast, std::ostream& os, const std::string& filename) {
    std::vector<TypeRef> array_types = collectArrayTypesFromAst(ast, pkg_);
    std::string guard = sanitizeIdentifierPrefix(filename) + "_C_H";

    emitGeneratedFileBanner(os,
                            filename + "_c.h",
                            filename,
                            "Auto-generated OmniBinder C declarations",
                            "Generated from OmniBinder IDL for C declarations and runtime binding helpers.");

    os << "#ifndef " << guard << "\n#define " << guard << "\n\n";
    os << "#include <omnibinder/omnibinder_c.h>\n";
    os << "#include <stdint.h>\n#include <stddef.h>\n#include <string.h>\n\n";

    // 生成被导入包的 #include（同包片段已合并到当前输出，不再 include 自身）
    bool any_include = false;
    for (size_t i = 0; i < ast.imported_packages.size(); ++i) {
        const std::string& imp = ast.imported_packages[i];
        if (imp == ast.package_name) continue;
        os << "#include \"" << packageOutputBasename(*context_, imp) << "_c.h\"\n";
        any_include = true;
    }
    if (any_include) os << "\n";

    os << "#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n";

    for (size_t i = 0; i < ast.structs.size(); ++i) {
        os << "struct " << pkg_ << "_" << ast.structs[i].name << ";\n";
    }
    for (size_t i = 0; i < ast.topics.size(); ++i) {
        os << "struct " << pkg_ << "_" << ast.topics[i].name << ";\n";
    }
    for (size_t i = 0; i < ast.unions.size(); ++i) {
        os << "struct " << pkg_ << "_" << ast.unions[i].name << ";\n";
    }
    if (!ast.structs.empty() || !ast.topics.empty() || !ast.unions.empty()) {
        os << "\n";
    }

    // 枚举先于数组/结构体/union 定义（枚举是标量 typedef，可直接作为成员）
    for (size_t i = 0; i < ast.enums.size(); ++i) {
        genEnum(ast.enums[i], os);
    }

    for (size_t i = 0; i < array_types.size(); ++i) {
        emitArrayTypeDeclaration(os, array_types[i], pkg_);
    }

    // struct / topic / union 按值依赖拓扑序定义
    std::vector<ValueTypeOrderEntry> ordered = orderedValueTypes(ast);
    for (size_t i = 0; i < ordered.size(); ++i) {
        const ValueTypeOrderEntry& entry = ordered[i];
        if (entry.kind == VALUE_TYPE_STRUCT) {
            genStruct(ast.structs[entry.index], os);
        } else if (entry.kind == VALUE_TYPE_TOPIC) {
            genTopic(ast.topics[entry.index], os);
            uint32_t topic_idl_hash = computeTopicHash(ast.topics[entry.index], ast, *context_);
            os << "#define " << pkg_ << "_" << ast.topics[entry.index].name << "_TOPIC_IDL_HASH"
               << " 0x" << std::hex << topic_idl_hash << std::dec << "u\n\n";
        } else {
            genUnion(ast.unions[entry.index], ast, os);
        }
    }

    // 服务
    for (size_t i = 0; i < ast.services.size(); ++i) {
        genServiceStubHeader(ast.services[i], ast, os);
        genServiceProxyHeader(ast.services[i], ast, os);
    }

    os << "#ifdef __cplusplus\n}\n#endif\n\n";
    os << "#endif /* " << guard << " */\n";
}

void CCodeGen::emitStructTypedef(const std::string& type_name,
                                 const std::vector<FieldDef>& fields, std::ostream& os) {
    os << "typedef struct " << type_name << " {\n";
    for (size_t j = 0; j < fields.size(); ++j) {
        const FieldDef& f = fields[j];
        os << "    " << cDeclaredTypeName(f.type, pkg_) << " " << f.name << ";\n";
        if (f.type.primitive == TYPE_BYTES) {
            os << "    uint32_t " << f.name << "_len;\n";
        }
    }
    os << "} " << type_name << ";\n\n";
}

void CCodeGen::genEnum(const EnumDef& e, std::ostream& os) {
    os << "typedef " << cEnumUnderlyingType(e.underlying) << " " << pkg_ << "_"
       << e.name << ";\n";
    bool any_enumerator = false;
    for (size_t i = 0; i < e.values.size(); ++i) {
        // ISO C enumerators must be representable as int. Values outside that
        // range (uint32 > INT_MAX) are emitted below as typed macro constants.
        if (e.values[i].value >= -2147483648LL && e.values[i].value <= 2147483647LL) {
            any_enumerator = true;
            break;
        }
    }
    if (any_enumerator) {
        os << "enum {\n";
        bool first = true;
        for (size_t i = 0; i < e.values.size(); ++i) {
            if (e.values[i].value < -2147483648LL || e.values[i].value > 2147483647LL) {
                continue;
            }
            if (!first) os << ",\n";
            os << "    " << cEnumConstantName(pkg_, e.name, e.values[i].name)
               << " = " << e.values[i].value;
            first = false;
        }
        os << "\n};\n";
    }
    for (size_t i = 0; i < e.values.size(); ++i) {
        if (e.values[i].value >= -2147483648LL && e.values[i].value <= 2147483647LL) {
            continue;
        }
        os << "#define " << cEnumConstantName(pkg_, e.name, e.values[i].name)
           << " ((" << cEnumUnderlyingType(e.underlying) << ")"
           << e.values[i].value << "u)\n";
    }
    os << "\n";
}

void CCodeGen::genUnion(const UnionDef& u, const AstFile& ast, std::ostream& os) {
    const std::string tname = pkg_ + "_" + u.name;
    const std::string tag_type = cTypeName(u.tag_enum, pkg_);

    os << "typedef struct " << tname << " {\n";
    os << "    " << tag_type << " tag;\n";
    os << "    union {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        if (cUnionBranchIsBytes(branch.type)) {
            os << "        struct { uint8_t* data; uint32_t len; } " << branch.name << ";\n";
        } else {
            os << "        " << cDeclaredTypeName(branch.type, pkg_) << " "
               << branch.name << ";\n";
        }
    }
    os << "    } value;\n";
    os << "} " << tname << ";\n\n";

    os << "void " << tname << "_init(" << tname << "* self);\n";
    os << "void " << tname << "_destroy(" << tname << "* self);\n";
    os << "int " << tname << "_copy(" << tname << "* self, const " << tname << "* other);\n";
    os << "void " << tname << "_clear(" << tname << "* self);\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        os << "int " << tname << "_is_" << branch.name << "(const " << tname
           << "* self);\n";
        os << "void " << tname << "_set_" << branch.name << "(" << tname
           << "* self, " << cUnionSetterParams(branch, pkg_) << ");\n";
    }
    os << "const char* " << tname << "_tag_name(const " << tname << "* self);\n";
    os << "int " << tname << "_serialize(const " << tname
       << "* self, omni_buffer_t* buf);\n";
    os << "int " << tname << "_deserialize(" << tname
       << "* self, omni_buffer_t* buf);\n\n";

    // 绑定 enum 的值名表，供 tag_name 使用
    const std::string enum_package = u.tag_enum.package_name.empty()
        ? pkg_ : u.tag_enum.package_name;
    const EnumDef* bound_enum = findEnumDef(ast, *context_, enum_package,
                                            u.tag_enum.custom_name);
    if (bound_enum) {
        (void)bound_enum;
    }
}

void CCodeGen::genStruct(const StructDef& s, std::ostream& os) {
    std::string tname = pkg_ + "_" + s.name;
    emitStructTypedef(tname, s.fields, os);

    os << "void " << tname << "_init(" << tname << "* self);\n";
    os << "void " << tname << "_destroy(" << tname << "* self);\n";
    os << "int " << tname << "_copy(" << tname << "* self, const " << tname << "* other);\n";
    os << "int " << tname << "_serialize(const " << tname << "* self, omni_buffer_t* buf);\n";
    os << "int " << tname << "_deserialize(" << tname << "* self, omni_buffer_t* buf);\n\n";
}

void CCodeGen::genTopic(const TopicDef& t, std::ostream& os) {
    std::string tname = pkg_ + "_" + t.name;
    emitStructTypedef(tname, t.fields, os);

    os << "#define " << pkg_ << "_" << t.name << "_TOPIC_ID 0x"
       << std::hex << fnv1a_hash(t.name) << std::dec << "u\n\n";

    os << "void " << tname << "_init(" << tname << "* self);\n";
    os << "void " << tname << "_destroy(" << tname << "* self);\n";
    os << "int " << tname << "_copy(" << tname << "* self, const " << tname << "* other);\n";
    os << "int " << tname << "_serialize(const " << tname << "* self, omni_buffer_t* buf);\n";
    os << "int " << tname << "_deserialize(" << tname << "* self, omni_buffer_t* buf);\n\n";

    os << "typedef struct " << tname << "Update {\n";
    if (t.key_type != TYPE_VOID) {
        os << "    " << (t.key_type == TYPE_UINT64 ? "uint64_t" : "uint32_t")
           << " " << t.key_name << ";\n";
    }
    os << "    const char* publisher_service; /* 来源服务名，仅回调期间有效 */\n"
          "    const char* instance_id;       /* 来源实例 id，仅回调期间有效 */\n"
          "    uint64_t version;\n"
          "    uint8_t flags;\n"
          "    " << tname << " value;\n"
          "} " << tname << "Update;\n\n";
    os << "typedef void (*" << tname << "_update_cb)(const "
       << tname << "Update* update, void* user_data);\n\n";
}

void CCodeGen::genServiceStubHeader(const ServiceDef& svc, const AstFile& ast, std::ostream& os) {
    std::string prefix = pkg_ + "_" + svc.name;
    uint32_t iface_id = fnv1a_hash(pkg_ + "." + svc.name);

    os << "/* ---- " << svc.name << " Stub (Server Side) ---- */\n\n";

    os << "#define " << prefix << "_INTERFACE_ID 0x"
       << std::hex << iface_id << std::dec << "u\n\n";

    // Method ID 宏定义
    for (size_t i = 0; i < svc.methods.size(); ++i) {
        uint32_t mid = fnv1a_hash(svc.methods[i].name);
        std::string upper_name = cToSnakeCase(svc.methods[i].name);
        for (size_t j = 0; j < upper_name.size(); ++j)
            upper_name[j] = static_cast<char>(toupper(static_cast<unsigned char>(upper_name[j])));
        os << "#define " << prefix << "_METHOD_" << upper_name
           << " 0x" << std::hex << mid << std::dec << "u\n";
    }
    os << "\n";

    // Method IDL hash 宏定义（用于运行时 IDL 兼容性校验）
    for (size_t i = 0; i < svc.methods.size(); ++i) {
        const MethodDef& m = svc.methods[i];
        uint32_t idl_hash = computeMethodHash(m, ast, *context_);
        std::string upper_name = cToSnakeCase(m.name);
        for (size_t j = 0; j < upper_name.size(); ++j)
            upper_name[j] = static_cast<char>(toupper(static_cast<unsigned char>(upper_name[j])));
        os << "#define " << prefix << "_METHOD_" << upper_name << "_IDL_HASH"
           << " 0x" << std::hex << idl_hash << std::dec << "u\n";
    }
    os << "\n";

    for (size_t i = 0; i < svc.methods.size(); ++i) {
        const MethodDef& m = svc.methods[i];
        std::string handler_typedef = prefix + "_" + cToSnakeCase(m.name) + "_handler_t";
        std::string handler_decl = prefix + "_impl_" + cToSnakeCase(m.name);
        os << "typedef void (*" << handler_typedef << ")(";
        emitStubHandlerParams(os, m, pkg_);
        os << ");\n";

        os << "omni_impl " << handler_decl << "(";
        emitStubHandlerParams(os, m, pkg_);
        os << ");\n\n";
    }

    os << "typedef struct " << prefix << "_callbacks {\n";
    for (size_t i = 0; i < svc.methods.size(); ++i) {
        const MethodDef& m = svc.methods[i];
        std::string handler_typedef = prefix + "_" + cToSnakeCase(m.name) + "_handler_t";
        if (m.has_param && m.param.type.primitive == TYPE_BYTES) {
            os << "    /* " << m.name << ": bytes parameter: pass pointer + length. */\n";
        }
        if (!m.return_type.isVoid() && m.return_type.primitive == TYPE_STRING) {
            os << "    /* " << m.name << ": string result: allocate with omni_strdup(); the stub frees it after serialization. */\n";
        }
        if (!m.return_type.isVoid() && m.return_type.primitive == TYPE_BYTES) {
            os << "    /* " << m.name << ": bytes result: allocate with omni_malloc(), set *result_len; the stub frees it. */\n";
        }
        if (!m.return_type.isVoid() &&
            (m.return_type.isArray() || m.return_type.isCustom())) {
            os << "    /* " << m.name << ": fill *result; dynamic fields must be allocated with omni_malloc(); the stub serializes then destroys it with *_destroy() after the reply. */\n";
        }
        os << "    " << handler_typedef << " " << m.name << ";\n";
    }
    os << "    void* user_data;\n";
    os << "} " << prefix << "_callbacks;\n\n";

    os << "omni_service_t* " << prefix << "_stub_create_from_callbacks(const " << prefix << "_callbacks* cbs);\n";
    os << "/* Default entry: binds every *_impl_* implementation; a missing implementation is a link error. */\n";
    os << "static inline omni_service_t* " << prefix << "_stub_create(void* user_data) {\n";
    os << "    " << prefix << "_callbacks cbs;\n";
    os << "    memset(&cbs, 0, sizeof(cbs));\n";
    for (size_t i = 0; i < svc.methods.size(); ++i) {
        const MethodDef& m = svc.methods[i];
        os << "    cbs." << m.name << " = " << prefix << "_impl_" << cToSnakeCase(m.name) << ";\n";
    }
    os << "    cbs.user_data = user_data;\n";
    os << "    return " << prefix << "_stub_create_from_callbacks(&cbs);\n";
    os << "}\n\n";
    os << "void " << prefix << "_stub_destroy(omni_service_t* svc);\n\n";

    // Topic 发布/删除辅助函数
    for (size_t i = 0; i < svc.publishes.size(); ++i) {
        const std::string& topic = svc.publishes[i];
        std::string topic_type = pkg_ + "_" + topic;
        const TopicDef* t = findTopicDef(ast, topic);
        const bool keyed = t && t->key_type != TYPE_VOID;
        std::string snake = cToSnakeCase(topic);
        os << "int " << prefix << "_publish_" << snake << "(omni_runtime_t* _omni_runtime";
        if (keyed) {
            os << ", " << (t->key_type == TYPE_UINT64 ? "uint64_t" : "uint32_t")
               << " _omni_key";
        }
        os << ", const " << topic_type << "* _omni_value);\n";
        os << "int " << prefix << "_remove_" << snake << "(omni_runtime_t* _omni_runtime";
        if (keyed) {
            os << ", " << (t->key_type == TYPE_UINT64 ? "uint64_t" : "uint32_t")
               << " _omni_key";
        }
        os << ");\n";
    }
    if (!svc.publishes.empty()) os << "\n";
}

void CCodeGen::genServiceProxyHeader(const ServiceDef& svc, const AstFile& /*ast*/, std::ostream& os) {
    std::string prefix = pkg_ + "_" + svc.name;

    os << "/* ---- " << svc.name << " Proxy (Client Side) ---- */\n\n";

    os << "#define " << prefix << "_PROXY_MAX_SUBSCRIPTIONS 8\n\n";

    os << "typedef struct " << prefix << "_proxy {\n";
    os << "    omni_runtime_t* runtime;\n";
    os << "    int connected;\n";
    os << "    int auto_reconnect_enabled;\n";
    os << "    uint32_t reconnect_interval_ms;\n";
    os << "    void (*death_callback)(void* user_data);\n";
    os << "    void* death_user_data;\n";
    os << "    uint64_t watch_id;\n";
    os << "    void* _sub_ctxs[" << prefix << "_PROXY_MAX_SUBSCRIPTIONS];\n";
    os << "    void (*_sub_destroy[" << prefix << "_PROXY_MAX_SUBSCRIPTIONS])(void*);\n";
    os << "    const char* _sub_topics[" << prefix << "_PROXY_MAX_SUBSCRIPTIONS];\n";
    os << "    int _sub_ctx_count;\n";
    os << "    int instance_bound;\n";
    // MAX_SERVICE_NAME_LENGTH(256) + 1，容量与 SM/运行时的身份长度上限一致
    os << "    char instance_host_id[257];\n";
    os << "    char instance_id[257];\n";
    os << "} " << prefix << "_proxy;\n\n";

    os << "void " << prefix << "_proxy_init(" << prefix << "_proxy* p, omni_runtime_t* runtime);\n";
    os << "int  " << prefix << "_proxy_set_instance(" << prefix << "_proxy* p,\n";
    os << "    const char* host_id, const char* instance_id);\n";
    os << "int  " << prefix << "_proxy_set_instance_id(" << prefix << "_proxy* p,\n";
    os << "    const char* instance_id);\n";
    os << "void " << prefix << "_proxy_disconnect(" << prefix << "_proxy* p);\n";
    os << "void " << prefix << "_proxy_destroy(" << prefix << "_proxy* p);\n";
    os << "int  " << prefix << "_proxy_is_connected(const " << prefix << "_proxy* p);\n";
    os << "void " << prefix << "_proxy_enable_auto_reconnect(" << prefix << "_proxy* p, int enable);\n";
    os << "void " << prefix << "_proxy_set_reconnect_interval(" << prefix << "_proxy* p, uint32_t interval_ms);\n";
    os << "void " << prefix << "_proxy_start_heartbeat(" << prefix << "_proxy* p, uint32_t interval_ms, uint32_t timeout_ms);\n";
    os << "void " << prefix << "_proxy_stop_heartbeat(" << prefix << "_proxy* p);\n\n";

    // 方法 Proxy
    for (size_t i = 0; i < svc.methods.size(); ++i) {
        const MethodDef& m = svc.methods[i];
        std::string fn_name = prefix + "_proxy_" + cToSnakeCase(m.name);

        if (m.return_type.isVoid()) {
            os << "void " << fn_name << "(" << prefix << "_proxy* p";
        } else {
            os << "int  " << fn_name << "(" << prefix << "_proxy* p";
        }
        emitProxyMethodParams(os, m, pkg_, true);
        os << ");\n";
    }
    os << "\n";

    // 订阅辅助函数
    for (size_t i = 0; i < svc.publishes.size(); ++i) {
        const std::string& topic = svc.publishes[i];
        std::string topic_type = pkg_ + "_" + topic;
        std::string snake = cToSnakeCase(topic);
        os << "int  " << prefix << "_proxy_subscribe_" << snake << "(" << prefix
           << "_proxy* p, " << topic_type << "_update_cb callback, void* user_data);\n";
        os << "int  " << prefix << "_proxy_unsubscribe_" << snake << "(" << prefix
           << "_proxy* p);\n";
    }

    // 数据面连接断开回调
    os << "void " << prefix << "_proxy_on_service_died(" << prefix << "_proxy* p,\n";
    os << "    void (*callback)(void* user_data), void* user_data);\n\n";
}

} // namespace omnic
