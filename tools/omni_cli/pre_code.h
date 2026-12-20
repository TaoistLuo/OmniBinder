/**************************************************************************************************
 * @file        pre_code.h
 * @brief       omni-cli pre-code 命令辅助：调用命令拼接与参数模板生成
 * @details     根据运行时解析到的目标实例和 IDL 类型定义，生成一条可直接复制执行的
 *              omni-cli call 命令；参数模板递归填充结构体与数组默认值。
 *
 * @author      taoist.luo
 * @version     1.0.0
 * @date        2026-12-20
 *
 * Copyright (c) 2025 taoist.luo (https://github.com/TaoistLuo/OmniBinder)
 * MIT License
 *************************************************************************************************/
#ifndef OMNIBINDER_TOOLS_OMNI_CLI_PRE_CODE_H
#define OMNIBINDER_TOOLS_OMNI_CLI_PRE_CODE_H

#include "ast.h"
#include "parser.h"

#include <stdint.h>
#include <string>

namespace omni_cli {

/* @brief pre-code 生成的调用命令描述 */
struct PreCodeInvocation {
    std::string program;
    std::string host;
    uint16_t    port;
    std::string idl_path;
    std::string instance_id;
    std::string service_name;
    std::string method_name;
    bool        has_param;
    std::string param_arg;

    PreCodeInvocation() : port(9900), has_param(false) {}
};

/* @brief 按 IDL 类型名生成方法参数模板
 * @param[in]  ctx       解析上下文（含全部已加载包）
 * @param[in]  package   当前包名（用于解析未限定类型）
 * @param[in]  type_name 方法参数类型名（如 ControlCommand、common::StatusResponse、std::vector<int32_t>）
 * @param[out] arg_out   生成的命令行参数文本（标量为裸值，结构体/数组为紧凑 JSON）
 * @param[out] error     失败原因
 * @return true 成功；false 类型未知、含当前 JSON 模式不支持的 bytes 等 */
bool buildMethodParamTemplateByName(const omnic::ParseContext& ctx,
                                    const std::string& package,
                                    const std::string& type_name,
                                    std::string& arg_out,
                                    std::string& error);

/* @brief 按已解析的 TypeRef 生成方法参数模板
 * @param[in]  ctx     解析上下文
 * @param[in]  package 当前包名
 * @param[in]  type    参数类型引用
 * @param[out] arg_out 参数文本（标量裸值 / 结构体与数组紧凑 JSON）
 * @param[out] error   失败原因
 * @return true 成功 */
bool buildMethodParamTemplate(const omnic::ParseContext& ctx,
                              const std::string& package,
                              const omnic::TypeRef& type,
                              std::string& arg_out,
                              std::string& error);

/* @brief 按 POSIX shell 规则转义单个命令行参数
 * @param[in] value 待转义文本
 * @return 可直接拼接到命令行中的文本（必要时加单引号） */
std::string shellQuoteArgument(const std::string& value);

/* @brief 拼接完整的 omni-cli call 命令
 * @param[in] inv 调用描述
 * @return 单行可复制执行命令（Options 在 call 之前，显式 instance-id） */
std::string formatPreCodeCommand(const PreCodeInvocation& inv);

} // namespace omni_cli

#endif // OMNIBINDER_TOOLS_OMNI_CLI_PRE_CODE_H
