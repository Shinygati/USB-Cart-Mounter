/*
 * cm_usb — CartMount USB storage sysmodule, USB Cart Mounter edition.
 *
 * Superset of CartMount v1's cm_usb (same title id, same "cm:usb" service, commands 0..15 unchanged),
 * plus USB Cart Mounter's virtual game card (commands 16+, see common/usbcart_ipc.h): it builds the card
 * layout from an NSP on a supported USB drive, imports its tickets, and serves card reads to the patched FS.
 *
 * Original description:
 *
 * Owns USB mass storage (FAT, exFAT, NTFS and EXT via libusbhsfs GPL) for the whole time the
 * console is on, so the virtual game card in ams.mitm can keep reading after the overlay
 * closes. Serves "cm:usb":
 *   - device listing and directory browsing (for the Ultrahand overlay)
 *   - a single open image (XCI/NSP) with random-access reads (for ams.mitm)
 *   - keep-awake: while enabled, reports user activity to idle:sys so auto-sleep never triggers
 */
#include <switch.h>
#include <usbhsfs.h>
#include <string.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <strings.h>

/* libusbhsfs (CartMount patch): positional read for FAT/exFAT files. */
ssize_t usbHsFsCartMountReadAt(int fd, void *buf, size_t len, u64 offset);
void usbHsFsCartMountGetLinkInfo(u16 *max_packet, u16 *max_burst);

/* FAT/exFAT attribute bits (FatFs). chmod() on libusbhsfs sets them exactly (patched ffdev_chmod). */
#define FAT_AM_ARC 0x20
#include <sys/stat.h>

#include "ipc_server.h"
#include "usbcart_ipc.h"
#include "usbcart_build.h"
#include "usbcart_mount.h"
#include "usbcart_container.h"
#include "usbcart_ncakey.h"
#include "image_storage.h"
#include "usbcart_boot_status.h"

/* 24 MiB keeps bounded NCZ caches while leaving more memory for system services. */
#define INNER_HEAP_SIZE  0x1800000

#define CM_MODULE        0x1C5 /* arbitrary homebrew result module */
#define CM_RESULT(d)     MAKERESULT(CM_MODULE, d)
enum {
    CmUsbErr_BadArg       = 1,
    CmUsbErr_NotOpen      = 2,
    CmUsbErr_StaleImage   = 3,
    CmUsbErr_OpenFailed   = 4,
    CmUsbErr_ReadFailed   = 5,
    CmUsbErr_DirFailed    = 6,
    CmUsbErr_NoDevice     = 7,
    CmUsbErr_BadPath      = 8,
    CmUsbErr_WriteFailed  = 9,
    CmUsbErr_FsFailed     = 10,
    UsbCartErr_NotNsp         = 20,
    UsbCartErr_UnsupportedUsbFs       = 21,
    UsbCartErr_BuildFailed    = 22,
    UsbCartErr_NoCard         = 23,
    UsbCartErr_StaleCard      = 24,
    UsbCartErr_Emummc         = 25,
    UsbCartErr_NoMemory       = 26,
    UsbCartErr_PhysicalCard   = 27,
    UsbCartErr_NoKeys         = 28,   /* no prod.keys on the SD card            */
    UsbCartErr_BadKeys        = 29,   /* prod.keys found but incomplete / corrupt */
    UsbCartErr_Firmware       = 30,
    UsbCartErr_BootDisabled   = 31,
    UsbCartErr_MountPending   = 32,
};

/* ------------------------------------------------------------------ */
/* libnx sysmodule boilerplate                                         */
/* ------------------------------------------------------------------ */
u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 1;

void __libnx_initheap(void) {
    static u8 inner_heap[INNER_HEAP_SIZE];
    extern void *fake_heap_start;
    extern void *fake_heap_end;
    fake_heap_start = inner_heap;
    fake_heap_end   = inner_heap + sizeof(inner_heap);
}

void __appInit(void) {
    Result rc = smInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);

    rc = setsysInitialize();
    if (R_SUCCEEDED(rc)) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }

    rc = fsInitialize();
    if (R_FAILED(rc)) diagAbortWithResult(rc);
    fsdevMountSdmc();
}

void __appExit(void) {
    fsdevUnmountAll();
    fsExit();
    smExit();
}

/* ------------------------------------------------------------------ */
/* State                                                               */
/* ------------------------------------------------------------------ */
static Mutex g_lock;
static int   g_image_fd = -1;
static u32   g_image_generation = 0;
static u64   g_image_size = 0;
static char  g_image_path[CM_PATH_MAX];
static char  g_image_device[32];
static UsbCartImageFile g_image_file = { .first_fd = -1, .active_fd = -1 };
static bool g_sd_io_active;
static bool g_firmware_unsupported;
static bool g_boot_disabled;
static int   g_aux_fd = -1;
static char  g_aux_path[CM_PATH_MAX];
static bool  g_keep_awake = false;
static int   g_last_errno = 0;
static Result g_last_result = 0;

/* USB Cart Mounter card (usbcart_card.inc). */
static void usbcartCardDropLocked(const char *why);
static Result usbcartOpenImageLocked(const char *path);
static int usbcartImageRead(void *user, uint64_t offset, void *buf, size_t size);
static bool usbcartIsFatDevice(const char *path);

/* Card reads can run on behalf of FS. Log through a worker so they never call
 * back into FS while it waits for cm_usb. Overflow drops the oldest log line. */
#define LOG_QUEUE_SIZE 32
#define GAMES_CACHE_PATH "sdmc:/config/cartmount/games_cache.txt"
#define USBCART_GAMES_CACHE_PATH "sdmc:/config/usbcart/games_cache.txt"   /* USB Cart Mounter overlay's list */
static Mutex g_log_lock;
static Thread g_log_thread;
static char g_log_queue[LOG_QUEUE_SIZE][320];
static u32 g_log_head, g_log_count;
static bool g_clear_games_cache;
static bool usbcartScanOwnsUsbCache(void);

static void logLine(const char *fmt, ...) {
    char line[320];
    u64 t = armTicksToNs(armGetSystemTick()) / 1000000ULL;
    int prefix = snprintf(line, sizeof(line), "[%8llu ms] ", (unsigned long long)t);
    if (prefix < 0 || (size_t)prefix >= sizeof(line)) return;
    va_list va;
    va_start(va, fmt);
    vsnprintf(line + prefix, sizeof(line) - (size_t)prefix, fmt, va);
    va_end(va);
    mutexLock(&g_log_lock);
    if (g_log_count == LOG_QUEUE_SIZE) {
        g_log_head = (g_log_head + 1) % LOG_QUEUE_SIZE;
        g_log_count--;
    }
    memcpy(g_log_queue[(g_log_head + g_log_count) % LOG_QUEUE_SIZE], line, sizeof(line));
    g_log_count++;
    mutexUnlock(&g_log_lock);
}

static void logThreadFunc(void *arg) {
    (void)arg;
    while (true) {
        svcSleepThread(250000000ULL);
        for (;;) {
            char line[320];
            mutexLock(&g_log_lock);
            bool clear_cache = g_clear_games_cache;
            g_clear_games_cache = false;
            bool have_line = g_log_count != 0;
            if (have_line) {
                memcpy(line, g_log_queue[g_log_head], sizeof(line));
                g_log_head = (g_log_head + 1) % LOG_QUEUE_SIZE;
                g_log_count--;
            }
            mutexUnlock(&g_log_lock);
            if (clear_cache) {
                remove(GAMES_CACHE_PATH);
                if (!usbcartScanOwnsUsbCache()) remove(USBCART_GAMES_CACHE_PATH);
            }
            if (!have_line) break;
            FILE *f = fopen("sdmc:/atmosphere/logs/cartmount_usb.log", "a");
            if (f) { fprintf(f, "%s\n", line); fclose(f); }
        }
    }
}

/* Returns true if a path is "umsN:/..." for a currently mounted device. */
static bool isUsbPath(const char *path) {
    if (strncmp(path, "ums", 3) != 0) return false;
    const char *colon = strchr(path, ':');
    if (!colon || colon[1] != '/') return false;
    if ((size_t)(colon - path) >= sizeof(g_image_device) - 1) return false;
    if (strstr(path, "/../") || strstr(path, "/..\0")) return false;
    return true;
}

/* SD IPC must never hold the lock that FS's GetCardInfo callback needs. Mutating
 * operations wait with that lock released; status queries remain available. */
static void waitImageIoLocked(void) {
    while (g_sd_io_active) {
        mutexUnlock(&g_lock);
        svcSleepThread(1000000);
        mutexLock(&g_lock);
    }
}
static bool beginImageIoLocked(const char *path) {
    waitImageIoLocked();
    if (!usbcartSdGamesPath(path)) return false;
    g_sd_io_active = true;
    mutexUnlock(&g_lock);
    return true;
}
static void endImageIoLocked(bool unlocked) {
    if (!unlocked) return;
    mutexLock(&g_lock);
    g_sd_io_active = false;
}

static int64_t usbcartPhysicalRead(int fd, void *buffer, size_t size, uint64_t offset) {
    if (isUsbPath(g_image_path)) {
        ssize_t count = usbHsFsCartMountReadAt(fd, buffer, size, offset);
        if (count >= 0 || errno != ENOSYS) return count;
    }
    if (lseek(fd, (off_t)offset, SEEK_SET) < 0) return -1;
    return read(fd, buffer, size);
}

/* Set from libusbhsfs' callback thread when the image's drive disappears. */
static volatile bool g_drive_lost = false;


static void forgetImageLocked(void) {
    usbcartImageFileForget(&g_image_file);
    g_image_fd = -1;
    g_image_size = 0;
    g_image_path[0] = 0;
    g_image_device[0] = 0;
    g_image_generation++;
}

/* The drive is gone: drop the fd without calling into the (already torn down) filesystem. */
static void dropIfLostLocked(void) {
    if (g_drive_lost) {
        g_drive_lost = false;
        if (g_image_fd >= 0 && isUsbPath(g_image_path)) {
            logLine("image dropped (drive removed): %s", g_image_path);
            forgetImageLocked();
            g_keep_awake = false;
            usbcartCardDropLocked("USB drive removed");
        }
        if (g_aux_fd >= 0) {
            logLine("aux file dropped (drive removed): %s", g_aux_path);
            g_aux_fd = -1;
            g_aux_path[0] = 0;
        }
    }
}

static void lockState(void) {
    mutexLock(&g_lock);
    dropIfLostLocked();
}

static void closeImageLocked(const char *why) {
    waitImageIoLocked();
    usbcartCardDropLocked(why);
    g_keep_awake = false;
    if (g_image_fd >= 0) {
        const bool unlocked = beginImageIoLocked(g_image_path);
        usbcartImageFileClose(&g_image_file);
        endImageIoLocked(unlocked);
        logLine("image closed (%s): %s", why, g_image_path);
    }
    g_image_fd = -1;
    g_image_size = 0;
    g_image_path[0] = 0;
    g_image_device[0] = 0;
    g_image_generation++;
}

/* Called from libusbhsfs' thread when devices change. */
/* The overlay caches the game list in this file; it is only valid while the drive stays connected. */
static u32 g_prev_fs_count = 0;
static u32 g_scan_usb_epoch;

static void onUsbChange(const UsbHsFsDevice *devices, u32 count, void *user) {
    (void)user;
    __atomic_fetch_add(&g_scan_usb_epoch, 1, __ATOMIC_RELEASE);
    if (count != g_prev_fs_count) {   /* drive connected or removed: the cached game lists are stale */
        mutexLock(&g_log_lock);
        g_clear_games_cache = true;
        mutexUnlock(&g_log_lock);
    }
    g_prev_fs_count = count;
    /* Runs on libusbhsfs' thread, possibly while it holds its own locks: never block on g_lock here and */
    /* never call back into the filesystem (close() on a removed drive hung/crashed cm_usb before). */
    logLine("usb status change: %u filesystem(s)", count);
    if (count > 0) {
        u16 pkt = 0, burst = 0;
        usbHsFsCartMountGetLinkInfo(&pkt, &burst);
        logLine("usb link: bulk packet %u bytes, burst %u -> %s", pkt, burst,
                pkt >= 1024 ? "USB 3 SuperSpeed" : pkt == 512 ? "USB 2.0 High Speed (max ~35-40 MB/s)" : "unknown/slow");
    }
    if (count == 0 && g_aux_fd >= 0) g_drive_lost = true;
    const char *dev = g_image_device;
    if (dev[0] == 0 || strncmp(dev, "ums", 3)) return;
    bool still_there = false;
    for (u32 i = 0; i < count; i++) {
        if (strcmp(devices[i].name, dev) == 0) { still_there = true; break; }
    }
    if (!still_there) {
        logLine("image drive %s removed", dev);
        g_drive_lost = true;
    }
}

/* ------------------------------------------------------------------ */
/* Keep-awake thread                                                   */
/* ------------------------------------------------------------------ */
static Thread g_awake_thread;
static void awakeThreadFunc(void *arg) {
    (void)arg;
    Service idle_service = {0};
    while (true) {
        svcSleepThread(15ULL * 1000000000ULL);
        lockState();
        const bool want = g_keep_awake && g_image_fd >= 0 && isUsbPath(g_image_path);
        mutexUnlock(&g_lock);
        if (!want) continue;
        if (!serviceIsActive(&idle_service)) {
            Result rc = smGetService(&idle_service, "idle:sys");
            if (R_FAILED(rc)) { logLine("idle:sys open failed: 0x%x", rc); continue; }
        }
        /* idle:sys command 5: ReportUserIsActive (no input or output).
         * Use IPC directly for compatibility with libnx versions without idle wrappers. */
        Result rc = serviceDispatch(&idle_service, 5);
        if (R_FAILED(rc)) {
            logLine("idle:sys ReportUserIsActive failed: 0x%x", rc);
            serviceClose(&idle_service);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Command handlers                                                    */
/* ------------------------------------------------------------------ */
static bool copyPathArg(const IpcRequest *req, u32 buf_idx, char *out, size_t out_size) {
    if (req->num_in_bufs <= buf_idx || req->in_buf_sizes[buf_idx] == 0) return false;
    size_t n = req->in_buf_sizes[buf_idx];
    if (n >= out_size) n = out_size - 1;
    memcpy(out, req->in_bufs[buf_idx], n);
    out[n] = 0;
    return out[0] != 0;
}

static void cmdGetStatus(IpcResponse *resp) {
    CmUsbStatus st = {0};
    st.protocol_version = CM_PROTOCOL_VERSION;
    st.device_count     = usbHsFsGetMountedDeviceCount();
    lockState();
    st.image_open       = g_image_fd >= 0;
    st.image_generation = g_image_generation;
    st.image_size       = g_image_size;
    st.keep_awake       = g_keep_awake;
    st.last_errno       = g_last_errno;
    st.last_result      = g_last_result;
    strncpy(st.image_path, g_image_path, sizeof(st.image_path) - 1);
    mutexUnlock(&g_lock);
    /* Too large for the inline reply: return via out buffer if provided, else truncated inline. */
    ipcRespondData(resp, &st, sizeof(st) > sizeof(resp->data) ? offsetof(CmUsbStatus, image_path) : sizeof(st));
}

static void cmdGetStatusBuf(const IpcRequest *req, IpcResponse *resp) {
    if (req->num_out_bufs < 1 || req->out_buf_sizes[0] < sizeof(CmUsbStatus)) { cmdGetStatus(resp); return; }
    CmUsbStatus *st = (CmUsbStatus *)req->out_bufs[0];
    memset(st, 0, sizeof(*st));
    st->protocol_version = CM_PROTOCOL_VERSION;
    st->device_count     = usbHsFsGetMountedDeviceCount();
    lockState();
    st->image_open       = g_image_fd >= 0;
    st->image_generation = g_image_generation;
    st->image_size       = g_image_size;
    st->keep_awake       = g_keep_awake;
    st->last_errno       = g_last_errno;
    st->last_result      = g_last_result;
    snprintf(st->image_path, sizeof(st->image_path), "%s", g_image_path);
    mutexUnlock(&g_lock);
    resp->data_size = 0;
}

static void cmdListDevices(const IpcRequest *req, IpcResponse *resp) {
    if (req->num_out_bufs < 1) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    const u32 max = req->out_buf_sizes[0] / sizeof(CmUsbDevice);
    CmUsbDevice *out = (CmUsbDevice *)req->out_bufs[0];
    UsbHsFsDevice devs[16];
    u32 n = usbHsFsListMountedDevices(devs, 16);
    if (n > max) n = max;
    for (u32 i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        strncpy(out[i].name, devs[i].name, sizeof(out[i].name) - 1);
        snprintf(out[i].product, sizeof(out[i].product), "%s %s", devs[i].manufacturer, devs[i].product_name);
        out[i].capacity      = devs[i].capacity;
        out[i].fs_type       = devs[i].fs_type;
        out[i].write_protect = devs[i].write_protect;
    }
    ipcRespondData(resp, &n, sizeof(n));
}

static void cmdReadDirectory(const IpcRequest *req, IpcResponse *resp) {
    char path[CM_PATH_MAX];
    if (!copyPathArg(req, 0, path, sizeof(path)) || req->num_out_bufs < 1 || req->data_size < 4) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    if (!isUsbPath(path) && !usbcartSdGamesPath(path)) { resp->rc = CM_RESULT(CmUsbErr_BadPath); return; }

    u32 offset;
    memcpy(&offset, req->data, sizeof(offset));
    const u32 max = req->out_buf_sizes[0] / sizeof(CmDirEntry);
    CmDirEntry *out = (CmDirEntry *)req->out_bufs[0];

    DIR *d = opendir(path);
    if (!d) { g_last_errno = errno; resp->rc = CM_RESULT(CmUsbErr_DirFailed); return; }

    u32 total = 0, count = 0;
    size_t plen = strlen(path);
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.' && (de->d_name[1] == 0 || (de->d_name[1] == '.' && de->d_name[2] == 0))) continue;
        if (total >= offset && count < max) {
            CmDirEntry *e = &out[count];
            memset(e, 0, sizeof(*e));
            snprintf(e->name, sizeof(e->name), "%s", de->d_name);
            e->is_dir = (de->d_type == DT_DIR);
            if (!e->is_dir) {
                char full[CM_PATH_MAX + CM_NAME_MAX];
                snprintf(full, sizeof(full), "%s%s%s", path, (plen && path[plen - 1] == '/') ? "" : "/", de->d_name);
                struct stat stt;
                if (stat(full, &stt) == 0) {
                    e->size = stt.st_size;
                    if (S_ISDIR(stt.st_mode)) e->is_dir = 1;
                }
            }
            count++;
        }
        total++;
    }
    closedir(d);

    u32 out_vals[2] = { count, total };
    ipcRespondData(resp, out_vals, sizeof(out_vals));
}

static void cmdOpenImage(const IpcRequest *req, IpcResponse *resp) {
    char path[CM_PATH_MAX];
    if (!copyPathArg(req, 0, path, sizeof(path))) { resp->rc = CM_RESULT(CmUsbErr_BadArg); logLine("open: bad path argument"); return; }
    if (!isUsbPath(path)) { resp->rc = CM_RESULT(CmUsbErr_BadPath); logLine("open: not a USB path: %s", path); return; }

    lockState();
    g_last_result = resp->rc = usbcartOpenImageLocked(path);
    if (R_FAILED(resp->rc)) { mutexUnlock(&g_lock); return; }
    CmUsbImageInfo info = { .size = g_image_size, .generation = g_image_generation };
    logLine("image opened: %s (%llu bytes, gen %u)", path, (unsigned long long)g_image_size, g_image_generation);
    mutexUnlock(&g_lock);
    ipcRespondData(resp, &info, sizeof(info));
}

static void cmdCloseImage(const IpcRequest *req, IpcResponse *resp) {
    (void)resp;
    u32 gen = 0;
    if (req->data_size >= 4) memcpy(&gen, req->data, 4);
    lockState();
    waitImageIoLocked();
    if (g_image_fd >= 0 && (gen == 0 || gen == g_image_generation)) closeImageLocked("requested");
    g_keep_awake = false;
    mutexUnlock(&g_lock);
}

static void cmdReadImage(const IpcRequest *req, IpcResponse *resp) {
    struct { u64 offset; u32 generation; u32 pad; } in;
    if (req->data_size < 12 || req->num_out_bufs < 1) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    memcpy(&in, req->data, 12);

    u8 *dst = (u8 *)req->out_bufs[0];
    size_t size = req->out_buf_sizes[0];

    lockState();
    waitImageIoLocked();
    if (g_image_fd < 0)                         { resp->rc = CM_RESULT(CmUsbErr_NotOpen);    mutexUnlock(&g_lock); return; }
    if (in.generation != g_image_generation)    { resp->rc = CM_RESULT(CmUsbErr_StaleImage); mutexUnlock(&g_lock); return; }
    if (in.offset >= g_image_size)              { resp->rc = CM_RESULT(CmUsbErr_BadArg);     mutexUnlock(&g_lock); return; }
    if (size > g_image_size - in.offset) size = g_image_size - in.offset;

    const bool succeeded = usbcartImageRead(NULL, in.offset, dst, size) == 0;
    if (!succeeded) {
        resp->rc = CM_RESULT(CmUsbErr_ReadFailed);
        logLine("read failed @0x%llx size 0x%zx (errno %d)", (unsigned long long)in.offset, size, g_last_errno);
    }
    mutexUnlock(&g_lock);

    if (R_SUCCEEDED(resp->rc)) {
        u64 out = size;
        ipcRespondData(resp, &out, sizeof(out));
    }
}

static void cmdSetKeepAwake(const IpcRequest *req, IpcResponse *resp) {
    (void)resp;
    u32 en = 0;
    if (req->data_size >= 4) memcpy(&en, req->data, 4);
    lockState();
    g_keep_awake = en != 0;
    mutexUnlock(&g_lock);
    logLine("keep awake: %s", en ? "on" : "off");
}

/* ------------------------------------------------------------------ */
/* Aux file slot                                                       */
/* ------------------------------------------------------------------ */
static void closeAuxLocked(void) {
    if (g_aux_fd >= 0) close(g_aux_fd);
    g_aux_fd = -1;
    g_aux_path[0] = 0;
}

static void cmdAuxOpen(const IpcRequest *req, IpcResponse *resp) {
    char path[CM_PATH_MAX];
    u32 mode = 0;
    if (!copyPathArg(req, 0, path, sizeof(path))) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    if (!isUsbPath(path)) { resp->rc = CM_RESULT(CmUsbErr_BadPath); return; }
    if (req->data_size >= 4) memcpy(&mode, req->data, 4);

    lockState();
    closeAuxLocked();
    int fd = (mode == CmAuxMode_Write) ? open(path, O_RDWR | O_CREAT | O_TRUNC, 0666) : open(path, O_RDONLY);
    if (fd < 0) {
        g_last_errno = errno;
        resp->rc = CM_RESULT(CmUsbErr_OpenFailed);
        mutexUnlock(&g_lock);
        return;
    }
    s64 size = 0;
    if (mode != CmAuxMode_Write) {
        struct stat st;
        if (stat(path, &st) == 0 && st.st_size > 0) size = st.st_size;
        else { const off_t end = lseek(fd, 0, SEEK_END); if (end > 0) size = end; lseek(fd, 0, SEEK_SET); }
    }
    g_aux_fd = fd;
    snprintf(g_aux_path, sizeof(g_aux_path), "%s", path);
    mutexUnlock(&g_lock);
    u64 out = (u64)size;
    ipcRespondData(resp, &out, sizeof(out));
}

static void cmdAuxRead(const IpcRequest *req, IpcResponse *resp) {
    u64 offset;
    if (req->data_size < 8 || req->num_out_bufs < 1) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    memcpy(&offset, req->data, 8);
    u8 *dst = (u8 *)req->out_bufs[0];
    const size_t size = req->out_buf_sizes[0];

    lockState();
    if (g_aux_fd < 0) { resp->rc = CM_RESULT(CmUsbErr_NotOpen); mutexUnlock(&g_lock); return; }
    size_t done = 0;
    if (lseek(g_aux_fd, (off_t)offset, SEEK_SET) < 0) {
        g_last_errno = errno;
        resp->rc = CM_RESULT(CmUsbErr_ReadFailed);
    } else {
        while (done < size) {
            ssize_t r = read(g_aux_fd, dst + done, size - done);
            if (r < 0) { g_last_errno = errno; resp->rc = CM_RESULT(CmUsbErr_ReadFailed); break; }
            if (r == 0) break;
            done += (size_t)r;
        }
    }
    mutexUnlock(&g_lock);
    if (R_SUCCEEDED(resp->rc)) {
        u64 out = done;
        ipcRespondData(resp, &out, sizeof(out));
    }
}

static void cmdAuxWrite(const IpcRequest *req, IpcResponse *resp) {
    u64 offset;
    if (req->data_size < 8 || req->num_in_bufs < 1) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    memcpy(&offset, req->data, 8);
    const u8 *src = (const u8 *)req->in_bufs[0];
    const size_t size = req->in_buf_sizes[0];

    lockState();
    if (g_aux_fd < 0) { resp->rc = CM_RESULT(CmUsbErr_NotOpen); mutexUnlock(&g_lock); return; }
    size_t done = 0;
    if (lseek(g_aux_fd, (off_t)offset, SEEK_SET) < 0) {
        g_last_errno = errno;
        resp->rc = CM_RESULT(CmUsbErr_WriteFailed);
    } else {
        while (done < size) {
            ssize_t w = write(g_aux_fd, src + done, size - done);
            if (w <= 0) { g_last_errno = errno; resp->rc = CM_RESULT(CmUsbErr_WriteFailed); break; }
            done += (size_t)w;
        }
    }
    if (R_FAILED(resp->rc)) logLine("aux write failed @0x%llx size 0x%zx (errno %d)", (unsigned long long)offset, size, g_last_errno);
    mutexUnlock(&g_lock);
}

static void cmdAuxClose(IpcResponse *resp) {
    (void)resp;
    lockState();
    closeAuxLocked();
    mutexUnlock(&g_lock);
}

static void cmdRename(const IpcRequest *req, IpcResponse *resp) {
    char from[CM_PATH_MAX], to[CM_PATH_MAX];
    if (!copyPathArg(req, 0, from, sizeof(from)) || !copyPathArg(req, 1, to, sizeof(to))) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    if (!isUsbPath(from) || !isUsbPath(to)) { resp->rc = CM_RESULT(CmUsbErr_BadPath); return; }
    lockState();
    unlink(to);
    if (rename(from, to) != 0) { g_last_errno = errno; resp->rc = CM_RESULT(CmUsbErr_FsFailed); logLine("rename %s -> %s failed (errno %d)", from, to, errno); }
    mutexUnlock(&g_lock);
}

static void cmdMakeDirectory(const IpcRequest *req, IpcResponse *resp) {
    char path[CM_PATH_MAX];
    if (!copyPathArg(req, 0, path, sizeof(path))) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    if (!isUsbPath(path)) { resp->rc = CM_RESULT(CmUsbErr_BadPath); return; }
    lockState();
    char *colon = strchr(path, ':');
    for (char *p = colon + 2; *p; p++) {
        if (*p == '/') { *p = 0; mkdir(path, 0777); *p = '/'; }
    }
    if (mkdir(path, 0777) != 0 && errno != EEXIST) { g_last_errno = errno; resp->rc = CM_RESULT(CmUsbErr_FsFailed); }
    mutexUnlock(&g_lock);
}

static void cmdDeleteFile(const IpcRequest *req, IpcResponse *resp) {
    char path[CM_PATH_MAX];
    if (!copyPathArg(req, 0, path, sizeof(path))) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    if (!isUsbPath(path)) { resp->rc = CM_RESULT(CmUsbErr_BadPath); return; }
    lockState();
    int ok = unlink(path) == 0 || errno == ENOENT;
    if (!ok && usbcartIsFatDevice(path)) {
        /* A read-only attribute blocks deletion on FAT/exFAT: clear it and retry. */
        chmod(path, FAT_AM_ARC);
        ok = unlink(path) == 0 || errno == ENOENT;
    }
    if (!ok) {
        g_last_errno = errno;
        resp->rc = CM_RESULT(CmUsbErr_FsFailed);
        logLine("delete failed: %s (errno %d)", path, errno);
    } else {
        logLine("deleted: %s", path);
    }
    mutexUnlock(&g_lock);
}

static u32 clearReadOnlyRecursive(const char *dir, int depth) {
    if (depth > 16) return 0;
    DIR *d = opendir(dir);
    if (!d) return 0;
    u32 changed = 0;
    struct dirent *de;
    char full[CM_PATH_MAX];
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.' && (de->d_name[1] == 0 || (de->d_name[1] == '.' && de->d_name[2] == 0))) continue;
        if (strcasecmp(de->d_name, "System Volume Information") == 0 || strcasecmp(de->d_name, "$RECYCLE.BIN") == 0) continue;
        const size_t dl = strlen(dir);
        if (snprintf(full, sizeof(full), "%s%s%s", dir, (dl && dir[dl - 1] == '/') ? "" : "/", de->d_name) >= (int)sizeof(full)) continue;
        struct stat st;
        const bool is_dir = de->d_type == DT_DIR || (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
        if (is_dir) {
            changed += clearReadOnlyRecursive(full, depth + 1);
        } else if (chmod(full, FAT_AM_ARC) == 0) {
            changed++;
        }
    }
    closedir(d);
    return changed;
}

static void cmdClearReadOnly(const IpcRequest *req, IpcResponse *resp) {
    char path[CM_PATH_MAX];
    if (!copyPathArg(req, 0, path, sizeof(path))) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    if (!isUsbPath(path)) { resp->rc = CM_RESULT(CmUsbErr_BadPath); return; }
    lockState();
    const u32 n = usbcartIsFatDevice(path) ? clearReadOnlyRecursive(path, 0) : 0;
    mutexUnlock(&g_lock);
    logLine("cleared read-only/hidden/system flags on %u file(s) under %s", n, path);
    ipcRespondData(resp, &n, sizeof(n));
}

#include "usbcart_card.inc"
#include "usbcart_mount_queue.inc"
#include "usbcart_fsstatus.inc"
#include "usbcart_scan.inc"

static void handler(void *user, const IpcRequest *req, IpcResponse *resp) {
    (void)user;
    switch (req->cmd_id) {
        case CmUsbCmd_GetStatus:     cmdGetStatusBuf(req, resp);  break;
        case CmUsbCmd_ListDevices:   cmdListDevices(req, resp);   break;
        case CmUsbCmd_ReadDirectory: cmdReadDirectory(req, resp); break;
        case CmUsbCmd_OpenImage:     cmdOpenImage(req, resp);     break;
        case CmUsbCmd_CloseImage:    cmdCloseImage(req, resp);    break;
        case CmUsbCmd_ReadImage:     cmdReadImage(req, resp);     break;
        case CmUsbCmd_SetKeepAwake:  cmdSetKeepAwake(req, resp);  break;
        case CmUsbCmd_AuxOpen:       cmdAuxOpen(req, resp);       break;
        case CmUsbCmd_AuxRead:       cmdAuxRead(req, resp);       break;
        case CmUsbCmd_AuxWrite:      cmdAuxWrite(req, resp);      break;
        case CmUsbCmd_AuxClose:      cmdAuxClose(resp);           break;
        case CmUsbCmd_Rename:        cmdRename(req, resp);        break;
        case CmUsbCmd_MakeDirectory: cmdMakeDirectory(req, resp); break;
        case CmUsbCmd_DeleteFile:    cmdDeleteFile(req, resp);    break;
        case CmUsbCmd_ClearReadOnly: cmdClearReadOnly(req, resp); break;
        case UsbCartCmd_GetCardStatus:   cmdUsbCartGetCardStatus(req, resp); break;
        case UsbCartCmd_Insert:          cmdUsbCartInsert(req, resp);        break;
        case UsbCartCmd_Eject:           cmdUsbCartEject(resp);              break;
        case UsbCartCmd_GetCardInfo:     cmdUsbCartGetCardInfo(req, resp);   break;
        case UsbCartCmd_ReadCard:        cmdUsbCartReadCard(req, resp);      break;
        case UsbCartCmd_StartGameScan:   cmdStartGameScan(req, resp);        break;
        case UsbCartCmd_GetGameScan:     cmdGetGameScan(resp);               break;
        case UsbCartCmd_QueueInsert:     cmdUsbCartQueueInsert(req, resp);   break;
        default: resp->rc = MAKERESULT(11, 221); /* sf::ResultUnknownCommand-equivalent */ break;
    }
}

/* A dedicated endpoint prevents overlay operations (ticket import, scanning)
 * from occupying the session queue used by FS's raw card reads. */
static Thread g_usbcart_read_thread;
static void usbcartReadHandler(void *user, const IpcRequest *req, IpcResponse *resp) {
    (void)user;
    if (req->cmd_id == UsbCartCmd_GetCardInfo) cmdUsbCartGetCardInfo(req, resp);
    else if (req->cmd_id == UsbCartCmd_ReadCard) cmdUsbCartReadCard(req, resp);
    else resp->rc = MAKERESULT(11, 221);
}
static void usbcartReadThreadFunc(void *arg) {
    (void)arg;
    IpcServer srv;
    Result rc = ipcServerInit(&srv, USBCART_FS_SERVICE_NAME, usbcartReadHandler, NULL);
    if (R_FAILED(rc)) { logLine("usbcart: read service registration failed: 0x%x", rc); return; }
    while (true) {
        rc = ipcServerProcess(&srv, UINT64_MAX);
        if (R_FAILED(rc)) { logLine("usbcart: read service error: 0x%x", rc); svcSleepThread(10000000); }
    }
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    mutexInit(&g_lock);
    mutexInit(&g_log_lock);
    mutexInit(&g_game_scan_lock);
    /* hekate records an unsupported-FS fallback before launching the selected NAND. */
    FILE *boot_status = fopen(USBCART_BOOT_STATUS_PATH, "rb");
    if (boot_status) {
        char prefix[13] = {0};
        fread(prefix, 1, 12, boot_status);
        fclose(boot_status);
        g_firmware_unsupported = !strncmp(prefix, "UNSUPPORTED:", 12);
        g_boot_disabled = !strncmp(prefix, "DISABLED:", 9);
    }
    mkdir("sdmc:/atmosphere/logs", 0777);
    Result log_rc = threadCreate(&g_log_thread, logThreadFunc, NULL, NULL, 0x4000, 0x3B, -2);
    if (R_SUCCEEDED(log_rc)) threadStart(&g_log_thread);
    logLine("cm_usb starting (protocol %u, hos %u.%u.%u)", CM_PROTOCOL_VERSION, HOSVER_MAJOR(hosversionGet()), HOSVER_MINOR(hosversionGet()), HOSVER_MICRO(hosversionGet()));

    /* Drives may have changed while the console was off: start with a fresh game list. */
    remove(GAMES_CACHE_PATH);
    remove(USBCART_GAMES_CACHE_PATH);
    remove("sdmc:/config/usbcart/sd_games_cache.txt");
    /* No virtual card survives a reboot (auto-mount re-inserts it once the drive is up). */
    remove("sdmc:" USBCART_LAYOUT_PATH);

    /* Read-write: CartMount only writes its own cartmount_cache/ folder (unpacked solid NSZ/XCZ). */
    usbHsFsSetFileSystemMountFlags(UsbHsFsMountFlags_None);
    usbHsFsSetPopulateCallback(onUsbChange, NULL);
    Result rc = usbHsFsInitialize(0);
    if (R_FAILED(rc)) logLine("usbHsFsInitialize failed: 0x%x", rc);

    threadCreate(&g_awake_thread, awakeThreadFunc, NULL, NULL, 0x2000, 0x3B, -2);
    threadStart(&g_awake_thread);

    usbcartIsEmummc();
    if (g_firmware_unsupported) usbcartSetMessage(USBCART_UNSUPPORTED_FS_MESSAGE);
    else if (g_boot_disabled) usbcartSetMessage(USBCART_BOOT_DISABLED_MESSAGE);
    if (!g_firmware_unsupported && !g_boot_disabled) usbcartLoadKeys(); /* SD reads stay outside g_lock. */
    Result read_rc = threadCreate(&g_usbcart_read_thread, usbcartReadThreadFunc, NULL, NULL, 0x8000, 0x2c, -2);
    if (R_SUCCEEDED(read_rc)) threadStart(&g_usbcart_read_thread);
    usbcartStartAutoMount();
    usbcartStartSleepWatch();
    usbcartStartFsStatus();

    IpcServer srv;
    rc = ipcServerInit(&srv, CM_USB_SERVICE_NAME, handler, NULL);
    if (R_FAILED(rc)) {
        logLine("service registration failed: 0x%x", rc);
        diagAbortWithResult(rc);
    }
    srv.session_closed = usbcartMountSessionClosed;

    while (true) {
        rc = ipcServerProcess(&srv, UINT64_MAX);
        usbcartProcessQueuedMount();
        if (R_FAILED(rc)) {
            logLine("ipc loop error: 0x%x", rc);
            svcSleepThread(10000000ULL);
        }
    }

    ipcServerExit(&srv);
    usbHsFsExit();
    return 0;
}
