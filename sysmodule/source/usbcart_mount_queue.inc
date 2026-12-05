/* Control-thread-only handoff from Manager. Do no drive I/O until its session
 * closes, after the NRO has torn down its UI and released other services. */
static Handle g_mount_queue_session;
static char g_mount_queue_path[CM_PATH_MAX];
static bool g_mount_queue_ready;

static void usbcartCancelQueuedMount(void) {
    g_mount_queue_session = 0;
    g_mount_queue_path[0] = 0;
    g_mount_queue_ready = false;
}

static void cmdUsbCartQueueInsert(const IpcRequest *req, IpcResponse *resp) {
    char path[CM_PATH_MAX];
    if (!req->session || !copyPathArg(req, 0, path, sizeof(path)) ||
        (!isUsbPath(path) && !usbcartSdGamesPath(path))) {
        resp->rc = CM_RESULT(CmUsbErr_BadArg);
        return;
    }
    if (g_mount_queue_path[0]) { resp->rc = CM_RESULT(UsbCartErr_MountPending); return; }
    if (g_boot_disabled) { resp->rc = CM_RESULT(UsbCartErr_BootDisabled); return; }
    if (g_firmware_unsupported) { resp->rc = CM_RESULT(UsbCartErr_Firmware); return; }
    snprintf(g_mount_queue_path, sizeof(g_mount_queue_path), "%s", path);
    g_mount_queue_session = req->session;
    g_mount_queue_ready = false;
    logLine("usbcart: mount queued until Manager closes: %s", path);
}

static void usbcartMountSessionClosed(void *user, Handle session) {
    (void)user;
    if (g_mount_queue_path[0] && session == g_mount_queue_session)
        g_mount_queue_ready = true;
}

static void usbcartProcessQueuedMount(void) {
    if (!g_mount_queue_ready) return;
    char path[CM_PATH_MAX];
    snprintf(path, sizeof(path), "%s", g_mount_queue_path);
    usbcartCancelQueuedMount();
    Result rc = usbcartInsertLockedChecked(path);
    if (R_FAILED(rc)) g_usbcart_status.last_result = rc;
    mutexUnlock(&g_lock);
    logLine("usbcart: Manager mount %s: %s (0x%x)", path, R_SUCCEEDED(rc) ? "inserted" : "failed", rc);
}
