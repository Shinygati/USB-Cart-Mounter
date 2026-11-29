#include "usbcart_fs_probe.h"
#include <stdio.h>
#include <string.h>
#include <switch.h>
#include <sys/stat.h>

static const char *names[USBCART_FS_PROBE_COUNT] = {"Activate", "Deactivate", "IsInserted", "ActivationValid",
                                                "Read",     "GetStatus",  "GetIdSet",   "GetHeader"};
static Result get_report(UsbCartFsProbeReport *out) {
    Service service;
    Result rc = smGetService(&service, USBCART_FS_PROBE_SERVICE);
    if (R_FAILED(rc))
        return rc;
    rc = serviceDispatch(&service, USBCART_FS_GET_REPORT_COMMAND,
                         .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                         .buffers = {{out, sizeof(*out)}});
    serviceClose(&service);
    return rc;
}
static void print_report(FILE *out, const UsbCartFsProbeReport *r, Result rc, Result fs_rc, bool inserted) {
    fprintf(out, "USB Cart Mounter FS integration probe\n\n");
    fprintf(out, "Trace only: does not virtually insert or launch a game.\n");
    fprintf(out, "Probe service: 0x%08x; native FS query: 0x%08x\n", rc, fs_rc);
    fprintf(out, "Native card inserted: %s\n", R_SUCCEEDED(fs_rc) ? (inserted ? "yes" : "no") : "unknown");
    if (R_FAILED(rc) || r->magic != USBCART_FS_PROBE_MAGIC) {
        fprintf(out, "No FS payload report. Check the test boot entry and probe module.\n");
        return;
    }
    u64 now = armGetSystemTick();
    double age = now >= r->tick ? armTicksToNs(now - r->tick) / 1e9 : 0;
    fprintf(out, "Payload mode: %u; last report %.1f seconds ago\n", r->mode, age);
    fprintf(out, "Payload base: 0x%llx; worker result: 0x%08x\n", (unsigned long long)r->code_base,
            r->worker_result);
    for (unsigned i = 0; i < USBCART_FS_PROBE_COUNT; i++)
        fprintf(out, "%-16s %10llu  last 0x%08x\n", names[i], (unsigned long long)r->calls[i], r->results[i]);
    fprintf(out, "Native status snapshot: %s, sequence %u\n", r->status_valid ? "present" : "not captured",
            r->status_sequence);
    if (r->status_valid)
        for (unsigned i = 0; i < sizeof(r->native_status); i++) {
            if (!(i % 16))
                fprintf(out, "%02x: ", i);
            fprintf(out, "%02x%s", r->native_status[i], i % 16 == 15 ? "\n" : " ");
        }
}
int main(void) {
    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    FsDeviceOperator device;
    Result device_rc = fsOpenDeviceOperator(&device);
    UsbCartFsProbeReport report = {0};
    Result report_rc = 0, fs_rc = device_rc;
    bool inserted = false;
    u64 last = 0;
    const char *saved = "";
    while (appletMainLoop()) {
        padUpdate(&pad);
        u64 keys = padGetButtonsDown(&pad);
        if (keys & HidNpadButton_Plus)
            break;
        u64 now = armGetSystemTick();
        if (!last || armTicksToNs(now - last) > 2000000000ULL || (keys & HidNpadButton_A)) {
            last = now;
            memset(&report, 0, sizeof(report));
            report_rc = get_report(&report);
            fs_rc =
                R_SUCCEEDED(device_rc) ? fsDeviceOperatorIsGameCardInserted(&device, &inserted) : device_rc;
            if (keys & HidNpadButton_A) {
                mkdir("sdmc:/config", 0777);
                mkdir("sdmc:/config/usbcart", 0777);
                FILE *f = fopen("sdmc:/config/usbcart/fs_probe.txt", "w");
                if (f) {
                    print_report(f, &report, report_rc, fs_rc, inserted);
                    fclose(f);
                    saved = "Saved sd:/config/usbcart/fs_probe.txt";
                } else
                    saved = "Could not save report to SD";
            }
            consoleClear();
            print_report(stdout, &report, report_rc, fs_rc, inserted);
            printf("\nA: save report   +: exit\n%s\n", saved);
        }
        consoleUpdate(NULL);
    }
    if (R_SUCCEEDED(device_rc))
        fsDeviceOperatorClose(&device);
    consoleExit(NULL);
    return 0;
}
