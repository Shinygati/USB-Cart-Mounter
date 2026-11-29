#include "usbcart_fs_ipc.h"
#include "../../common/usbcart_ipc.h"
#include <string.h>

static UsbCartFsResult info(void *user, UsbCartCardInfo *out) {
    UsbCartFsIpc *ipc = user;
    /* FS may be handling another HIPC request on this thread. Preserve its
     * command buffer; never overwrite the thread's runtime TLS area at +0x100. */
    uint8_t saved[0x100];
    memcpy(saved, armGetTls(), sizeof(saved));
    Result rc = serviceDispatch(&ipc->service, UsbCartCmd_GetCardInfo,
                                .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                .buffers = {{out, sizeof(*out)}});
    memcpy(armGetTls(), saved, sizeof(saved));
    return rc;
}

static UsbCartFsResult read_card(void *user, const UsbCartCardReadRequest *request, void *out, size_t size) {
    UsbCartFsIpc *ipc = user;
    uint8_t saved[0x100];
    memcpy(saved, armGetTls(), sizeof(saved));
    Result rc = serviceDispatchIn(&ipc->service, UsbCartCmd_ReadCard, *request,
                                  .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                                  .buffers = {{out, size}});
    memcpy(armGetTls(), saved, sizeof(saved));
    return rc;
}

Result usbcartFsIpcBind(UsbCartFsIpc *ipc, Handle session, UsbCartFsTransport *out) {
    if (!ipc || !out || session == INVALID_HANDLE)
        return UsbCartFs_InvalidArgument;
    /* serviceCreate performs IPC immediately and would overwrite the caller's
     * command buffer before info()/read_card() have saved it. This endpoint uses
     * map-alias buffers exclusively, so no pointer-buffer query is required. */
    ipc->service = (Service){ .session = session, .own_handle = 0 };
    *out = (UsbCartFsTransport){.user = ipc, .get_info = info, .read = read_card};
    return 0;
}
