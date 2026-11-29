/*
 * USB Cart Mounter: FS payload status, no NRO needed.
 *
 * The patched FS registers "ucart:fs" and answers command 22 with a UsbCartFsProbeReport. After boot,
 * this thread asks for it and writes sd:/config/usbcart/fs_status.txt (the overlay's details page shows
 * its first line). It keeps polling so the call counters stay current in trace builds, and only
 * rewrites the file when something changed.
 *
 * Runs on its own thread: the SD writes go through FS, but never while FS waits on cm_usb.
 */
#include "usbcart_fs_probe.h"

#define USBCART_FS_STATUS_PATH "sdmc:/config/usbcart/fs_status.txt"

static Thread g_usbcart_fs_status_thread;

static void usbcartFsStatusWrite(const char *text) {
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/usbcart", 0777);
    FILE *f = fopen(USBCART_FS_STATUS_PATH ".tmp", "w");
    if (!f) return;
    /* Which cm_usb wrote this: rules out an old build on the SD card. */
    fputs(text, f);
    fprintf(f, "\n(cm_usb USB Cart Mounter build " __DATE__ " " __TIME__ ", status format 10)\n");
    fclose(f);
    remove(USBCART_FS_STATUS_PATH);
    rename(USBCART_FS_STATUS_PATH ".tmp", USBCART_FS_STATUS_PATH);
}

static Result usbcartFsGetReport(UsbCartFsProbeReport *out) {
    /* Atmosphère sm extension 65100 (AtmosphereHasService) over TIPC, as the overlay does:
       not every libnx version has the smAtmosphereHasService() wrapper. */
    const SmServiceName name = smEncodeName(USBCART_FS_SERVICE);
    u8 has = 0;
    Result rc = tipcDispatchInOut(smGetServiceSessionTipc(), 65100, name, has);
    if (R_FAILED(rc)) return rc;
    if (!has) return MAKERESULT(Module_Libnx, LibnxError_NotFound);
    Service s;
    rc = smGetService(&s, USBCART_FS_SERVICE);
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatch(&s, USBCART_FS_GET_REPORT_COMMAND,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers      = { { out, sizeof(*out) } },
    );
    serviceClose(&s);
    return rc;
}

static size_t usbcartFsFormat(char *buf, size_t size, const UsbCartFsProbeReport *r) {
    static const char *names[USBCART_FS_PROBE_COUNT] = { "Activate", "Deactivate", "IsInserted", "ActivationValid",
                                                     "Read", "GetStatus", "GetIdSet", "GetHeader" };
    static const struct { u32 bit; const char *name; } stages[] = {
        { UsbCartStage_Boot, "payload entry ran" },      { UsbCartStage_ThreadMade, "worker thread created" },
        { UsbCartStage_WorkerRuns, "worker thread running" }, { UsbCartStage_SmConnected, "connected to sm" },
        { UsbCartStage_Registered, "ucart:fs registered" },  { UsbCartStage_Served, "answered cm_usb" },
    };
    size_t n = 0;
#define OUT(...) do { int w = snprintf(buf + n, n < size ? size - n : 0, __VA_ARGS__); if (w > 0) n += (size_t)w; } while (0)
    if (r->mode == USBCART_FS_PROBE_VIRTUAL) {
        /* First line is what the overlay shows. */
        if (r->bind_result != 0)          OUT("FS payload: virtual build, waiting for cm:ucart (0x%x)\n\n", r->bind_result);
        else if (r->virtual_generation)   OUT("FS payload: serving the USB card (generation %u)\n\n", r->virtual_generation);
        else                              OUT("FS payload: ready (no USB Cart Mounter card inserted)\n\n");
    } else {
        OUT("FS payload: running (mode %u, report v%u)\n\n", r->mode, r->version);
    }
    for (size_t i = 0; i < sizeof(stages) / sizeof(stages[0]); i++) {
        OUT("  [%s] %s\n", (r->stage & stages[i].bit) ? "x" : " ", stages[i].name);
    }
    OUT("\nthread 0x%x  sm 0x%x  register 0x%x  serve 0x%x  requests %u  boots %u\n",
        r->thread_result, r->sm_result, r->register_result, r->serve_result, r->requests, r->boot_count);
    OUT("payload base 0x%llx\n\nGame card driver calls (trace builds only):\n", (unsigned long long)r->code_base);
    for (u32 i = 0; i < USBCART_FS_PROBE_COUNT; i++) OUT("  %-16s %8u  last 0x%08x\n", names[i], r->calls[i], r->results[i]);
    if (r->mode == USBCART_FS_PROBE_VIRTUAL)
        OUT("\nVirtual card: cm:ucart 0x%x  generation %u  virtual reads %u  errors %u\n",
            r->bind_result, r->virtual_generation, r->virtual_reads, r->virtual_errors);
    OUT("Native status snapshot: %s (sequence %u)\n", r->status_valid ? "captured" : "none", r->status_sequence);
    if (r->status_valid) {
        for (u32 i = 0; i < sizeof(r->native_status); i++) OUT("%s%02x", (i % 16) ? " " : "\n  ", r->native_status[i]);
        OUT("\n");
    }
#undef OUT
    return n < size ? n : size - 1;
}

/* ------------------------------------------------------------------ */
/* Direct look into FS's memory, for when ucart:fs never appears         */
/* ------------------------------------------------------------------ */
/* Runs once per boot when ucart:fs is missing after ~10 s (debug phase; to be gated again). It
 * briefly attaches to FS as a debugger (force_debug in cm_usb.json, like Atmosphère's dmnt;
 * force_debug_prod can only attach to processes that haven't started), which pauses FS
 * for a few kernel calls. It never touches the SD card or any service while attached. */
#define USBCART_FS_INSPECT_FLAG "sdmc:/config/usbcart/fs_inspect"
#define USBCART_FS_PROGRAM_ID   0x0100000000000000ULL
#define USBCART_PAYLOAD_ENTRY_WORD 0xD10443FFu   /* "sub sp, sp, #0x110": first payload instruction */
#define USBCART_PAYLOAD_ENTRY_ONLY 0x14004000u   /* "b +0x10000": entry-only test build             */
#define USBCART_INSPECT_TAIL    0x20000u

typedef struct {
    Result pid_rc, attach_rc, query_rc, read_rc;
    u64 pid, code_base, code_size, rw_base, rw_size;
    u32 first_word;
    bool found;
    UsbCartFsProbeReport report;
    u32 region_count;
    struct { u64 addr, size; u32 type, perm; } regions[48];   /* module regions, for diagnosis */
    u32 tail_pages, tail_ok;                                  /* last pages before module end */
    Result tail_rc[16];
} UsbCartFsInspection;

static void usbcartFsInspect(UsbCartFsInspection *out) {
    static u8 tail[USBCART_INSPECT_TAIL];
    memset(out, 0, sizeof(*out));
    /* pm doesn't know FS (FS starts before pm), so find it ourselves: attach to each initial
     * process in turn and keep the one whose CreateProcess event names FS's program id. Each
     * other process is paused only for one attach + one GetDebugEvent. */
    u64 min_pid = 0, max_pid = 0;
    out->pid_rc = svcGetSystemInfo(&min_pid, SystemInfoType_InitialProcessIdRange, INVALID_HANDLE, InitialProcessIdRangeInfo_Minimum);
    if (R_SUCCEEDED(out->pid_rc))
        out->pid_rc = svcGetSystemInfo(&max_pid, SystemInfoType_InitialProcessIdRange, INVALID_HANDLE, InitialProcessIdRangeInfo_Maximum);
    if (R_FAILED(out->pid_rc)) return;

    Handle dbg = INVALID_HANDLE;
    out->attach_rc = MAKERESULT(Module_Libnx, LibnxError_NotFound);
    for (u64 pid = min_pid; pid <= max_pid && dbg == INVALID_HANDLE; pid++) {
        Handle h = INVALID_HANDLE;
        Result rc = svcDebugActiveProcess(&h, pid);
        if (R_FAILED(rc)) { out->attach_rc = rc; continue; }
        DebugEventInfo ev;
        memset(&ev, 0, sizeof(ev));
        rc = svcGetDebugEvent(&ev, h);
        if (R_SUCCEEDED(rc) && ev.type == DebugEventType_CreateProcess && ev.info.create_process.program_id == USBCART_FS_PROGRAM_ID) {
            dbg = h;
            out->pid = pid;
            out->attach_rc = 0;
        } else {
            svcCloseHandle(h);
        }
    }
    if (dbg == INVALID_HANDLE) return;

    /* FS is paused from here until svcCloseHandle: kernel calls only. */
    /* 1. FS's code: the first R-X code region. */
    u64 addr = 0;
    for (u32 i = 0; i < 0x2000 && out->code_base == 0; i++) {
        MemoryInfo mi;
        u32 page_info = 0;
        out->query_rc = svcQueryDebugProcessMemory(&mi, &page_info, dbg, addr);
        if (R_FAILED(out->query_rc)) break;
        if ((mi.type & 0xFF) == MemType_CodeStatic && mi.perm == Perm_Rx) { out->code_base = mi.addr; out->code_size = mi.size; }
        const u64 next = mi.addr + mi.size;
        if (next <= addr) break;
        addr = next;
    }
    /* 2. Walk the module's contiguous mappings from there (code, rodata, relro, data, BSS
     *    pieces of any type) up to the first unmapped page: that is the module end, and the
     *    payload's state is the last thing before it. */
    if (out->code_base) {
        addr = out->code_base;
        for (u32 i = 0; i < 256; i++) {
            MemoryInfo mi;
            u32 page_info = 0;
            out->query_rc = svcQueryDebugProcessMemory(&mi, &page_info, dbg, addr);
            if (R_FAILED(out->query_rc) || (mi.type & 0xFF) == MemType_Unmapped) break;
            if (out->region_count < 48) {
                out->regions[out->region_count].addr = mi.addr;
                out->regions[out->region_count].size = mi.size;
                out->regions[out->region_count].type = mi.type & 0xFF;
                out->regions[out->region_count].perm = mi.perm;
                out->region_count++;
            }
            if (out->rw_base == 0 && mi.perm == Perm_Rw) out->rw_base = mi.addr;
            addr = mi.addr + mi.size;
        }
        if (out->rw_base) out->rw_size = addr - out->rw_base;   /* first RW page .. module end */
        out->read_rc = svcReadDebugProcessMemory(&out->first_word, dbg, out->code_base, sizeof(out->first_word));
    }
    /* Read the last 16 pages one at a time: FS turns some of its BSS into stack guard pages
     * (no permissions), and a read that touches one fails as a whole (0xD401). */
    if (out->rw_base && R_SUCCEEDED(out->read_rc)) {
        const u64 end = out->rw_base + out->rw_size;
        out->tail_pages = 16;
        for (u32 p = 0; p < out->tail_pages; p++) {
            const u64 page = end - (u64)(out->tail_pages - p) * 0x1000;
            out->tail_rc[p] = svcReadDebugProcessMemory(tail + p * 0x1000, dbg, page, 0x1000);
            if (R_FAILED(out->tail_rc[p])) { memset(tail + p * 0x1000, 0, 0x1000); continue; }
            out->tail_ok++;
        }
        for (u64 off = 0; !out->found && off + sizeof(UsbCartFsProbeReport) <= (u64)out->tail_pages * 0x1000; off += 8) {
            const UsbCartFsProbeReport *r = (const UsbCartFsProbeReport *)(tail + off);
            if (r->magic == USBCART_FS_PROBE_MAGIC && r->version == USBCART_FS_PROBE_VERSION && r->code_base == out->code_base) {
                out->report = *r;
                out->found = true;
            }
        }
    }
    svcCloseHandle(dbg);                       /* detach: FS resumes */
}

static void usbcartFsInspectWrite(char *text, size_t size, Result service_rc) {
    UsbCartFsInspection in;
    usbcartFsInspect(&in);
    size_t n = 0;
#define OUT(...) do { int w = snprintf(text + n, n < size ? size - n : 0, __VA_ARGS__); if (w > 0) n += (size_t)w; } while (0)
    OUT("FS payload: ucart:fs missing (0x%x), read FS memory directly\n\n", service_rc);
    OUT("FS process id %llu (initial range 0x%x), debugger attach 0x%x, memory query 0x%x, read 0x%x\n",
        (unsigned long long)in.pid, in.pid_rc, in.attach_rc, in.query_rc, in.read_rc);
    OUT("FS code 0x%llx (+0x%llx), first RW 0x%llx .. module end (+0x%llx)\n", (unsigned long long)in.code_base,
        (unsigned long long)in.code_size, (unsigned long long)in.rw_base, (unsigned long long)in.rw_size);
    for (u32 i = 0; i < in.region_count; i++)
        OUT("  region base+0x%08llx +0x%08llx type 0x%02x perm %u\n", (unsigned long long)(in.regions[i].addr - in.code_base),
            (unsigned long long)in.regions[i].size, in.regions[i].type, in.regions[i].perm);
    const char *what = in.first_word == USBCART_PAYLOAD_ENTRY_WORD ? "USB Cart Mounter payload entry: this boot runs the USB Cart Mounter FS KIP"
                     : in.first_word == USBCART_PAYLOAD_ENTRY_ONLY ? "USB Cart Mounter entry-only build"
                     : "not a USB Cart Mounter payload: this boot runs a different FS";
    OUT("First instruction 0x%08x: %s\n", in.first_word, what);
    OUT("Last %u pages before module end: %u readable:", in.tail_pages, in.tail_ok);
    for (u32 p = 0; p < in.tail_pages; p++) OUT(" %s", R_SUCCEEDED(in.tail_rc[p]) ? "ok" : "--");
    OUT("\n");
    if (!in.found) {
        OUT("\nPayload status record: not found in FS memory.\n");
    } else {
        OUT("\nPayload status record found in FS memory:\n\n");
        n += usbcartFsFormat(text + n, n < size ? size - n : 0, &in.report);
    }
#undef OUT
    usbcartFsStatusWrite(text);
    logLine("usbcart: FS inspection: attach 0x%x, word 0x%08x, record %s", in.attach_rc, in.first_word, in.found ? "found" : "missing");
}

/* R5: the trace (command 23) goes to its own file, rewritten only when counts change. */
#define USBCART_FS_TRACE_PATH "sdmc:/config/usbcart/fs_trace.txt"
#define USBCART_FS_PREFIX     0x10000u   /* payload prefix in front of FS's original text */

static Result usbcartFsGetTrace(UsbCartFsTrace *out) {
    Service s;
    Result rc = smGetService(&s, USBCART_FS_SERVICE);
    if (R_FAILED(rc)) return rc;
    rc = serviceDispatch(&s, USBCART_FS_GET_TRACE_COMMAND,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers      = { { out, sizeof(*out) } },
    );
    serviceClose(&s);
    return rc;
}

static void usbcartFsWriteTrace(const UsbCartFsTrace *t, const UsbCartFsProbeReport *r) {
    static const char *kinds[USBCART_FS_PROBE_COUNT] = { "Activate", "Deactivate", "IsInserted", "ActivationValid",
                                                     "Read", "GetStatus", "GetIdSet", "GetHeader" };
    FILE *f = fopen(USBCART_FS_TRACE_PATH ".tmp", "w");
    if (!f) return;
    const u64 fs_text = r->code_base + USBCART_FS_PREFIX;   /* offsets below match the FS disassembly */
    fprintf(f, "USB Cart Mounter FS wide trace: %u game card API functions, %u logged events (%u dropped)\n\n",
            t->wide_count, t->log_count, t->log_dropped);
    fprintf(f, "Hooked with arguments (see fs_status.txt for counts):\n"
               "  fs+0x18f2b0 Activate, 0x18f2e0 Deactivate, 0x18f340 Read, 0x18f400 GetStatus,\n"
               "  0x18f440 IsInserted, 0x18f470 ActivationValid, 0x18f650 GetIdSet?, 0x18f730 GetHeader?,\n"
               "  0x18f4d0 DeviceId, 0x18f5d0 ImageHash, 0x18f510 Certificate, 0x18f770 Cmd0x11\n\n");
    fprintf(f, "Other API functions (calls, first caller):\n");
    for (u32 i = 0; i < t->wide_count && i < USBCART_FS_WIDE_MAX; i++) {
        const u64 lr = t->wide_first_lr[i];
        if (t->wide_calls[i] == 0) { fprintf(f, "  fs+0x%06x %8u\n", t->wide_offset[i], 0u); continue; }
        if (lr >= fs_text && lr < fs_text + 0x2000000) fprintf(f, "  fs+0x%06x %8u  from fs+0x%06llx\n", t->wide_offset[i], t->wide_calls[i], (unsigned long long)(lr - fs_text));
        else fprintf(f, "  fs+0x%06x %8u  from 0x%llx\n", t->wide_offset[i], t->wide_calls[i], (unsigned long long)lr);
    }
    fprintf(f, "\nEvent log in call order (ActivationValid omitted; Read = page, count;\n"
               "other API functions = first argument and result):\n");
    for (u32 i = 0; i < t->log_count && i < USBCART_FS_LOG_MAX; i++) {
        const u64 e = t->log[i];
        const u32 kind = (u32)(e >> 56), count = (u32)(e >> 32) & 0xFFFFFF, value = (u32)e;
        if (kind >= 8 && kind < UsbCartEvent_DeviceId) {
            /* Wide-traced function: kind = 8 + index; "count" = low 24 bits of its first argument. */
            const u32 w = kind - 8;
            const u32 off = w < t->wide_count && w < USBCART_FS_WIDE_MAX ? t->wide_offset[w] : 0;
            const char *label = off == 0x18f280 ? " (mode 0)" : off == 0x18f310 ? " (mode 3, secure?)" :
                                off == 0x18f3a0 ? " (mode 4)" : off == 0x18f3d0 ? " (mode 5)" : off == 0x18f1d0 ? " (mode 0 + power)" : "";
            fprintf(f, "%5u fs+0x%06x%s  arg 0x%06x -> 0x%x\n", i, off, label, count, value);
            continue;
        }
        if (kind >= UsbCartEvent_DeviceId) {
            static const char *events[] = { "DeviceId", "ImageHash", "Certificate", "Cmd0x11",
                                             "VirtualRead", "VirtualError", "CardIn", "CardOut",
                                             "DetectReg", "Activate", "Deactivate", "Mode0", "SecureMode",
                                             "Mode4", "Mode5", "Status", "IdSet", "Header", "ErrorInfo" };
            const u32 ev = kind - UsbCartEvent_DeviceId;
            const char *ename = ev < sizeof(events) / sizeof(events[0]) ? events[ev] : "?";
            /* count = 1: answered for the USB Cart Mounter card without touching the hardware */
            const char *who = (kind >= UsbCartEvent_Activate && count == 1) || kind == UsbCartEvent_VirtualStatus ? " (USB Cart Mounter)" :
                              (kind <= UsbCartEvent_Info11 && count == 1) ? " (USB Cart Mounter)" : "";
            if (kind == UsbCartEvent_VirtualRead) fprintf(f, "%5u %-12s page 0x%08x  count %u\n", i, ename, value, count);
            else if (kind == UsbCartEvent_VirtualOn) fprintf(f, "%5u %-12s generation %u (FS told)\n", i, ename, value);
            else if (kind == UsbCartEvent_VirtualOff) fprintf(f, "%5u %-12s (FS told)\n", i, ename);
            else fprintf(f, "%5u %-12s -> 0x%x%s\n", i, ename, value, who);
            continue;
        }
        const char *name = kind < USBCART_FS_PROBE_COUNT ? kinds[kind] : "?";
        if (kind == UsbCartProbe_Read) fprintf(f, "%5u %-12s page 0x%08x  count %u\n", i, name, value, count);
        else                       fprintf(f, "%5u %-12s -> 0x%x\n", i, name, value);
    }
    if (t->status_out_valid) {
        fprintf(f, "\nLast GetStatus answer given to FS (virtual when a USB Cart Mounter card was served):");
        for (u32 i = 0; i < sizeof(t->status_out); i++) fprintf(f, "%s%02x", (i % 16) ? " " : "\n  ", t->status_out[i]);
        fprintf(f, "\n");
    }
    if (t->last_virtual_error) fprintf(f, "\nLast virtual error: 0x%x\n", t->last_virtual_error);
    if (t->info11_valid) {
        fprintf(f, "\nCommand 0x11 answer from the real cartridge (0x600 bytes):");
        for (u32 i = 0; i < sizeof(t->info11); i++) fprintf(f, "%s%02x", (i % 32) ? " " : "\n  ", t->info11[i]);
        fprintf(f, "\n");
    }
    fprintf(f, "\n(cm_usb USB Cart Mounter build " __DATE__ " " __TIME__ ")\n");
    fclose(f);
    remove(USBCART_FS_TRACE_PATH);
    rename(USBCART_FS_TRACE_PATH ".tmp", USBCART_FS_TRACE_PATH);
}

static void usbcartFsStatusThread(void *arg) {
    (void)arg;
    static char text[8192];
    static UsbCartFsProbeReport last;
    bool seen = false, inspected = false;
    Result rc = 0;

    usbcartFsStatusWrite("FS payload: waiting for ucart:fs...\n");
    /* ~2 minutes for the first contact, then keep the counters fresh every 10 s. */
    for (u32 attempt = 0; ; attempt++) {
        svcSleepThread(seen ? 10000000000ULL : 2000000000ULL);
        UsbCartFsProbeReport r;
        memset(&r, 0, sizeof(r));
        rc = usbcartFsGetReport(&r);
        if (R_SUCCEEDED(rc) && r.magic == USBCART_FS_PROBE_MAGIC && r.version == USBCART_FS_PROBE_VERSION) {
            /* Ignore fields that change on every request when deciding whether to rewrite. */
            UsbCartFsProbeReport shown = r;
            r.tick = 0; r.requests = 0;
            if (!seen || memcmp(&r, &last, sizeof(r)) != 0) {
                usbcartFsFormat(text, sizeof(text), &shown);
                usbcartFsStatusWrite(text);
                if (!seen) logLine("usbcart: FS payload answered (stage 0x%x)", r.stage);
                last = r;
                seen = true;
                /* Trace builds: refresh fs_trace.txt alongside. */
                static UsbCartFsTrace trace;
                memset(&trace, 0, sizeof(trace));
                if (R_SUCCEEDED(usbcartFsGetTrace(&trace)) && trace.magic == USBCART_FS_TRACE_MAGIC) usbcartFsWriteTrace(&trace, &shown);
            }
            continue;
        }
        if (seen) continue;   /* transient: keep the last good report on SD */
        if (attempt == 5) {
            /* Debug phase: always inspect when ucart:fs is missing (no flag file needed). */
            snprintf(text, sizeof(text), "FS payload: ucart:fs missing (0x%x), checking FS memory...\n", rc);
            usbcartFsStatusWrite(text);
            usbcartFsInspectWrite(text, sizeof(text), rc);
            inspected = true;
        }
        if (attempt == 60 && inspected) return;   /* keep the inspection result */
        if (attempt == 60) {
            snprintf(text, sizeof(text),
                "FS payload: not found\n\n"
                "ucart:fs never appeared (last result 0x%x).\n"
                "Either this boot entry does not load the USB Cart Mounter FS KIP, or the payload's\n"
                "worker could not reach sm. Normal boots without the USB Cart Mounter entry show this too.\n", rc);
            usbcartFsStatusWrite(text);
            logLine("usbcart: FS payload not found (0x%x)", rc);
            return;
        }
    }
}

static void usbcartStartFsStatus(void) {
    if (R_SUCCEEDED(threadCreate(&g_usbcart_fs_status_thread, usbcartFsStatusThread, NULL, NULL, 0x4000, 0x3B, -2))) {
        threadStart(&g_usbcart_fs_status_thread);
    }
}
