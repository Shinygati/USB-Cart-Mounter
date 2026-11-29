/* Runtime integration evidence, kept separate from the virtual-card data ABI.
 *
 * R3: the FS payload *serves* its report as "ucart:fs" (command 22, out map-alias buffer).
 * cm_usb polls it after boot and writes sd:/config/usbcart/fs_status.txt; no NRO or extra
 * sysmodule is needed. `stage` records how far the worker got, and each step keeps its
 * own result code, so a failure names the step that failed. */
#pragma once
#include <stdint.h>
#define USBCART_FS_PROBE_MAGIC UINT32_C(0x48534356) /* VCSH */
#define USBCART_FS_PROBE_VERSION 3u
#define USBCART_FS_PROBE_TRACE 1u
#define USBCART_FS_PROBE_VIRTUAL 2u /* R7: virtual card data while a USB Cart Mounter card is inserted in cm_usb */
#define USBCART_FS_SERVICE "ucart:fs"
#define USBCART_FS_GET_REPORT_COMMAND 22u
#define USBCART_FS_PROBE_COUNT 8u
enum {
    UsbCartProbe_Activate,
    UsbCartProbe_Deactivate,
    UsbCartProbe_IsInserted,
    UsbCartProbe_IsActivationValid,
    UsbCartProbe_Read,
    UsbCartProbe_GetStatus,
    UsbCartProbe_GetIdSet,
    UsbCartProbe_GetHeader,
};
enum {
    UsbCartStage_Boot         = 1u << 0, /* payload entry ran                     */
    UsbCartStage_ThreadMade   = 1u << 1, /* svcCreateThread + svcStartThread ok   */
    UsbCartStage_WorkerRuns   = 1u << 2, /* worker thread executed                */
    UsbCartStage_SmConnected  = 1u << 3, /* "sm:" + RegisterClient ok             */
    UsbCartStage_Registered   = 1u << 4, /* "ucart:fs" registered                   */
    UsbCartStage_Served       = 1u << 5, /* at least one request answered        */
};
typedef struct {
    uint32_t magic, version, mode, boot_count;   /* 0x00 */
    uint64_t code_base, tick;                    /* 0x10 */
    uint32_t thread_result, stage;               /* 0x20 */
    uint32_t sm_result, register_result;         /* 0x28 */
    uint32_t serve_result, requests;             /* 0x30 */
    uint32_t calls[USBCART_FS_PROBE_COUNT];          /* 0x38 */
    uint32_t results[USBCART_FS_PROBE_COUNT];        /* 0x58 */
    uint32_t status_sequence, status_valid;      /* 0x78 */
    uint8_t native_status[0x70];                 /* 0x80 */
    /* R7 virtual mode (zero in trace builds). */
    uint32_t bind_result;                        /* 0xF0 cm:ucart lookup: 0 = bound   */
    uint32_t virtual_generation;                 /* 0xF4 card served now, 0 = none  */
    uint32_t virtual_reads, virtual_errors;      /* 0xF8                            */
} UsbCartFsProbeReport;
#ifdef __cplusplus
static_assert(sizeof(UsbCartFsProbeReport) == 0x100, "FS probe report ABI");
#else
_Static_assert(sizeof(UsbCartFsProbeReport) == 0x100, "FS probe report ABI");
#endif

/* R5 wide trace (command 23): call counts for every game card API function in FS, the first
 * caller of each, and an ordered log of the main card events (reads with page/count). */
#define USBCART_FS_GET_TRACE_COMMAND 23u
#define USBCART_FS_TRACE_MAGIC UINT32_C(0x54534356) /* VCST */
#define USBCART_FS_WIDE_MAX 32u
#define USBCART_FS_LOG_MAX 2048u
typedef struct {
    uint32_t magic, wide_count, log_count, log_dropped;
    uint32_t wide_offset[USBCART_FS_WIDE_MAX];   /* FS text offset of each traced function */
    uint32_t wide_calls[USBCART_FS_WIDE_MAX];
    uint64_t wide_first_lr[USBCART_FS_WIDE_MAX]; /* absolute return address of the first call */
    /* log[i] = kind (UsbCartProbe_*) << 56 | count << 32 | page (Read) or result/value (others) */
    uint64_t log[USBCART_FS_LOG_MAX];
    /* R7: output of command 0x11 (fs+0x18f770, 0x600 bytes) from the real card, the last
     * GetStatus the hook returned (virtual or real) and the last virtual error. */
    uint32_t info11_valid, status_out_valid, last_virtual_error, reserved;
    uint8_t info11[0x600];
    uint8_t status_out[0x70];
} UsbCartFsTrace;

/* Log kinds beyond UsbCartProbe_* (0..7) and the wide range (8 + index, < 0x30). */
enum {
    UsbCartEvent_DeviceId     = 0x30, /* value = result                                  */
    UsbCartEvent_ImageHash    = 0x31,
    UsbCartEvent_Certificate  = 0x32,
    UsbCartEvent_Info11       = 0x33,
    UsbCartEvent_VirtualRead  = 0x34, /* count = pages, value = page                     */
    UsbCartEvent_VirtualError = 0x35, /* value = result                                  */
    UsbCartEvent_VirtualOn    = 0x36, /* value = generation (GetStatus answered virtual) */
    UsbCartEvent_VirtualOff   = 0x37, /* value = reason: 1 removed, 2 activate, 3 no card */
    /* R8 cartless; count = 1 when answered for the USB Cart Mounter card, 0 = real hardware */
    UsbCartEvent_Detect       = 0x38, /* FS registered its detection callback; value = low bits */
    UsbCartEvent_Activate     = 0x39,
    UsbCartEvent_Deactivate   = 0x3A,
    UsbCartEvent_Mode0        = 0x3B,
    UsbCartEvent_Secure       = 0x3C,
    UsbCartEvent_Mode4        = 0x3D,
    UsbCartEvent_Mode5        = 0x3E,
    UsbCartEvent_VirtualStatus= 0x3F,
    UsbCartEvent_IdSet        = 0x40,
    UsbCartEvent_Header       = 0x41,
    UsbCartEvent_ErrorInfo    = 0x42,
};
