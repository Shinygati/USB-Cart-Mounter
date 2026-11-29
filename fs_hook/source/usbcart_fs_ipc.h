#pragma once
#include "usbcart_fs_backend.h"
#include <switch.h>

/* One dedicated cm:ucart session. Caller owns its lifetime and serializes operations.
 * Bind only after the service has registered, from a worker that cannot block FS
 * startup. Do not reuse Nintendo's service-manager or application sessions. */
typedef struct {
    Service service;
} UsbCartFsIpc;
Result usbcartFsIpcBind(UsbCartFsIpc *ipc, Handle session, UsbCartFsTransport *out);
