/*
 * Minimal <linux/types.h> for building wmediumd on macOS.
 *
 * The Linux UAPI headers wmediumd uses (netlink.h, genetlink.h, nl80211.h,
 * virtio_*.h, and its own vendored um_timetravel.h) only need the fixed-width
 * kernel integer typedefs below. The real UAPI header drags in <asm/types.h>
 * and <linux/posix_types.h>, which have no macOS equivalent.
 *
 * Only used on macOS; on Linux the system's UAPI headers are used.
 */
#ifndef _LINUX_TYPES_H
#define _LINUX_TYPES_H

#include <stdint.h>

typedef int8_t __s8;
typedef uint8_t __u8;
typedef int16_t __s16;
typedef uint16_t __u16;
typedef int32_t __s32;
typedef uint32_t __u32;
typedef int64_t __s64;
typedef uint64_t __u64;

/* sparse annotations, meaningless to the compiler */
#ifndef __bitwise
#define __bitwise
#endif
#ifndef __bitwise__
#define __bitwise__
#endif

typedef __u16 __bitwise __le16;
typedef __u16 __bitwise __be16;
typedef __u32 __bitwise __le32;
typedef __u32 __bitwise __be32;
typedef __u64 __bitwise __le64;
typedef __u64 __bitwise __be64;

typedef __u16 __bitwise __sum16;
typedef __u32 __bitwise __wsum;

#define __aligned_u64 __u64 __attribute__((aligned(8)))
#define __aligned_be64 __be64 __attribute__((aligned(8)))
#define __aligned_le64 __le64 __attribute__((aligned(8)))

typedef unsigned __bitwise __poll_t;

#endif /* _LINUX_TYPES_H */
