/*
 * Minimal single-threaded HIPC/CMIF server for libnx sysmodules.
 * Supports: request (type 4/6), close (type 2), control (type 5/7: QueryPointerBufferSize only).
 * Buffers: map-alias (type 0x5 send / 0x6 receive). Responses may carry copy handles.
 */
#include <string.h>
#include "ipc_server.h"

#define CMIF_IN_HEADER_MAGIC  0x49434653 /* "SFCI" */
#define CMIF_OUT_HEADER_MAGIC 0x4F434653 /* "SFCO" */

Result ipcServerInit(IpcServer *srv, const char *name, IpcHandlerFn handler, void *user) {
    memset(srv, 0, sizeof(*srv));
    srv->handler = handler;
    srv->user    = user;
    srv->name    = smEncodeName(name);
    return smRegisterService(&srv->port, srv->name, false, IPC_MAX_SESSIONS);
}

void ipcServerExit(IpcServer *srv) {
    for (u32 i = 0; i < srv->num_sessions; i++) svcCloseHandle(srv->sessions[i]);
    srv->num_sessions = 0;
    if (srv->port) {
        svcCloseHandle(srv->port);
        smUnregisterService(srv->name);
        srv->port = 0;
    }
}

static void removeSession(IpcServer *srv, u32 idx) {
    if (srv->session_closed) srv->session_closed(srv->user, srv->sessions[idx]);
    svcCloseHandle(srv->sessions[idx]);
    srv->sessions[idx] = srv->sessions[srv->num_sessions - 1];
    srv->num_sessions--;
}

/* Writes a reply into TLS. */
static void writeReply(const IpcResponse *resp) {
    void *tls = armGetTls();
    const u32 raw_words = (u32)((16 + sizeof(CmifOutHeader) + ((resp->data_size + 3) & ~3u) + 3) / 4) + 1;
    HipcRequest r = hipcMakeRequestInline(tls,
        .type             = CmifCommandType_Request,
        .num_data_words   = raw_words + 3,
        .num_copy_handles = resp->num_copy_handles,
    );
    for (u32 i = 0; i < resp->num_copy_handles; i++) r.copy_handles[i] = resp->copy_handles[i];

    /* Align data words to 16 bytes as CMIF expects. */
    u8 *raw = (u8 *)(((uintptr_t)r.data_words + 15) & ~(uintptr_t)15);
    CmifOutHeader *hdr = (CmifOutHeader *)raw;
    hdr->magic   = CMIF_OUT_HEADER_MAGIC;
    hdr->version = 0;
    hdr->result  = resp->rc;
    hdr->token   = 0;
    if (R_SUCCEEDED(resp->rc) && resp->data_size) memcpy(raw + sizeof(CmifOutHeader), resp->data, resp->data_size);
}

static void writeEmptyReply(Result rc) {
    IpcResponse resp = { .rc = rc };
    writeReply(&resp);
}

/* Returns false if the session should be closed. */
static bool handleMessage(IpcServer *srv, Handle session) {
    void *tls = armGetTls();
    HipcParsedRequest p = hipcParseRequest(tls);

    switch (p.meta.type) {
        case CmifCommandType_Close:
            return false;
        case CmifCommandType_Control:
        case CmifCommandType_ControlWithContext: {
            const u8 *raw = (const u8 *)(((uintptr_t)p.data.data_words + 15) & ~(uintptr_t)15);
            const CmifInHeader *hdr = (const CmifInHeader *)raw;
            IpcResponse resp = { .rc = 0 };
            if (hdr->command_id == 3) { /* QueryPointerBufferSize */
                u16 sz = 0;
                ipcRespondData(&resp, &sz, sizeof(sz));
            } else {
                resp.rc = MAKERESULT(Module_Libnx, LibnxError_IoError);
            }
            writeReply(&resp);
            return true;
        }
        case CmifCommandType_Request:
        case CmifCommandType_RequestWithContext: {
            const u8 *raw = (const u8 *)(((uintptr_t)p.data.data_words + 15) & ~(uintptr_t)15);
            const CmifInHeader *hdr = (const CmifInHeader *)raw;
            if (hdr->magic != CMIF_IN_HEADER_MAGIC) {
                writeEmptyReply(MAKERESULT(Module_Libnx, LibnxError_BadInput));
                return true;
            }

            IpcRequest req = {0};
            req.cmd_id    = hdr->command_id;
            req.session   = session;
            req.data      = raw + sizeof(CmifInHeader);
            req.data_size = p.meta.num_data_words * 4 > sizeof(CmifInHeader) + 16 ? p.meta.num_data_words * 4 - sizeof(CmifInHeader) - 16 : 0;
            req.has_pid   = p.meta.send_pid;
            req.pid       = p.pid;
            for (u32 i = 0; i < p.meta.num_send_buffers && i < 4; i++) {
                req.in_bufs[i]      = hipcGetBufferAddress(&p.data.send_buffers[i]);
                req.in_buf_sizes[i] = hipcGetBufferSize(&p.data.send_buffers[i]);
                req.num_in_bufs++;
            }
            for (u32 i = 0; i < p.meta.num_recv_buffers && i < 4; i++) {
                req.out_bufs[i]      = hipcGetBufferAddress(&p.data.recv_buffers[i]);
                req.out_buf_sizes[i] = hipcGetBufferSize(&p.data.recv_buffers[i]);
                req.num_out_bufs++;
            }
            /* Clients never pass handles to us; close any that were sent to avoid leaks. */
            for (u32 i = 0; i < p.meta.num_copy_handles; i++) svcCloseHandle(p.data.copy_handles[i]);

            IpcResponse resp = { .rc = 0 };
            srv->handler(srv->user, &req, &resp);
            writeReply(&resp);
            return true;
        }
        default:
            writeEmptyReply(MAKERESULT(Module_Libnx, LibnxError_BadInput));
            return true;
    }
}

Result ipcServerProcess(IpcServer *srv, u64 timeout_ns) {
    Handle handles[1 + IPC_MAX_SESSIONS];
    handles[0] = srv->port;
    for (u32 i = 0; i < srv->num_sessions; i++) handles[1 + i] = srv->sessions[i];

    s32 idx = -1;
    Result rc = svcReplyAndReceive(&idx, handles, 1 + srv->num_sessions, 0, timeout_ns);
    if (R_FAILED(rc)) {
        if (R_VALUE(rc) == KERNELRESULT(TimedOut)) return 0;
        if (R_VALUE(rc) == KERNELRESULT(ConnectionClosed) && idx > 0) {
            removeSession(srv, idx - 1);
            return 0;
        }
        return rc;
    }

    if (idx == 0) {
        Handle session;
        if (R_SUCCEEDED(svcAcceptSession(&session, srv->port))) {
            if (srv->num_sessions < IPC_MAX_SESSIONS) srv->sessions[srv->num_sessions++] = session;
            else svcCloseHandle(session);
        }
        return 0;
    }

    const u32 sidx = idx - 1;
    const Handle session = srv->sessions[sidx];
    if (!handleMessage(srv, session)) {
        removeSession(srv, sidx);
        return 0;
    }

    /* Send the reply (timeout 0, no handles to wait on). */
    s32 dummy;
    rc = svcReplyAndReceive(&dummy, NULL, 0, session, 0);
    if (R_FAILED(rc) && R_VALUE(rc) != KERNELRESULT(TimedOut)) {
        /* Client went away. */
        for (u32 i = 0; i < srv->num_sessions; i++) {
            if (srv->sessions[i] == session) { removeSession(srv, i); break; }
        }
    }
    return 0;
}
