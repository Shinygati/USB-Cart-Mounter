/* Scans belong to cm_usb, so unloading the overlay never cancels them.
 * Only the worker touches the drive; the control queue copies a short status.
 * Temporary cache files become visible only after a complete, unchanged scan. */
static Mutex g_game_scan_lock;
static Thread g_game_scan_thread;
static bool g_game_scan_thread_open;
static u32 g_game_scan_epoch;
static bool g_game_scan_restart;
static UsbCartGameScanStatus g_game_scan = { .version = 1 };

static UsbCartGameScanStatus usbcartGameScanStatus(void) {
    mutexLock(&g_game_scan_lock);
    UsbCartGameScanStatus status = g_game_scan;
    mutexUnlock(&g_game_scan_lock);
    return status;
}

/* Serialize cache invalidation with publication. USB callbacks only enqueue
 * invalidation; they never enter this lock or touch the SD filesystem. */
static void usbcartInvalidateUsbGamesCache(void) {
    mutexLock(&g_game_scan_lock);
    const bool owned = (g_game_scan.state == UsbCartScan_Running || g_game_scan.state == UsbCartScan_Complete) &&
        !g_game_scan.sd_source &&
        __atomic_load_n(&g_game_scan_epoch, __ATOMIC_ACQUIRE) == __atomic_load_n(&g_scan_usb_epoch, __ATOMIC_ACQUIRE);
    if (!owned) remove(USBCART_GAMES_CACHE_PATH);
    mutexUnlock(&g_game_scan_lock);
}

static bool usbcartScanBaseGame(const char *name) {
    if (strstr(name, "[UPD]") || strstr(name, "[DLC]")) return false;
    for (const char *p = strchr(name, '['); p; p = strchr(p + 1, '[')) {
        u64 id = 0;
        u32 i;
        for (i = 0; i < 16 && p[1 + i]; i++) {
            char c = p[1 + i];
            int h = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (h < 0) break;
            id = (id << 4) | (u64)h;
        }
        if (i == 16 && p[17] == ']') return (id & 0xFFF) == 0;
    }
    return true;
}

typedef struct {
    FILE *cache;
    UsbCartImageFile image;
    u32 files;
    u32 epoch;
    bool sd_source;
} UsbCartScanWork;

static bool usbcartScanDriveChanged(const UsbCartScanWork *work) {
    return !work->sd_source && work->epoch != __atomic_load_n(&g_scan_usb_epoch, __ATOMIC_ACQUIRE);
}

static int usbcartScanWalk(UsbCartScanWork *work, const char *folder, u32 depth) {
    if (depth > 8 || work->files >= 1000) return 0;
    if (usbcartScanDriveChanged(work)) { errno = EIO; return -1; }
    DIR *dir = opendir(folder);
    if (!dir) return -1;
    int result = 0;
    struct dirent *entry;
    while (work->files < 1000) {
        errno = 0;
        entry = readdir(dir);
        if (!entry) { if (errno) result = -1; break; }
        const char *name = entry->d_name;
        if (!strcmp(name, ".") || !strcmp(name, "..") || strpbrk(name, "\r\n\t")) continue;
        if (!strcasecmp(name, "cartmount_cache") || !strcasecmp(name, "System Volume Information") || !strcasecmp(name, "$RECYCLE.BIN")) continue;
        if (usbcartScanDriveChanged(work)) { errno = EIO; result = -1; break; }
        char path[CM_PATH_MAX];
        int written = snprintf(path, sizeof(path), "%s%s%s", folder, folder[strlen(folder) - 1] == '/' ? "" : "/", name);
        if (written < 0 || (size_t)written >= sizeof(path)) continue;
        struct stat st;
        if (stat(path, &st) != 0) continue;
        UsbCartImageName image_name;
        const bool image = usbcartImageName(name, &image_name);
        if (S_ISDIR(st.st_mode) && !image) {
            if (usbcartScanWalk(work, path, depth + 1) != 0) { result = -1; break; }
            continue;
        }
        if (!image || (image_name.split && image_name.index) || !usbcartScanBaseGame(name)) continue;
        u64 size = st.st_size;
        if (image_name.split || S_ISDIR(st.st_mode)) {
            if (usbcartImageFileOpen(&work->image, path) != 0) continue;
            size = work->image.size;
            usbcartImageFileClose(&work->image);
        }
        if (fprintf(work->cache, "%llu\t%s\n", (unsigned long long)size, path) < 0) { result = -1; break; }
        work->files++;
    }
    closedir(dir);
    return result;
}

static void usbcartGameScanWorker(void *arg) {
  for (;;) {
    const bool sd_source = (uintptr_t)arg != 0;
    const char *cache = sd_source ? "sdmc:/config/usbcart/sd_games_cache.txt" : USBCART_GAMES_CACHE_PATH;
    const char *temp = sd_source ? "sdmc:/config/usbcart/sd_games_cache.txt.scan" : USBCART_GAMES_CACHE_PATH ".scan";
    Result rc = 0;
    UsbCartScanWork *work = calloc(1, sizeof(*work));
    bool mounted = false, unsupported = false;
    UsbHsFsDevice devices[16];
    u32 count = 0;
    if (!work) { rc = MAKERESULT(Module_Libnx, LibnxError_OutOfMemory); goto done; }
    work->sd_source = sd_source;
    work->image.first_fd = work->image.active_fd = -1;
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/usbcart", 0777);
    remove(cache);
    if (!sd_source) {
        /* Bound discovery only. A PC/charging cable never supplies a filesystem.
         * Directory traversal stays unbounded once a drive is mounted; later
         * arrivals invalidate this empty result and are picked up by the UI. */
        for (u32 poll = 0; ; poll++) {
            count = usbHsFsListMountedDevices(devices, 16);
            if (count || poll == 40) break;
            svcSleepThread(250000000);
        }
        if (!count) logLine("game scan: no USB filesystem after discovery wait");
        work->epoch = __atomic_load_n(&g_scan_usb_epoch, __ATOMIC_ACQUIRE);
        __atomic_store_n(&g_game_scan_epoch, work->epoch, __ATOMIC_RELEASE);
        for (u32 i = 0; i < count; i++) {
            const bool supported = devices[i].fs_type >= UsbHsFsDeviceFileSystemType_FAT12 && devices[i].fs_type <= UsbHsFsDeviceFileSystemType_EXT4;
            mounted |= supported;
            unsupported |= !supported;
        }
    }
    work->cache = fopen(temp, "w");
    if (!work->cache) { rc = CM_RESULT(CmUsbErr_WriteFailed); goto done; }
    if (fprintf(work->cache, "USBCART-GAMES 3 mounted=%u unsupported=%u\n", mounted, unsupported) < 0) {
        rc = CM_RESULT(CmUsbErr_WriteFailed); goto done;
    }
    if (sd_source) {
        if (usbcartScanWalk(work, "sdmc:/games", 0) != 0) rc = CM_RESULT(CmUsbErr_DirFailed);
    } else {
        for (u32 i = 0; i < count && R_SUCCEEDED(rc); i++) {
            if (devices[i].fs_type < UsbHsFsDeviceFileSystemType_FAT12 || devices[i].fs_type > UsbHsFsDeviceFileSystemType_EXT4) continue;
            char root[40];
            snprintf(root, sizeof(root), "%s/", devices[i].name);
            if (usbcartScanWalk(work, root, 0) != 0) rc = CM_RESULT(CmUsbErr_DirFailed);
        }
    }
    if (usbcartScanDriveChanged(work)) rc = CM_RESULT(CmUsbErr_NoDevice);
    if (fclose(work->cache) != 0 && R_SUCCEEDED(rc)) rc = CM_RESULT(CmUsbErr_WriteFailed);
    work->cache = NULL;
    if (usbcartScanDriveChanged(work)) rc = CM_RESULT(CmUsbErr_NoDevice);
done:
    if (work && work->cache) fclose(work->cache);
    mutexLock(&g_game_scan_lock);
    /* Publication and delayed USB invalidation share this short SD-only
     * critical section. Cleanup cannot delete a newly published current list. */
    if (R_SUCCEEDED(rc)) {
        if (usbcartScanDriveChanged(work)) rc = CM_RESULT(CmUsbErr_NoDevice);
        else if (rename(temp, cache) != 0) rc = CM_RESULT(CmUsbErr_WriteFailed);
        if (usbcartScanDriveChanged(work)) { remove(cache); rc = CM_RESULT(CmUsbErr_NoDevice); }
    }
    const bool restart = g_game_scan_restart;
    g_game_scan_restart = false;
    g_game_scan.files = work ? work->files : 0;
    g_game_scan.result = rc;
    g_game_scan.state = restart ? UsbCartScan_Running : R_SUCCEEDED(rc) ? UsbCartScan_Complete : UsbCartScan_Failed;
    mutexUnlock(&g_game_scan_lock);
    if (R_FAILED(rc)) remove(temp);
    logLine("game scan: %s, %u image(s), result 0x%x", sd_source ? "MicroSD" : "USB", work ? work->files : 0, rc);
    free(work);
    if (!restart) break;
  }
}

static void cmdStartGameScan(const IpcRequest *req, IpcResponse *resp) {
    u32 flags;
    if (req->data_size < sizeof(flags)) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    memcpy(&flags, req->data, sizeof(flags));
    if (flags & ~(UsbCartScan_SourceSd | UsbCartScan_Force)) { resp->rc = CM_RESULT(CmUsbErr_BadArg); return; }
    const u32 sd_source = (flags & UsbCartScan_SourceSd) != 0;
    mutexLock(&g_game_scan_lock);
    if (g_game_scan.state == UsbCartScan_Running) {
        if (g_game_scan.sd_source != sd_source) resp->rc = CM_RESULT(CmUsbErr_FsFailed);
        else if (flags & UsbCartScan_Force) g_game_scan_restart = true;
        mutexUnlock(&g_game_scan_lock);
        return;
    }
    mutexUnlock(&g_game_scan_lock);
    if (g_game_scan_thread_open) {
        threadWaitForExit(&g_game_scan_thread);
        threadClose(&g_game_scan_thread);
        g_game_scan_thread_open = false;
    }
    if (!(flags & UsbCartScan_Force)) {
        const char *path = sd_source ? "sdmc:/config/usbcart/sd_games_cache.txt" : USBCART_GAMES_CACHE_PATH;
        FILE *cache = fopen(path, "r");
        if (cache) {
            char header[96];
            unsigned mounted, unsupported;
            const bool valid = fgets(header, sizeof(header), cache) &&
                sscanf(header, "USBCART-GAMES 3 mounted=%u unsupported=%u", &mounted, &unsupported) == 2;
            fclose(cache);
            if (valid) {
                mutexLock(&g_game_scan_lock);
                g_game_scan = (UsbCartGameScanStatus){ .version = 1, .state = UsbCartScan_Complete, .sd_source = sd_source };
                mutexUnlock(&g_game_scan_lock);
                return;
            }
        }
    }
    mutexLock(&g_game_scan_lock);
    g_game_scan = (UsbCartGameScanStatus){ .version = 1, .state = UsbCartScan_Running, .sd_source = sd_source };
    mutexUnlock(&g_game_scan_lock);
    Result rc = threadCreate(&g_game_scan_thread, usbcartGameScanWorker, (void *)(uintptr_t)sd_source, NULL, 0x20000, 0x3B, -2);
    if (R_SUCCEEDED(rc)) {
        g_game_scan_thread_open = true;
        rc = threadStart(&g_game_scan_thread);
        if (R_FAILED(rc)) { threadClose(&g_game_scan_thread); g_game_scan_thread_open = false; }
    }
    if (R_FAILED(rc)) {
        mutexLock(&g_game_scan_lock);
        g_game_scan.state = UsbCartScan_Failed; g_game_scan.result = rc;
        mutexUnlock(&g_game_scan_lock);
    }
    resp->rc = rc;
}

static void cmdGetGameScan(IpcResponse *resp) {
    const UsbCartGameScanStatus status = usbcartGameScanStatus();
    ipcRespondData(resp, &status, sizeof(status));
}
