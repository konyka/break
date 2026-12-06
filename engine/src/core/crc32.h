#pragma once
/* CRC-32 (IEEE 802.3, reflected polynomial 0xEDB88320, init and final XOR
 * 0xFFFFFFFF), the checksum zlib and PNG use. It detects accidental
 * corruption; it is not a security check.
 *
 * crc32_update continues a running checksum: start from 0 and feed chunks in
 * order; crc32_update(crc32_update(0, a, n), b, m) equals the checksum of a
 * followed by b. data may be NULL only when size is 0. */
#include <core/types.h>

u32 crc32_update(u32 crc, const void *data, usize size);
u32 crc32_compute(const void *data, usize size);
