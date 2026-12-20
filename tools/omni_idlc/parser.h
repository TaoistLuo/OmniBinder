/**************************************************************************************************
 * @file        parser.h
 * @brief       IDL 语法分析器
 * @details     递归下降解析器，将 Lexer 产生的 Token 流解析为 AstFile 语法树。
 *              支持解析 package 声明、import 导入、struct/topic/service 定义，包括字段类型、
 *              方法签名（返回值 + 最多一个参数）和 publishes 话题列表。
 *              支持跨包类型引用（pkg.Type 语法）和递归解析被导入的文件。
 *
 * @author      taoist.luo
 * @version     1.1.0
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
#ifndef BINDERC_PARSER_H
#define BINDERC_PARSER_H

#include "ast.h"
#include "lexer.h"
#include <string>
#include <map>
#include <set>
#include <vector>

namespace omnic {

static const size_t IDLC_MAX_SOURCE_BYTES_PER_FILE = 16u * 1024u * 1024u;
static const size_t IDLC_MAX_TOTAL_SOURCE_BYTES = 64u * 1024u * 1024u;
static const size_t IDLC_MAX_IMPORT_FILES = 256u;
static const size_t IDLC_MAX_IMPORT_DEPTH = 64u;
static const size_t IDLC_MAX_TYPE_NESTING = 64u;

/**
 * @brief 跨文件共享的解析上下文
 */
struct ParseContext {
    /// 包名 → 合并后的逻辑 AST（包含该包全部已加载文件片段）
    std::map<std::string, AstFile> loaded_packages;

    /// 规范化文件路径 → 该文件解析出的原始片段 AST（用于文件级 import 诊断）
    std::map<std::string, AstFile> file_asts;

    /// 包名 → 按加载顺序记录的文件规范路径列表
    std::map<std::string, std::vector<std::string> > package_files;

    /// 包名 → 生成代码输出基名（由调用方/omni-idlc 主程序计算）
    std::map<std::string, std::string> package_output_basenames;

    /// 规范化路径 → 包名（防止重复加载同一文件）
    std::map<std::string, std::string> file_to_package;
    
    /// 正在处理中的文件集合（循环依赖检测）
    std::set<std::string> processing_files;
    
    /// 全局类型注册表：限定类型名（package.Type）→ 包名
    std::map<std::string, std::string> type_registry;
    
    /// 所有加载的文件路径（按加载顺序，用于 dep-file 和代码生成）
    std::vector<std::string> all_files;

    size_t total_source_bytes;
    size_t import_file_count;
    
    ParseContext()
        : total_source_bytes(0)
        , import_file_count(0) {}
};

class Parser {
public:
    /* @brief 带上下文的构造函数
     * @param[in,out] lexer 词法分析器
     * @param[in,out] ctx 解析上下文
     * @param[in] file_path 当前文件路径
     * @note 用于递归解析和外部传入上下文
     */
    Parser(Lexer& lexer, ParseContext& ctx, const std::string& file_path);
    Parser(Lexer& lexer, ParseContext& ctx, const std::string& file_path,
           size_t import_depth);
    
    /* @brief 无上下文的构造函数
     * @param[in,out] lexer 词法分析器
     * @note 向后兼容，内部创建默认上下文
     */
    Parser(Lexer& lexer);
    
    bool parse(AstFile& ast);
    bool hasError() const { return has_error_; }
    const std::string& errorMessage() const { return error_msg_; }

private:
    Token expect(TokenType type);
    void error(const std::string& msg);

    /* @brief 生成带行号列的当前 token 错误信息
     * @param[in] expected 期望/上下文描述；当前 token 为 TOK_ERROR 时改用 Lexer 原始信息
     */
    void errorAtCurrent(const std::string& expected);
    
    bool parsePackage(AstFile& ast);
    bool parseImport(AstFile& ast);
    bool parseStruct(AstFile& ast);
    bool parseEnum(AstFile& ast);
    bool parseUnion(AstFile& ast);
    bool parseTopic(AstFile& ast);
    bool parseService(AstFile& ast);
    bool parseField(FieldDef& field);
    bool parseMethod(MethodDef& method);
    bool parseEnumLiteral(int64_t& value);
    bool parseType(TypeRef& type, size_t nesting = 0);
    
    /* @brief 将文件中的所有类型注册到全局类型表
     * @param[in] ast 待注册的 AST
     */
    void registerTypes(const AstFile& ast);
    
    /* @brief 路径解析
     * @param[in] import_path import 路径
     * @return 解析后的路径
     * @note 相对路径基于 base_dir_，绝对路径直接使用
     */
    std::string resolvePath(const std::string& import_path);
    
    /* @brief 规范化路径
     * @param[in] path 原始路径
     * @return 规范化后的绝对路径
     * @note 消除 ../ ./ ，转为绝对路径
     */
    std::string normalizePath(const std::string& path);
    
    Lexer& lexer_;
    Token current_;
    bool has_error_;
    std::string error_msg_;
    
    ParseContext* ctx_;           // 共享上下文指针
    ParseContext default_ctx_;    // 默认上下文（无参构造时使用）
    std::string file_path_;      // 当前文件路径
    std::string base_dir_;       // 当前文件所在目录
    bool saw_import_;
    bool saw_declaration_;
    size_t import_depth_;
};

} // namespace omnic

#endif // BINDERC_PARSER_H
