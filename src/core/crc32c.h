/**************************************************************************************************
 * @file        crc32c.h
 * @brief       CRC32C 校验实现（Castagnoli 多项式）
 * @details     用于 OmniBinder 协议帧完整性校验。算法使用标准 CRC-32C：
 *              reflected polynomial 0x82F63B78，初值 0xFFFFFFFF，结果异或 0xFFFFFFFF。
 *
 * @author      taoist.luo
 * @version     1.0.0
 * @date        2026-12-19
 *
 * Copyright (c) 2025 taoist.luo (https://github.com/TaoistLuo/OmniBinder)
 * MIT License
 *************************************************************************************************/
#ifndef OMNIBINDER_CORE_CRC32C_H
#define OMNIBINDER_CORE_CRC32C_H

#include <stddef.h>
#include <stdint.h>

namespace omnibinder {

/* @brief 计算 CRC-32C（Castagnoli）
 * @param[in] data 输入字节
 * @param[in] length 字节数
 * @return CRC32C 值
 * @note data 为空且 length 为 0 时返回空数据校验值 0 */
uint32_t crc32c(const uint8_t* data, size_t length);

} // namespace omnibinder

#endif // OMNIBINDER_CORE_CRC32C_H
