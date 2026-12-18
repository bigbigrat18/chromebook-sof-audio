// SPDX-License-Identifier: BSD-3-Clause
//
// Portable fixed-width types for the SOF core. The core is shared by the
// Windows kernel driver and the Linux host-side unit tests, so it must not
// include any OS headers beyond what is selected here.

#pragma once

#if defined(_KERNEL_MODE)
#include <ntddk.h>
typedef unsigned __int8 uint8_t;
typedef unsigned __int16 uint16_t;
typedef unsigned __int32 uint32_t;
typedef unsigned __int64 uint64_t;
typedef __int8 int8_t;
typedef __int16 int16_t;
typedef __int32 int32_t;
typedef __int64 int64_t;
#ifndef _SIZE_T_DEFINED
typedef unsigned __int64 size_t;
#endif
#ifndef offsetof
#define offsetof(t, m) ((size_t)&(((t *)0)->m))
#endif
#define sof_memcpy(d, s, n) RtlCopyMemory((d), (s), (n))
#define sof_memset(d, v, n) RtlFillMemory((d), (n), (UCHAR)(v))
#else
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#define sof_memcpy(d, s, n) memcpy((d), (s), (n))
#define sof_memset(d, v, n) memset((d), (v), (n))
#endif

#if defined(_MSC_VER)
#define SOF_PACKED_BEGIN __pragma(pack(push, 1))
#define SOF_PACKED_END __pragma(pack(pop))
#define SOF_PACKED
#else
#define SOF_PACKED_BEGIN
#define SOF_PACKED_END
#define SOF_PACKED __attribute__((packed))
#endif

#define SOF_BIT(n) (1u << (n))

// Status codes used across the core (negative = error), mirrors errno-style.
enum sof_status {
    SOF_OK = 0,
    SOF_ERR_INVAL = -22,
    SOF_ERR_IO = -5,
    SOF_ERR_TIMEOUT = -110,
    SOF_ERR_NOMEM = -12,
    SOF_ERR_NODEV = -19,
    SOF_ERR_PROTO = -71,
};
