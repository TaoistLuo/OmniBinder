#include "codegen_cpp.h"
#include <cctype>
#include <fstream>
#include <cstdio>

namespace omnic {

std::string cppTypeName(const TypeRef& type) {
    switch (type.primitive) {
    case TYPE_BOOL:    return "bool";
    case TYPE_INT8:    return "int8_t";
    case TYPE_UINT8:   return "uint8_t";
    case TYPE_INT16:   return "int16_t";
    case TYPE_UINT16:  return "uint16_t";
    case TYPE_INT32:   return "int32_t";
    case TYPE_UINT32:  return "uint32_t";
    case TYPE_INT64:   return "int64_t";
    case TYPE_UINT64:  return "uint64_t";
    case TYPE_FLOAT32: return "float";
    case TYPE_FLOAT64: return "double";
    case TYPE_STRING:  return "std::string";
    case TYPE_BYTES:   return "std::vector<uint8_t>";
    case TYPE_VOID:    return "void";
    case TYPE_CUSTOM:
        if (!type.package_name.empty()) {
            return type.package_name + "::" + type.custom_name;
        }
        return type.custom_name;
    case TYPE_ARRAY:
        if (type.element_type) {
            return "std::vector<" + cppTypeName(*type.element_type) + ">";
        }
        return "std::vector<void*>";
    default: return "void";
    }
}

bool isReferenceType(const TypeRef& type) {
    if (type.primitive == TYPE_CUSTOM && type.custom_kind == CUSTOM_ENUM) {
        return false;
    }
    return type.primitive == TYPE_STRING || type.primitive == TYPE_BYTES ||
           type.primitive == TYPE_CUSTOM || type.primitive == TYPE_ARRAY;
}

/* @brief 将基础类型映射到 Buffer 读写方法后缀
 * @param[in] type 类型引用
 * @return 方法后缀（如 "Int32"、"String"）
 */
static std::string bufferMethodSuffix(const TypeRef& type) {
    switch (type.primitive) {
    case TYPE_BOOL:    return "Bool";
    case TYPE_INT8:    return "Int8";
    case TYPE_UINT8:   return "Uint8";
    case TYPE_INT16:   return "Int16";
    case TYPE_UINT16:  return "Uint16";
    case TYPE_INT32:   return "Int32";
    case TYPE_UINT32:  return "Uint32";
    case TYPE_INT64:   return "Int64";
    case TYPE_UINT64:  return "Uint64";
    case TYPE_FLOAT32: return "Float32";
    case TYPE_FLOAT64: return "Float64";
    case TYPE_STRING:  return "String";
    case TYPE_BYTES:   return "Bytes";
    default: return "";
    }
}

static bool isCppEnum(const TypeRef& type) {
    return type.primitive == TYPE_CUSTOM && type.custom_kind == CUSTOM_ENUM;
}

static std::string cppPrimitiveTypeName(PrimitiveType p) {
    switch (p) {
    case TYPE_BOOL:    return "bool";
    case TYPE_INT8:    return "std::int8_t";
    case TYPE_UINT8:   return "std::uint8_t";
    case TYPE_INT16:   return "std::int16_t";
    case TYPE_UINT16:  return "std::uint16_t";
    case TYPE_INT32:   return "std::int32_t";
    case TYPE_UINT32:  return "std::uint32_t";
    case TYPE_INT64:   return "std::int64_t";
    case TYPE_UINT64:  return "std::uint64_t";
    case TYPE_FLOAT32: return "float";
    case TYPE_FLOAT64: return "double";
    default:           return "void";
    }
}

/* @brief 获取生成代码中枚举类型的全限定 C++ 名称
 * @param[in] type 枚举类型引用
 * @param[in] pkg 当前生成包的包名
 * @return 以全局作用域开头的限定类型名（如 ::demo::PayloadTag）
 * @note 必须先完成语义校验（enum_underlying/custom_kind 已赋值）。
 *       生成类内一律使用全限定名，避免枚举或 union 自身命名为 Tag 时
 *       与类内别名 Tag 发生作用域遮蔽。
 */
static std::string cppQualifiedEnumType(const TypeRef& type, const std::string& pkg) {
    const std::string package = type.package_name.empty() ? pkg : type.package_name;
    return "::" + package + "::" + type.custom_name;
}

static std::string primitiveBufferSuffix(PrimitiveType p) {
    switch (p) {
    case TYPE_BOOL:    return "Bool";
    case TYPE_INT8:    return "Int8";
    case TYPE_UINT8:   return "Uint8";
    case TYPE_INT16:   return "Int16";
    case TYPE_UINT16:  return "Uint16";
    case TYPE_INT32:   return "Int32";
    case TYPE_UINT32:  return "Uint32";
    case TYPE_INT64:   return "Int64";
    case TYPE_UINT64:  return "Uint64";
    case TYPE_FLOAT32: return "Float32";
    case TYPE_FLOAT64: return "Float64";
    case TYPE_STRING:  return "String";
    case TYPE_BYTES:   return "Bytes";
    default:           return "";
    }
}

static void emitSerializeValue(const TypeRef& type, const std::string& expr,
                        const std::string& buffer_name, const std::string& indent,
                        int depth, const std::string& fail_stmt, std::ostream& os) {
    switch (type.primitive) {
    case TYPE_BOOL:
    case TYPE_INT8:
    case TYPE_UINT8:
    case TYPE_INT16:
    case TYPE_UINT16:
    case TYPE_INT32:
    case TYPE_UINT32:
    case TYPE_INT64:
    case TYPE_UINT64:
    case TYPE_FLOAT32:
    case TYPE_FLOAT64:
    case TYPE_STRING:
    case TYPE_BYTES:
        os << indent << "if (!" << buffer_name << ".write" << bufferMethodSuffix(type)
           << "(" << expr << ")) " << fail_stmt << "\n";
        break;
    case TYPE_CUSTOM:
        if (isCppEnum(type)) {
            os << indent << "if (!" << buffer_name << ".write"
               << primitiveBufferSuffix(type.enum_underlying) << "(static_cast<"
               << cppPrimitiveTypeName(type.enum_underlying) << ">(" << expr
               << "))) " << fail_stmt << "\n";
        } else {
            os << indent << "if (!" << expr << ".serialize(" << buffer_name << ")) "
               << fail_stmt << "\n";
        }
        break;
    case TYPE_ARRAY: {
        std::string idx = "i" + std::to_string(depth);
        os << indent << "if (!" << buffer_name << ".writeUint32(static_cast<uint32_t>("
           << expr << ".size()))) " << fail_stmt << "\n";
        os << indent << "for (size_t " << idx << " = 0; " << idx << " < "
           << expr << ".size(); ++" << idx << ") {\n";
        emitSerializeValue(*type.element_type, expr + "[" + idx + "]", buffer_name,
                           indent + "    ", depth + 1, fail_stmt, os);
        os << indent << "}\n";
        break;
    }
    default:
        break;
    }
}

static void emitDeserializeValue(const TypeRef& type, const std::string& target,
                          const std::string& buffer_name, const std::string& indent,
                          int depth, const std::string& fail_stmt, std::ostream& os) {
    switch (type.primitive) {
    case TYPE_BOOL:
    case TYPE_INT8:
    case TYPE_UINT8:
    case TYPE_INT16:
    case TYPE_UINT16:
    case TYPE_INT32:
    case TYPE_UINT32:
    case TYPE_INT64:
    case TYPE_UINT64:
    case TYPE_FLOAT32:
    case TYPE_FLOAT64:
    case TYPE_STRING:
    case TYPE_BYTES:
        os << indent << "if (!" << buffer_name << ".tryRead"
           << bufferMethodSuffix(type) << "(" << target << ")) " << fail_stmt << "\n";
        break;
    case TYPE_CUSTOM:
        if (isCppEnum(type)) {
            const std::string tmp = "enum_value_" + std::to_string(depth);
            os << indent << "{ " << cppPrimitiveTypeName(type.enum_underlying) << " "
               << tmp << " = 0; if (!" << buffer_name << ".tryRead"
               << primitiveBufferSuffix(type.enum_underlying) << "(" << tmp << ")) "
               << fail_stmt << " " << target << " = static_cast<" << cppTypeName(type)
               << ">(" << tmp << "); }\n";
        } else {
            os << indent << "if (!" << target << ".deserialize(" << buffer_name
               << ")) " << fail_stmt << "\n";
        }
        break;
    case TYPE_ARRAY: {
        std::string count = "cnt" + std::to_string(depth);
        std::string idx = "i" + std::to_string(depth);
        const size_t min_wire_size = minimumWireSize(*type.element_type);
        os << indent << "{ uint32_t " << count << " = 0; if (!" << buffer_name
           << ".tryReadUint32(" << count << ")) " << fail_stmt;
    os << " if (" << count << " > omnibinder::MAX_ARRAY_ELEMENTS) " << fail_stmt;
        if (min_wire_size != 0) {
            os << " if (static_cast<size_t>(" << count << ") > " << buffer_name
               << ".remaining() / " << min_wire_size << "u) " << fail_stmt;
        } else {
    os << " if (" << count << " > omnibinder::MAX_ZERO_WIRE_ARRAY_ELEMENTS) " << fail_stmt;
        }
    os << " if (static_cast<size_t>(" << count << ") > omnibinder::MAX_MESSAGE_SIZE / sizeof("
           << cppTypeName(*type.element_type) << ")) " << fail_stmt;
        os << " " << target << ".resize(" << count << ");\n";
        os << indent << "  for (uint32_t " << idx << " = 0; " << idx << " < "
           << count << "; ++" << idx << ") {\n";
        emitDeserializeValue(*type.element_type, target + "[" + idx + "]", buffer_name,
                             indent + "    ", depth + 1, fail_stmt, os);
        os << indent << "  }}\n";
        break;
    }
    default:
        break;
    }
}

bool CppCodeGen::generate(const AstFile& ast, const std::string& output_dir,
                          const std::string& filename, const ParseContext& context) {
    pkg_ = ast.package_name;
    context_ = &context;
    ast_ = &ast;

    std::string header_path = output_dir + "/" + filename + ".h";
    std::string source_path = output_dir + "/" + filename + ".cpp";

    std::ofstream hdr(header_path.c_str());
    std::ofstream src(source_path.c_str());

    if (!hdr.is_open() || !src.is_open()) return false;

    generateHeader(ast, hdr, filename);
    generateSource(ast, src, filename);
    return true;
}

void CppCodeGen::generateHeader(const AstFile& ast, std::ostream& os, const std::string& filename) {
    std::string guard = sanitizeIdentifierPrefix(filename) + "_H";

    emitGeneratedFileBanner(os,
                            filename + ".h",
                            filename,
                            "Auto-generated OmniBinder C++ declarations",
                            "Generated from OmniBinder IDL for C++ declarations and client/server bindings.");

    os << "#ifndef " << guard << "\n";
    os << "#define " << guard << "\n\n";
    os << "#include <omnibinder/service.h>\n";
    os << "#include <omnibinder/proxy_base.h>\n";
    os << "#include <omnibinder/result.h>\n";
    os << "#include <cstddef>\n#include <cstdint>\n#include <new>\n#include <string>\n"
          "#include <type_traits>\n#include <utility>\n#include <vector>\n"
          "#include <functional>\n\n";

    // 生成被导入包的 #include（同包片段已合并到当前输出，不再 include 自身）
    bool any_include = false;
    for (size_t i = 0; i < ast.imported_packages.size(); ++i) {
        const std::string& imp = ast.imported_packages[i];
        if (imp == ast.package_name) continue;
        os << "#include \"" << packageOutputBasename(*context_, imp) << ".h\"\n";
        any_include = true;
    }
    if (any_include) os << "\n";

    os << "namespace " << pkg_ << " {\n\n";

    for (size_t i = 0; i < ast.enums.size(); ++i) genEnum(ast.enums[i], os);
    // array<T> 成员（std::vector<T>）只要求 T 可见；先前置声明全部值类型，
    // 再按真正的按值依赖顺序定义，支持经数组间接的递归类型组合。
    bool has_value_types = !ast.structs.empty() || !ast.topics.empty() ||
                           !ast.unions.empty();
    if (has_value_types) {
        for (size_t i = 0; i < ast.structs.size(); ++i)
            os << "struct " << ast.structs[i].name << ";\n";
        for (size_t i = 0; i < ast.topics.size(); ++i)
            os << "struct " << ast.topics[i].name << ";\n";
        for (size_t i = 0; i < ast.unions.size(); ++i)
            os << "class " << ast.unions[i].name << ";\n";
        os << "\n";
    }
    std::vector<ValueTypeOrderEntry> ordered = orderedValueTypes(ast);
    for (size_t i = 0; i < ordered.size(); ++i) {
        const ValueTypeOrderEntry& entry = ordered[i];
        if (entry.kind == VALUE_TYPE_STRUCT) genStruct(ast.structs[entry.index], os);
        else if (entry.kind == VALUE_TYPE_TOPIC) genTopic(ast.topics[entry.index], ast, os);
        else genUnion(ast.unions[entry.index], ast, os);
    }
    for (size_t i = 0; i < ast.services.size(); ++i) {
        genStub(ast.services[i], os);
        genProxy(ast.services[i], os);
    }

    os << "} // namespace " << pkg_ << "\n\n";
    os << "#endif // " << guard << "\n";
}

void CppCodeGen::emitStructFields(const std::string& type_name,
                                  const std::vector<FieldDef>& fields, std::ostream& os) {
    os << "struct " << type_name << " {\n";
    for (size_t i = 0; i < fields.size(); ++i) {
        os << "    " << cppTypeName(fields[i].type) << " " << fields[i].name << ";\n";
    }
}

void CppCodeGen::emitStructCtorAndDecls(const std::string& type_name,
                                        const std::vector<FieldDef>& fields, std::ostream& os) {
    os << "\n    " << type_name << "()";
    bool first = true;
    for (size_t i = 0; i < fields.size(); ++i) {
        if (!isReferenceType(fields[i].type)) {
            os << (first ? " : " : ", ") << fields[i].name << "(";
            if (fields[i].type.primitive == TYPE_CUSTOM &&
                fields[i].type.custom_kind == CUSTOM_ENUM) {
                os << "static_cast<" << cppTypeName(fields[i].type) << ">(0)";
            } else {
                os << "0";
            }
            os << ")";
            first = false;
        }
    }
    os << " {}\n";
    os << "    bool serialize(omnibinder::Buffer& buf) const;\n";
    os << "    bool deserialize(omnibinder::Buffer& buf);\n";
    os << "};\n\n";
}

void CppCodeGen::genStruct(const StructDef& s, std::ostream& os) {
    emitStructFields(s.name, s.fields, os);
    emitStructCtorAndDecls(s.name, s.fields, os);
}

void CppCodeGen::genEnum(const EnumDef& e, std::ostream& os) {
    os << "enum class " << e.name << " : " << cppPrimitiveTypeName(e.underlying) << " {\n";
    for (size_t i = 0; i < e.values.size(); ++i) {
        os << "    " << e.values[i].name << " = " << e.values[i].value;
        if (i + 1 < e.values.size()) os << ",";
        os << "\n";
    }
    os << "};\n\n";
}

static std::string maxTypeExpr(const char* op, const std::vector<std::string>& types) {
    std::string result = std::string(op) + "(" + types[types.size() - 1] + ")";
    for (size_t i = types.size() - 1; i > 0; --i) {
        const std::string left = std::string(op) + "(" + types[i - 1] + ")";
        result = "(" + left + " > " + result + " ? " + left + " : " + result + ")";
    }
    return result;
}

void CppCodeGen::genUnion(const UnionDef& u, const AstFile& /*ast*/, std::ostream& os) {
    std::vector<std::string> branch_types;
    for (size_t i = 0; i < u.branches.size(); ++i)
        branch_types.push_back(cppTypeName(u.branches[i].type));
    const std::string size_expr = maxTypeExpr("sizeof", branch_types);
    const std::string align_expr = maxTypeExpr("alignof", branch_types);
    const std::string tag_type = cppQualifiedEnumType(u.tag_enum, pkg_);

    os << "class " << u.name << " {\n";
    os << "public:\n";
    if (u.name != "Tag") {
        os << "    using Tag = " << tag_type << ";\n";
    }
    os << "\n";
    os << "    " << u.name << "();\n";
    os << "    " << u.name << "(const " << u.name << "& other);\n";
    os << "    " << u.name << "(" << u.name << "&& other) noexcept;\n";
    os << "    " << u.name << "& operator=(const " << u.name << "& other);\n";
    os << "    " << u.name << "& operator=(" << u.name << "&& other) noexcept;\n";
    os << "    ~" << u.name << "();\n\n";
    os << "    void clear();\n";
    os << "    " << tag_type << " tag() const { return tag_; }\n";

    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        const std::string type_name = cppTypeName(branch.type);
        os << "    bool is_" << branch.name << "() const noexcept { return tag_ == " << tag_type << "::"
           << branch.tag_member << "; }\n";
        // 不激活分支的受检访问：未激活返回 nullptr，避免隐式 clear/激活掩盖 bug。
        os << "    " << type_name << "* get_" << branch.name
           << "() noexcept { return tag_ == " << tag_type << "::" << branch.tag_member
           << " ? reinterpret_cast<" << type_name << "*>(&storage_) : nullptr; }\n";
        os << "    const " << type_name << "* get_" << branch.name
           << "() const noexcept { return tag_ == " << tag_type << "::" << branch.tag_member
           << " ? reinterpret_cast<const " << type_name << "*>(&storage_) : nullptr; }\n";
        os << "    " << type_name << "& emplace_" << branch.name << "();\n";
        os << "    void set_" << branch.name << "(" << type_name << " value);\n";
    }
    os << "\n    bool serialize(omnibinder::Buffer& buf) const;\n";
    os << "    bool deserialize(omnibinder::Buffer& buf);\n\n";
    os << "private:\n";
    os << "    template <typename T> static void destroy_at(void* p) {\n";
    os << "        reinterpret_cast<T*>(p)->~T();\n";
    os << "    }\n";
    os << "    " << tag_type << " tag_;\n";
    os << "    std::aligned_storage<" << size_expr << ", " << align_expr
       << ">::type storage_;\n";
    os << "};\n\n";
}

void CppCodeGen::genTopic(const TopicDef& t, const AstFile& ast, std::ostream& os) {
    emitStructFields(t.name, t.fields, os);
    os << "\n    static const uint32_t TOPIC_ID = 0x" << std::hex << fnv1a_hash(t.name) << std::dec << "u;\n";
    os << "    static const uint32_t TOPIC_IDL_HASH = 0x" << std::hex << computeTopicHash(t, ast, *context_) << std::dec << "u;\n";
    emitStructCtorAndDecls(t.name, t.fields, os);

    os << "struct " << t.name << "Update {\n";
    if (t.key_type != TYPE_VOID) {
        os << "    " << cppPrimitiveTypeName(t.key_type) << " " << t.key_name << ";\n";
    }
    os << "    std::string publisher_service;\n"
          "    std::string instance_id;\n"
          "    uint64_t version;\n"
          "    bool reset;\n"
          "    bool snapshot;\n"
          "    bool snapshot_end;\n"
          "    bool removed;\n"
          "    ::" << pkg_ << "::" << t.name << " value;\n\n"
          "    " << t.name << "Update()\n"
          "        : ";
    if (t.key_type != TYPE_VOID) {
        os << t.key_name << "(0),\n          ";
    }
    os << "version(0), reset(false), snapshot(false)\n"
          "        , snapshot_end(false), removed(false) {}\n"
          "};\n"
          "typedef std::function<void(const " << t.name << "Update&)> "
       << t.name << "Callback;\n\n";
}

const TopicDef* CppCodeGen::findTopic(const std::string& name) const {
    if (!ast_) return NULL;
    for (size_t i = 0; i < ast_->topics.size(); ++i) {
        if (ast_->topics[i].name == name) return &ast_->topics[i];
    }
    return NULL;
}

void CppCodeGen::genStub(const ServiceDef& svc, std::ostream& os) {
    os << "class " << svc.name << "Stub : public omnibinder::Service {\n";
    os << "public:\n";
    os << "    " << svc.name << "Stub() : Service(\"" << svc.name << "\") {}\n";
    os << "    virtual ~" << svc.name << "Stub() {}\n\n";
    // serviceName() 由基类默认返回构造名，无需在此重复生成
    os << "    const omnibinder::InterfaceInfo& interfaceInfo() const override;\n\n";

    for (size_t i = 0; i < svc.methods.size(); ++i) {
        const MethodDef& m = svc.methods[i];
        os << "    virtual " << cppTypeName(m.return_type) << " " << m.name << "(";
        if (m.has_param) {
            if (isReferenceType(m.param.type)) {
                os << "const " << cppTypeName(m.param.type) << "& " << m.param.name;
            } else {
                os << cppTypeName(m.param.type) << " " << m.param.name;
            }
        }
        os << ") = 0;\n";
    }

    for (size_t i = 0; i < svc.publishes.size(); ++i) {
        const std::string& topic = svc.publishes[i];
        const TopicDef* t = findTopic(topic);
        const bool keyed = t && t->key_type != TYPE_VOID;
        const std::string value_type = (keyed && t->key_name == topic)
            ? "::" + pkg_ + "::" + topic : topic;
        os << "    int Publish" << topic << "(";
        if (keyed) {
            os << cppPrimitiveTypeName(t->key_type) << " " << t->key_name << ", ";
        }
        os << "const " << value_type << "& value);\n";
        os << "    int Remove" << topic << "(";
        if (keyed) {
            os << cppPrimitiveTypeName(t->key_type) << " " << t->key_name;
        }
        os << ");\n";
    }

    os << "\nprotected:\n";
    if (!svc.publishes.empty()) {
        os << "    void onStart() override;\n";
    }
    os << "    int onInvoke(uint32_t method_id, const omnibinder::Buffer& request, omnibinder::Buffer& response) override;\n";
    os << "};\n\n";
}

void CppCodeGen::genProxy(const ServiceDef& svc, std::ostream& os) {
    os << "class " << svc.name << "Proxy : public omnibinder::ServiceProxyBase {\n";
    os << "public:\n";
    os << "    explicit " << svc.name << "Proxy(omnibinder::OmniRuntime& runtime)\n";
    os << "        : ServiceProxyBase(runtime, \"" << svc.name << "\") {}\n\n";

    for (size_t i = 0; i < svc.methods.size(); ++i) {
        const MethodDef& m = svc.methods[i];
        os << "    " << (m.return_type.isVoid() ? "int" :
               ("omnibinder::Result<" + cppTypeName(m.return_type) + ">"))
           << " " << m.name << "(";
        if (m.has_param) {
            if (isReferenceType(m.param.type)) {
                os << "const " << cppTypeName(m.param.type) << "& " << m.param.name;
            } else {
                os << cppTypeName(m.param.type) << " " << m.param.name;
            }
        }
        os << ");\n";
    }

    for (size_t i = 0; i < svc.publishes.size(); ++i) {
        const std::string& topic = svc.publishes[i];
        os << "    void Subscribe" << topic << "(const " << topic << "Callback& callback);\n";
        os << "    void Unsubscribe" << topic << "();\n";
    }

    os << "\n    // Proxy 由 runtime start() 自动连接；setInstance() 仅配置目标实例。\n";
    os << "    // Inherited from ServiceProxyBase: setInstance(), isConnected(),\n";
    os << "    //   enableAutoReconnect(), startHeartbeat(), stopHeartbeat(), OnServiceDied().\n";

    os << "};\n\n";
}

void CppCodeGen::genUnionMethods(const UnionDef& u, const std::string& type_name,
                                 std::ostream& os) {
    const std::string tag_type = cppQualifiedEnumType(u.tag_enum, pkg_);
    os << type_name << "::" << type_name << "() : tag_(static_cast<" << tag_type << ">(0)) {}\n\n";

    os << type_name << "::" << type_name << "(const " << type_name
       << "& other) : tag_(static_cast<" << tag_type << ">(0)) {\n";
    os << "    switch (other.tag_) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        const std::string t = cppTypeName(branch.type);
        os << "    case " << tag_type << "::" << branch.tag_member << ":\n";
        os << "        new (&storage_) " << t << "(*reinterpret_cast<const " << t
           << "*>(&other.storage_));\n";
        os << "        tag_ = other.tag_;\n";
        os << "        break;\n";
    }
    os << "    default: break;\n";
    os << "    }\n";
    os << "}\n\n";

    os << type_name << "::" << type_name << "(" << type_name
       << "&& other) noexcept : tag_(static_cast<" << tag_type << ">(0)) {\n";
    os << "    switch (other.tag_) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        const std::string t = cppTypeName(branch.type);
        os << "    case " << tag_type << "::" << branch.tag_member << ":\n";
        os << "        new (&storage_) " << t << "(std::move(*reinterpret_cast<" << t
           << "*>(&other.storage_)));\n";
        os << "        tag_ = other.tag_;\n";
        os << "        break;\n";
    }
    os << "    default: break;\n";
    os << "    }\n";
    os << "    other.clear();\n";
    os << "}\n\n";

    os << type_name << "::~" << type_name << "() {\n";
    os << "    clear();\n";
    os << "}\n\n";

    os << type_name << "& " << type_name << "::operator=(const " << type_name
       << "& other) {\n";
    os << "    if (this != &other) {\n";
    os << "        clear();\n";
    os << "        switch (other.tag_) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        const std::string t = cppTypeName(branch.type);
        os << "        case " << tag_type << "::" << branch.tag_member << ":\n";
        os << "            new (&storage_) " << t << "(*reinterpret_cast<const " << t
           << "*>(&other.storage_));\n";
        os << "            tag_ = other.tag_;\n";
        os << "            break;\n";
    }
    os << "        default: break;\n";
    os << "        }\n";
    os << "    }\n";
    os << "    return *this;\n";
    os << "}\n\n";

    os << type_name << "& " << type_name << "::operator=(" << type_name
       << "&& other) noexcept {\n";
    os << "    if (this != &other) {\n";
    os << "        clear();\n";
    os << "        switch (other.tag_) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        const std::string t = cppTypeName(branch.type);
        os << "        case " << tag_type << "::" << branch.tag_member << ":\n";
        os << "            new (&storage_) " << t << "(std::move(*reinterpret_cast<" << t
           << "*>(&other.storage_)));\n";
        os << "            tag_ = other.tag_;\n";
        os << "            break;\n";
    }
    os << "        default: break;\n";
    os << "        }\n";
    os << "        other.clear();\n";
    os << "    }\n";
    os << "    return *this;\n";
    os << "}\n\n";

    os << "void " << type_name << "::clear() {\n";
    os << "    switch (tag_) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        os << "    case " << tag_type << "::" << branch.tag_member << ":\n";
        os << "        destroy_at<" << cppTypeName(branch.type) << ">(&storage_);\n";
        os << "        break;\n";
    }
    os << "    default: break;\n";
    os << "    }\n";
    os << "    tag_ = static_cast<" << tag_type << ">(0);\n";
    os << "}\n\n";

    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        const std::string t = cppTypeName(branch.type);
        os << t << "& " << type_name << "::emplace_" << branch.name << "() {\n";
        os << "    clear();\n";
        os << "    new (&storage_) " << t << "();\n";
        os << "    tag_ = " << tag_type << "::" << branch.tag_member << ";\n";
        os << "    return *reinterpret_cast<" << t << "*>(&storage_);\n";
        os << "}\n\n";

        os << "void " << type_name << "::set_" << branch.name << "(" << t << " value) {\n";
        os << "    clear();\n";
        os << "    new (&storage_) " << t << "(std::move(value));\n";
        os << "    tag_ = " << tag_type << "::" << branch.tag_member << ";\n";
        os << "}\n\n";
    }
}

void CppCodeGen::genUnionSerialize(const UnionDef& u, const std::string& type_name,
                                   std::ostream& os) {
    const std::string tag_type = cppQualifiedEnumType(u.tag_enum, pkg_);
    const std::string tag_cpp = cppPrimitiveTypeName(u.tag_enum.enum_underlying);
    const std::string suffix = primitiveBufferSuffix(u.tag_enum.enum_underlying);
    os << "bool " << type_name << "::serialize(omnibinder::Buffer& buf) const {\n";
    os << "    const size_t start = buf.writePosition();\n";
    os << "    const " << tag_cpp << " tag_value = static_cast<" << tag_cpp
       << ">(tag_);\n";
    os << "    if (tag_value == 0) {\n";
    os << "        if (!buf.write" << suffix << "(static_cast<" << tag_cpp
       << ">(0))) { buf.setWritePosition(start); return false; }\n";
    os << "        return true;\n";
    os << "    }\n";
    os << "    switch (tag_) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        os << "    case " << tag_type << "::" << branch.tag_member << ":\n";
        os << "        if (!buf.write" << suffix
           << "(tag_value)) { buf.setWritePosition(start); return false; }\n";
        emitSerializeValue(branch.type, "(*get_" + branch.name + "())", "buf", "        ", 0,
                           "{ buf.setWritePosition(start); return false; }", os);
        os << "        return true;\n";
    }
    os << "    default: return false;\n";
    os << "    }\n";
    os << "}\n\n";
}

void CppCodeGen::genUnionDeserialize(const UnionDef& u, const std::string& type_name,
                                     std::ostream& os) {
    const std::string tag_type = cppQualifiedEnumType(u.tag_enum, pkg_);
    const std::string tag_cpp = cppPrimitiveTypeName(u.tag_enum.enum_underlying);
    const std::string suffix = primitiveBufferSuffix(u.tag_enum.enum_underlying);
    os << "bool " << type_name << "::deserialize(omnibinder::Buffer& buf) {\n";
    os << "    clear();\n";
    os << "    " << tag_cpp << " tag_value = 0;\n";
    os << "    if (!buf.tryRead" << suffix << "(tag_value)) return false;\n";
    os << "    if (tag_value == 0) return true;\n";
    os << "    switch (static_cast<" << tag_type << ">(tag_value)) {\n";
    for (size_t i = 0; i < u.branches.size(); ++i) {
        const UnionBranchDef& branch = u.branches[i];
        os << "    case " << tag_type << "::" << branch.tag_member << ": {\n";
        os << "        " << cppTypeName(branch.type) << "& target = emplace_"
           << branch.name << "();\n";
        emitDeserializeValue(branch.type, "target", "buf", "        ", 0,
                             "{ clear(); return false; }", os);
        os << "        return true;\n";
        os << "    }\n";
    }
    os << "    default:\n";
    os << "        clear();\n";
    os << "        return false;\n";
    os << "    }\n";
    os << "}\n\n";
}

void CppCodeGen::generateSource(const AstFile& ast, std::ostream& os, const std::string& filename) {
    emitGeneratedFileBanner(os,
                            filename + ".cpp",
                            filename,
                            "Auto-generated OmniBinder C++ definitions",
                            "Generated from OmniBinder IDL for C++ serialization and proxy/stub implementation glue.");
    os << "#include \"" << filename << ".h\"\n";
    os << "#include <map>\n#include <memory>\n";
    os << "\nnamespace " << pkg_ << " {\n\n";

    // 结构体序列化/反序列化
    for (size_t i = 0; i < ast.structs.size(); ++i) {
        const StructDef& s = ast.structs[i];
        os << "bool " << s.name << "::serialize(omnibinder::Buffer& buf) const {\n";
        genSerialize(s.fields, "", os);
        os << "    return true;\n}\n\n";

        os << "bool " << s.name << "::deserialize(omnibinder::Buffer& buf) {\n";
        genDeserialize(s.fields, "", os);
        os << "    return true;\n}\n\n";
    }

    // topic 序列化/反序列化
    for (size_t i = 0; i < ast.topics.size(); ++i) {
        const TopicDef& t = ast.topics[i];
        os << "bool " << t.name << "::serialize(omnibinder::Buffer& buf) const {\n";
        genSerialize(t.fields, "", os);
        os << "    return true;\n}\n\n";

        os << "bool " << t.name << "::deserialize(omnibinder::Buffer& buf) {\n";
        genDeserialize(t.fields, "", os);
        os << "    return true;\n}\n\n";
    }

    // union 生命周期/访问器/序列化
    for (size_t i = 0; i < ast.unions.size(); ++i) {
        const UnionDef& u = ast.unions[i];
        genUnionMethods(u, u.name, os);
        genUnionSerialize(u, u.name, os);
        genUnionDeserialize(u, u.name, os);
    }

    // topic IDL hash 常量（用于运行时 IDL 兼容性校验）
    for (size_t i = 0; i < ast.topics.size(); ++i) {
        const TopicDef& t = ast.topics[i];
        uint32_t topic_hash = computeTopicHash(t, ast, *context_);
        os << "static const uint32_t s_" << t.name << "_topic_idl_hash = 0x"
           << std::hex << topic_hash << std::dec << "u;\n";
    }
    if (!ast.topics.empty()) os << "\n";

    // 服务 Stub 实现
    for (size_t si = 0; si < ast.services.size(); ++si) {
        const ServiceDef& svc = ast.services[si];
        uint32_t iface_id = fnv1a_hash(pkg_ + "." + svc.name);

        os << "static omnibinder::InterfaceInfo s_" << svc.name << "_info;\n";
        os << "static bool s_" << svc.name << "_info_init = false;\n\n";

        os << "const omnibinder::InterfaceInfo& " << svc.name << "Stub::interfaceInfo() const {\n";
        os << "    if (!s_" << svc.name << "_info_init) {\n";
        os << "        s_" << svc.name << "_info.interface_id = 0x" << std::hex << iface_id << std::dec << "u;\n";
        os << "        s_" << svc.name << "_info.name = \"" << svc.name << "\";\n";
        for (size_t mi = 0; mi < svc.methods.size(); ++mi) {
            const MethodDef& m = svc.methods[mi];
            uint32_t mid = fnv1a_hash(m.name);

            // 生成参数类型字符串
            std::string param_type_str = m.has_param ? cppTypeName(m.param.type) : "";
            // 生成返回类型字符串
            std::string return_type_str = cppTypeName(m.return_type);

            uint32_t idl_hash = computeMethodHash(m, ast, *context_);
            os << "        { omnibinder::MethodInfo mi(0x"
               << std::hex << mid << std::dec << "u, \"" << m.name << "\", \""
               << param_type_str << "\", \"" << return_type_str
               << "\"); mi.idl_hash = 0x" << std::hex << idl_hash << std::dec
               << "u; s_" << svc.name << "_info.methods.push_back(mi); }\n";
        }
        os << "        s_" << svc.name << "_info_init = true;\n";
        os << "    }\n    return s_" << svc.name << "_info;\n}\n\n";

        os << "int " << svc.name << "Stub::onInvoke(uint32_t method_id, const omnibinder::Buffer& request, omnibinder::Buffer& response) {\n";
            os << "    omnibinder::Buffer req(request.data(), request.size());\n";
            os << "    switch (method_id) {\n";
        for (size_t mi = 0; mi < svc.methods.size(); ++mi) {
            const MethodDef& m = svc.methods[mi];
            uint32_t mid = fnv1a_hash(m.name);
            os << "    case 0x" << std::hex << mid << std::dec << "u: {\n";
            if (m.has_param) {
                os << "        " << cppTypeName(m.param.type) << " " << m.param.name << ";\n";
                emitDeserializeValue(m.param.type, m.param.name, "req", "        ", 0,
                                     "return static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE);",
                                     os);
            }
            if (!m.return_type.isVoid()) {
                os << "        " << cppTypeName(m.return_type) << " result = this->" << m.name << "(";
            } else {
                os << "        this->" << m.name << "(";
            }
            if (m.has_param) os << m.param.name;
            os << ");\n";
            if (!m.return_type.isVoid()) {
                emitSerializeValue(m.return_type, "result", "response", "        ", 0,
                                   "return static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE);",
                                   os);
            }
            os << "        return 0;\n    }\n";
        }
        os << "    default: return static_cast<int>(omnibinder::ErrorCode::ERR_METHOD_NOT_FOUND);\n    }\n}\n\n";

        if (!svc.publishes.empty()) {
            os << "void " << svc.name << "Stub::onStart() {\n";
            for (size_t pi = 0; pi < svc.publishes.size(); ++pi) {
                const std::string& topic = svc.publishes[pi];
                const uint32_t period_ms = pi < svc.publish_periods.size()
                    ? svc.publish_periods[pi] : 0u;
                os << "    declarePublishedTopic(\"" << topic << "\", s_"
                   << topic << "_topic_idl_hash, " << period_ms << "u);\n";
            }
            os << "}\n\n";
        }

        for (size_t pi = 0; pi < svc.publishes.size(); ++pi) {
            const std::string& topic = svc.publishes[pi];
            const TopicDef* t = findTopic(topic);
            const bool keyed = t && t->key_type != TYPE_VOID;
            const std::string value_type = (keyed && t->key_name == topic)
                ? "::" + pkg_ + "::" + topic : topic;
            // 局部变量名避开 IDL key 参数名，防止同名遮蔽导致 cast/序列化取错对象。
            std::string value_buf_name = "_omni_buf";
            if (keyed && t->key_name == value_buf_name) value_buf_name += "_";
            os << "int " << svc.name << "Stub::Publish" << topic << "(";
            if (keyed) {
                os << cppPrimitiveTypeName(t->key_type) << " " << t->key_name << ", ";
            }
            os << "const " << value_type << "& value) {\n";
            // 内层作用域允许局部变量与 IDL key 参数同名遮蔽，避免生成代码被非法标识符组合卡住。
            os << "    {\n";
            os << "        omnibinder::Buffer " << value_buf_name << ";\n";
            os << "        if (!value.serialize(" << value_buf_name << ")) return static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE);\n";
            os << "        if (!this->runtime()) return static_cast<int>(omnibinder::ErrorCode::ERR_NOT_RUNNING);\n";
            // key 参数按 IDL 声明命名，必须完全限定 hash 常量，避免合法 key 名
            // 恰好为 s_<Topic>_topic_idl_hash 时把 key 值误当成 IDL hash。
            os << "        return this->runtime()->publishTopicKey(\"" << topic << "\", ::"
               << pkg_ << "::s_" << topic << "_topic_idl_hash, "
               << (keyed ? "static_cast<uint64_t>(" + t->key_name + ")" : std::string("0u"))
               << ", " << value_buf_name << ");\n";
            os << "    }\n";
            os << "}\n\n";

            os << "int " << svc.name << "Stub::Remove" << topic << "(";
            if (keyed) {
                os << cppPrimitiveTypeName(t->key_type) << " " << t->key_name;
            }
            os << ") {\n";
            os << "    if (!this->runtime()) return static_cast<int>(omnibinder::ErrorCode::ERR_NOT_RUNNING);\n";
            os << "    return this->runtime()->removeTopicKey(\"" << topic << "\", "
               << (keyed ? "static_cast<uint64_t>(" + t->key_name + ")" : std::string("0u"))
               << ");\n";
            os << "}\n\n";
        }

        // Proxy 实现 - 仅方法（connect/disconnect 继承自 ServiceProxyBase）
        for (size_t mi = 0; mi < svc.methods.size(); ++mi) {
            const MethodDef& m = svc.methods[mi];
            uint32_t mid = fnv1a_hash(m.name);
            uint32_t idl_hash = computeMethodHash(m, ast, *context_);
            const std::string ret_type = cppTypeName(m.return_type);
            if (m.return_type.isVoid()) {
                os << "int ";
            } else {
                os << "omnibinder::Result<" << ret_type << "> ";
            }
            os << svc.name << "Proxy::" << m.name << "(";
            if (m.has_param) {
                if (isReferenceType(m.param.type)) {
                    os << "const " << cppTypeName(m.param.type) << "& " << m.param.name;
                } else {
                    os << cppTypeName(m.param.type) << " " << m.param.name;
                }
            }
            os << ") {\n";
            os << "    omnibinder::Buffer req";
            if (!m.return_type.isVoid()) os << ", resp";
            os << ";\n";
            if (m.has_param) {
                const std::string fail_stmt = m.return_type.isVoid()
                    ? "{ return static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE); }"
                    : "{ return omnibinder::Result<" + ret_type
                        + ">(static_cast<int>(omnibinder::ErrorCode::ERR_SERIALIZE)); }";
                emitSerializeValue(m.param.type, m.param.name, "req", "    ", 0,
                                   fail_stmt, os);
            }
            if (m.return_type.isVoid()) {
                os << "    return runtime_.invokeOneWay(connectionKey(), 0x" << std::hex << iface_id << std::dec << "u, 0x" << std::hex << mid << std::dec << "u, 0x" << std::hex << idl_hash << std::dec << "u, req);\n";
            } else {
                os << "    int ret = runtime_.invoke(connectionKey(), 0x" << std::hex << iface_id << std::dec << "u, 0x" << std::hex << mid << std::dec << "u, 0x" << std::hex << idl_hash << std::dec << "u, req, resp, 0);\n";
                os << "    if (ret != 0) return omnibinder::Result<" << ret_type << ">(ret);\n";
                os << "    " << ret_type << " out;\n";
                emitDeserializeValue(m.return_type, "out", "resp", "    ", 0,
                                     "{ return omnibinder::Result<" + ret_type
                                         + ">(static_cast<int>(omnibinder::ErrorCode::ERR_DESERIALIZE)); }",
                                     os);
                os << "    return omnibinder::Result<" << ret_type << ">(0, out);\n";
            }
            os << "}\n\n";
        }

        for (size_t pi = 0; pi < svc.publishes.size(); ++pi) {
            const std::string& topic = svc.publishes[pi];
            const TopicDef* t = findTopic(topic);
            const bool keyed = t && t->key_type != TYPE_VOID;
            os << "void " << svc.name << "Proxy::Subscribe" << topic << "(const "
               << topic << "Callback& callback) {\n";
            os << "    if (!callback) return;\n";
            os << "    std::shared_ptr<std::map<std::string, std::map<uint64_t, uint64_t> > > seen(\n";
            os << "        new std::map<std::string, std::map<uint64_t, uint64_t> >());\n";
            os << "    runtime_.subscribeTopicKey(\n";
            os << "        omnibinder::TopicSubscriptionSelector::service(service_name_),\n";
            os << "        \"" << topic << "\", s_" << topic << "_topic_idl_hash,\n";
            os << "        [callback, seen](const omnibinder::TopicKeyedUpdate& update,\n";
            os << "                         const omnibinder::Buffer& data) {\n";
            os << "            " << topic << "Update out;\n";
            os << "            out.publisher_service = update.publisher_service;\n";
            os << "            out.instance_id = update.instance_id;\n";
            os << "            out.version = update.version;\n";
            os << "            out.reset = update.reset;\n";
            os << "            out.snapshot = update.snapshot;\n";
            os << "            out.snapshot_end = update.snapshot_end;\n";
            os << "            out.removed = update.removed;\n";
            if (keyed) {
                os << "            out." << t->key_name << " = static_cast<"
                   << cppPrimitiveTypeName(t->key_type) << ">(update.key);\n";
            }
            os << "            const std::string source_key = update.publisher_service\n";
            os << "                + std::string(1, '\\0') + update.instance_id;\n";
            os << "            if (update.reset) {\n";
            os << "                seen->erase(source_key);\n";
            os << "                callback(out);\n";
            os << "                return;\n";
            os << "            }\n";
            os << "            if (update.snapshot_end) {\n";
            os << "                callback(out);\n";
            os << "                return;\n";
            os << "            }\n";
            os << "            std::map<uint64_t, uint64_t>& source_seen = (*seen)[source_key];\n";
            os << "            std::map<uint64_t, uint64_t>::iterator it = source_seen.find(update.key);\n";
            os << "            if (it != source_seen.end() && update.version <= it->second) return;\n";
            os << "            if (update.removed) {\n";
            os << "                source_seen[update.key] = update.version;\n";
            os << "                callback(out);\n";
            os << "                return;\n";
            os << "            }\n";
            os << "            omnibinder::Buffer buf(data.data(), data.size());\n";
            os << "            if (!out.value.deserialize(buf)) return;\n";
            os << "            source_seen[update.key] = update.version;\n";
            os << "            callback(out);\n";
            os << "        }, nullptr);\n";
            os << "}\n\n";

            os << "void " << svc.name << "Proxy::Unsubscribe" << topic << "() {\n";
            os << "    runtime_.unsubscribeTopicKey(\n";
            os << "        omnibinder::TopicSubscriptionSelector::service(service_name_), \"" << topic << "\");\n";
            os << "}\n\n";
        }
    }

    os << "} // namespace " << pkg_ << "\n";
}

void CppCodeGen::genSerialize(const std::vector<FieldDef>& fields, const std::string& obj, std::ostream& os) {
    for (size_t i = 0; i < fields.size(); ++i) {
        const FieldDef& f = fields[i];
        std::string name = obj.empty() ? f.name : obj + "." + f.name;
        emitSerializeValue(f.type, name, "buf", "    ", 0, "return false;", os);
    }
}

void CppCodeGen::genDeserialize(const std::vector<FieldDef>& fields, const std::string& obj, std::ostream& os) {
    for (size_t i = 0; i < fields.size(); ++i) {
        const FieldDef& f = fields[i];
        std::string name = obj.empty() ? f.name : obj + "." + f.name;
        emitDeserializeValue(f.type, name, "buf", "    ", 0, "return false;", os);
    }
}

} // namespace omnic
