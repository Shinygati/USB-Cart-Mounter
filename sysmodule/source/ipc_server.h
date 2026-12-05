/*
 * Minimal single-threaded HIPC/CMIF server for libnx sysmodules (non-domain sessions only).
 */
#pragma once
#include <switch.h>

#define IPC_MAX_SESSIONS 15

typedef struct {
    u32 cmd_id;
    Handle session;           /* server-side session that received this request */
    const void *data;           /* raw input data (after CMIF header) */
    size_t data_size;
    /* map-alias buffers */
    void *in_bufs[4];  size_t in_buf_sizes[4];  u32 num_in_bufs;
    void *out_bufs[4]; size_t out_buf_sizes[4]; u32 num_out_bufs;
    u64 pid;
    bool has_pid;
} IpcRequest;

typedef struct {
    Result rc;
    u8 data[0x200];
    size_t data_size;
    Handle copy_handles[2];
    u32 num_copy_handles;
} IpcResponse;

typedef void (*IpcHandlerFn)(void *user, const IpcRequest *req, IpcResponse *resp);

typedef struct {
    Handle port;
    Handle sessions[IPC_MAX_SESSIONS];
    u32 num_sessions;
    IpcHandlerFn handler;
    void (*session_closed)(void *user, Handle session);
    void *user;
    SmServiceName name;
} IpcServer;

Result ipcServerInit(IpcServer *srv, const char *name, IpcHandlerFn handler, void *user);
void   ipcServerExit(IpcServer *srv);
/* Process one event (blocks up to timeout_ns). */
Result ipcServerProcess(IpcServer *srv, u64 timeout_ns);

static inline void ipcRespondData(IpcResponse *r, const void *src, size_t size) {
    if (size > sizeof(r->data)) size = sizeof(r->data);
    __builtin_memcpy(r->data, src, size);
    r->data_size = size;
}
