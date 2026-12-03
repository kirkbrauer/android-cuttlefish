/*
 * glibc-style <endian.h> for building wmediumd on macOS, which has no
 * <endian.h> (newer SDKs have the same macros in <sys/endian.h>, older ones
 * only in <libkern/OSByteOrder.h>).
 *
 * Only used on macOS; on Linux the C library's <endian.h> is used.
 */
#ifndef WMEDIUMD_DARWIN_ENDIAN_H
#define WMEDIUMD_DARWIN_ENDIAN_H

#include <libkern/OSByteOrder.h>
#include <machine/endian.h>

#ifndef __LITTLE_ENDIAN
#define __LITTLE_ENDIAN LITTLE_ENDIAN
#endif
#ifndef __BIG_ENDIAN
#define __BIG_ENDIAN BIG_ENDIAN
#endif
#ifndef __BYTE_ORDER
#define __BYTE_ORDER BYTE_ORDER
#endif

#ifndef htole16
#define htole16(x) OSSwapHostToLittleInt16(x)
#define htole32(x) OSSwapHostToLittleInt32(x)
#define htole64(x) OSSwapHostToLittleInt64(x)
#define le16toh(x) OSSwapLittleToHostInt16(x)
#define le32toh(x) OSSwapLittleToHostInt32(x)
#define le64toh(x) OSSwapLittleToHostInt64(x)
#define htobe16(x) OSSwapHostToBigInt16(x)
#define htobe32(x) OSSwapHostToBigInt32(x)
#define htobe64(x) OSSwapHostToBigInt64(x)
#define be16toh(x) OSSwapBigToHostInt16(x)
#define be32toh(x) OSSwapBigToHostInt32(x)
#define be64toh(x) OSSwapBigToHostInt64(x)
#endif

#endif /* WMEDIUMD_DARWIN_ENDIAN_H */
