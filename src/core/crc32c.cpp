#include "core/crc32c.h"

namespace omnibinder {

namespace {

struct Crc32cTable {
    uint32_t entries[256];

    Crc32cTable() {
        const uint32_t poly = 0x82F63B78u; // CRC-32C reflected polynomial
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t crc = i;
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc & 1u) ? ((crc >> 1) ^ poly) : (crc >> 1);
            }
            entries[i] = crc;
        }
    }
};

const Crc32cTable& crc32cTable() {
    static const Crc32cTable table;
    return table;
}

} // namespace

uint32_t crc32c(const uint8_t* data, size_t length) {
    const uint32_t* table = crc32cTable().entries;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < length; ++i) {
        crc = table[(crc ^ data[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

} // namespace omnibinder
