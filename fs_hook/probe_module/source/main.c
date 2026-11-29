/* Small telemetry receiver. No USB ownership, tickets, mounting or FS interception. */
#include "ipc_server.h"
#include "usbcart_fs_probe.h"
#include <stdio.h>
#include <string.h>
#include <switch.h>
#include <sys/stat.h>

u32 __nx_applet_type = AppletType_None;
void __libnx_initheap(void) {
    static u8 heap[0x40000];
    extern void *fake_heap_start, *fake_heap_end;
    fake_heap_start = heap;
    fake_heap_end = heap + sizeof(heap);
}
void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc))
        diagAbortWithResult(rc);
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }
    rc = fsInitialize();
    if (R_FAILED(rc))
        diagAbortWithResult(rc);
    fsdevMountSdmc();
}
void __appExit(void) {
    fsdevUnmountAll();
    fsExit();
    smExit();
}
static UsbCartFsProbeReport report;

static void save_log(bool first, bool changed) {
    FILE *f = fopen("sdmc:/config/usbcart/fs_trace.log", "a");
    if (!f)
        return;
    if (first)
        fprintf(f, "FS payload connected: mode=%u base=%llx boot=%u\n", report.mode,
                (unsigned long long)report.code_base, report.boot_count);
    if (changed) {
        fprintf(f, "tick=%llu calls", (unsigned long long)report.tick);
        for (unsigned i = 0; i < USBCART_FS_PROBE_COUNT; i++)
            fprintf(f, " %llu/%08x", (unsigned long long)report.calls[i], report.results[i]);
        fprintf(f, "\nstatus[%u]", report.status_sequence);
        if (report.status_valid)
            for (unsigned i = 0; i < sizeof(report.native_status); i++)
                fprintf(f, "%s%02x", i % 16 ? " " : "\n", report.native_status[i]);
        fputc('\n', f);
    }
    fclose(f);
}
static void handle(void *user, const IpcRequest *req, IpcResponse *resp) {
    (void)user;
    if (req->cmd_id == USBCART_FS_REPORT_COMMAND) {
        if (req->num_in_bufs != 1 || req->in_buf_sizes[0] != sizeof(report)) {
            resp->rc = MAKERESULT(0x1cb, 1);
            return;
        }
        UsbCartFsProbeReport next;
        memcpy(&next, req->in_bufs[0], sizeof(next));
        if (next.magic != USBCART_FS_PROBE_MAGIC || next.version != USBCART_FS_PROBE_VERSION ||
            next.mode != USBCART_FS_PROBE_TRACE) {
            resp->rc = MAKERESULT(0x1cb, 1);
            return;
        }
        bool first = report.magic != USBCART_FS_PROBE_MAGIC;
        bool changed = first || memcmp(report.calls, next.calls, sizeof(next.calls)) ||
                       next.status_sequence != report.status_sequence;
        report = next;
        if (changed)
            save_log(first, true);
    } else if (req->cmd_id == USBCART_FS_GET_REPORT_COMMAND) {
        if (req->num_out_bufs != 1 || req->out_buf_sizes[0] < sizeof(report)) {
            resp->rc = MAKERESULT(0x1cb, 1);
            return;
        }
        memcpy(req->out_bufs[0], &report, sizeof(report));
    } else
        resp->rc = MAKERESULT(11, 221);
}
int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/usbcart", 0777);
    IpcServer server;
    Result rc = ipcServerInit(&server, USBCART_FS_PROBE_SERVICE, handle, NULL);
    if (R_FAILED(rc))
        diagAbortWithResult(rc);
    while (true) {
        rc = ipcServerProcess(&server, UINT64_MAX);
        if (R_FAILED(rc))
            svcSleepThread(10000000);
    }
}
