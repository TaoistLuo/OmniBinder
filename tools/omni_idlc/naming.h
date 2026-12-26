/**************************************************************************************************
 * @file        naming.h
 * @brief       生成代码命名规则公共辅助
 * @details     提供 C/C++ 生成标识符清洗与 C 枚举常量命名。语义校验器与代码生成器
 *              共用同一实现，避免命名规则分叉或校验层反向依赖生成器实现。
 *
 * @author      taoist.luo
 * @version     1.0.0
 * @date        2026-12-26
 *
 * Copyright (c) 2025 taoist.luo (https://github.com/TaoistLuo/OmniBinder)
 *
 * MIT License
 *************************************************************************************************/
#ifndef OMNIC_NAMING_H
#define OMNIC_NAMING_H

#include <cctype>
#include <string>

namespace omnic {

/* @brief 把名称转成合法的 C 标识符片段（非字母数字替换为下划线并转大写） */
inline std::string sanitizeIdentifierPrefix(const std::string& name) {
    std::string out = name;
    for (size_t i = 0; i < out.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(out[i]);
        out[i] = static_cast<char>(std::isalnum(c) ? std::toupper(c) : '_');
    }
    return out;
}

/* @brief 生成 C 枚举常量名：<PKG>_<ENUM>_<VALUE>（三段均大写） */
inline std::string cEnumConstantName(const std::string& pkg, const std::string& enum_name,
                                     const std::string& value_name) {
    return sanitizeIdentifierPrefix(pkg) + "_" +
           sanitizeIdentifierPrefix(enum_name) + "_" +
           sanitizeIdentifierPrefix(value_name);
}

} // namespace omnic

#endif // OMNIC_NAMING_H
