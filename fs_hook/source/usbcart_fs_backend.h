/* Firmware-independent game-card backend. The firmware adapter supplies locking,
 * IPC connection management, native result translation and detection events.
 * All entry points on a backend must be serialized by that adapter. */
#pragma once
#include "../../common/usbcart_card_wire.h"

typedef uint32_t UsbCartFsResult;
enum {
    UsbCartFs_Ok = 0,
    UsbCartFs_InvalidArgument = (1u << 9) | 0x1cb,
    UsbCartFs_NoCard = (2u << 9) | 0x1cb,
    UsbCartFs_StaleCard = (3u << 9) | 0x1cb,
    UsbCartFs_InvalidCard = (4u << 9) | 0x1cb,
    UsbCartFs_EncryptedInfo = (5u << 9) | 0x1cb,
};

typedef struct {
    void *user;
    UsbCartFsResult (*get_info)(void *user, UsbCartCardInfo *out);
    UsbCartFsResult (*read)(void *user, const UsbCartCardReadRequest *request, void *out, size_t size);
    void (*changed)(void *user, uint32_t generation, int inserted);
} UsbCartFsTransport;

typedef struct {
    UsbCartFsTransport transport;
    UsbCartCardInfo info;
    int initialized;
} UsbCartFsBackend;

UsbCartFsResult usbcartFsBackendInit(UsbCartFsBackend *backend, const UsbCartFsTransport *transport);
UsbCartFsResult usbcartFsBackendRefresh(UsbCartFsBackend *backend);
/* Snapshot generation belongs to an opened virtual storage, not a global latest handle. */
UsbCartFsResult usbcartFsBackendOpen(UsbCartFsBackend *backend, uint32_t *generation);
UsbCartFsResult usbcartFsBackendRead(UsbCartFsBackend *backend, uint32_t generation, uint64_t offset, void *buffer,
                             size_t size);
UsbCartFsResult usbcartFsBackendReadPages(UsbCartFsBackend *backend, uint32_t generation, uint64_t page, uint64_t count,
                                  void *buffer, size_t capacity);
UsbCartFsResult usbcartFsBackendCardInfo(UsbCartFsBackend *backend, uint32_t generation, UsbCartCardInfo *out);
UsbCartFsResult usbcartFsBackendPlainInfo(UsbCartFsBackend *backend, uint32_t generation, void *out, size_t size);
