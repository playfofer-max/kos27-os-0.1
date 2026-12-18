
#ifndef KOS27_BT_H
#define KOS27_BT_H

#define BT_MAX_DEVS 12
typedef struct {
    char mac[24];
    char name[44];
    int  connected;
    int  paired;
} BtDev;

static pthread_mutex_t g_bt_mtx = PTHREAD_MUTEX_INITIALIZER;
static BtDev g_bt_devs[BT_MAX_DEVS];
static int   g_bt_cnt       = 0;
static int   g_bt_sel       = 0;
static int   g_bt_busy      = 0;
static int   g_bt_connected = 0;
static char  g_bt_cur_name[44] = "";
static char  g_bt_status[96]   = "\315\340\346\354\350\362\345 \253\317\356\350\361\352 \363\361\362\360\356\351\361\362\342\273 \344\353\377 \357\356\350\361\352\340 Bluetooth (\355\340\363\370\355\350\352\350, \354\373\370\374, \352\356\353\356\355\352\340).";

static void bt_refresh_list_locked(BtDev out[BT_MAX_DEVS], int* out_cnt, int* out_conn, char out_name[44]) {
    memset(out, 0, sizeof(BtDev) * BT_MAX_DEVS);
    *out_cnt = 0; *out_conn = 0; out_name[0] = 0;
    if (g_headless) {
        *out_cnt = 2;
        strcpy(out[0].mac, "AA:BB:CC:11:22:33"); strcpy(out[0].name, "JBL Tune 510BT"); out[0].connected = 1; out[0].paired = 1;
        strcpy(out[1].mac, "DD:EE:FF:44:55:66"); strcpy(out[1].name, "Logitech BT Mouse"); out[1].connected = 0; out[1].paired = 0;
        *out_conn = 1; strcpy(out_name, "JBL Tune 510BT");
        return;
    }
    /* Read connected MACs first */
    char conn_macs[12][24]; int cm_cnt = 0;
    FILE* fc = popen("bluetoothctl devices Connected 2>/dev/null", "r");
    if (fc) {
        char ln[160];
        while (fgets(ln, sizeof(ln), fc) && cm_cnt < 12) {
            if (strncmp(ln, "Device ", 7) == 0 && strlen(ln) >= 24) {
                snprintf(conn_macs[cm_cnt], 24, "%.17s", ln + 7);
                cm_cnt++;
            }
        }
        pclose(fc);
    }
    FILE* fp = popen("bluetoothctl devices 2>/dev/null", "r");
    if (fp) {
        char ln[192];
        while (fgets(ln, sizeof(ln), fp) && *out_cnt < BT_MAX_DEVS) {
            size_t l = strlen(ln); while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l]=0;
            if (strncmp(ln, "Device ", 7) != 0 || l < 25) continue;
            char mac[24]; snprintf(mac, sizeof(mac), "%.17s", ln + 7);
            const char* nm = (l > 25) ? (ln + 25) : mac;
            BtDev* d = &out[(*out_cnt)++];
            snprintf(d->mac, sizeof(d->mac), "%.22s", mac);
            utf8_to_cp1251(nm, d->name, sizeof(d->name));
            for (int i = 0; i < cm_cnt; i++) {
                if (strcasecmp(conn_macs[i], mac) == 0) {
                    d->connected = 1; d->paired = 1;
                    *out_conn = 1; snprintf(out_name, 44, "%.42s", d->name);
                }
            }
        }
        pclose(fp);
    }
}

static void* bt_scan_thread(void* arg) {
    (void)arg;
    if (!g_headless) {
        (void)system("rfkill unblock bluetooth >/dev/null 2>&1; bluetoothctl power on >/dev/null 2>&1; bluetoothctl --timeout 6 scan on >/dev/null 2>&1");
    } else {
        usleep(20000);
    }
    BtDev tmp[BT_MAX_DEVS]; int cnt = 0, conn = 0; char cname[44] = "";
    bt_refresh_list_locked(tmp, &cnt, &conn, cname);
    pthread_mutex_lock(&g_bt_mtx);
    memcpy(g_bt_devs, tmp, sizeof(tmp)); g_bt_cnt = cnt; if (g_bt_sel >= cnt) g_bt_sel = 0;
    g_bt_connected = conn; snprintf(g_bt_cur_name, sizeof(g_bt_cur_name), "%.42s", cname);
    if (cnt > 0 && conn) snprintf(g_bt_status, sizeof(g_bt_status), "\317\356\344\352\353\376\367\345\355\356: %.42s", cname);
    else if (cnt > 0) snprintf(g_bt_status, sizeof(g_bt_status), "\315\340\351\344\345\355\356 \363\361\362\360\356\351\361\362\342: %d. \302\373\341\345\360\350\362\345 \350 \355\340\346\354\350\362\345 \253\317\356\344\352\353\376\367\350\362\374\273.", cnt);
    else strcpy(g_bt_status, "\323\361\362\360\356\351\361\362\342\340 \355\345 \355\340\351\344\345\355\373. \302\352\353\376\367\350\362\345 \360\345\346\350\354 \357\356\350\361\352\340 \355\340 \355\340\363\370\355\350\352\340\365/\354\373\370\352\345.");
    g_bt_busy = 0; kos_request_redraw();
    pthread_mutex_unlock(&g_bt_mtx);
    return NULL;
}

typedef struct { char mac[24]; int action; /* 0=connect, 1=disconnect, 2=remove */ } BtOpArgs;

static void* bt_op_thread(void* varg) {
    BtOpArgs* a = (BtOpArgs*)varg;
    int ok = 1;
    int mac_ok = 1;
    for (int k = 0; a->mac[k]; k++) {
        char ch = a->mac[k];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'F') || (ch >= 'a' && ch <= 'f') || ch == ':')) { mac_ok = 0; break; }
    }
    if (!mac_ok) ok = 0;
    else if (!g_headless) {
        char cmd[256];
        if (a->action == 0) {
            snprintf(cmd, sizeof(cmd),
                "bluetoothctl power on >/dev/null 2>&1; "
                "bluetoothctl pair %s >/dev/null 2>&1; "
                "bluetoothctl trust %s >/dev/null 2>&1; "
                "bluetoothctl connect %s >/dev/null 2>&1", a->mac, a->mac, a->mac);
            ok = (system(cmd) == 0);
        } else if (a->action == 1) {
            snprintf(cmd, sizeof(cmd), "bluetoothctl disconnect %s >/dev/null 2>&1", a->mac);
            ok = (system(cmd) == 0);
        } else {
            snprintf(cmd, sizeof(cmd), "bluetoothctl remove %s >/dev/null 2>&1", a->mac);
            ok = (system(cmd) == 0);
        }
    }
    int act = a->action; free(a);
    BtDev tmp[BT_MAX_DEVS]; int cnt = 0, conn = 0; char cname[44] = "";
    bt_refresh_list_locked(tmp, &cnt, &conn, cname);
    pthread_mutex_lock(&g_bt_mtx);
    memcpy(g_bt_devs, tmp, sizeof(tmp)); g_bt_cnt = cnt; if (g_bt_sel >= cnt) g_bt_sel = 0;
    g_bt_connected = conn; snprintf(g_bt_cur_name, sizeof(g_bt_cur_name), "%.42s", cname);
    if (act == 0) {
        if (ok || conn) { strcpy(g_bt_status, "\323\361\362\360\356\351\361\362\342\356 Bluetooth \357\356\344\352\353\376\367\345\355\356!"); play_sound_async("connect"); }
        else { strcpy(g_bt_status, "\315\345 \363\344\340\353\356\361\374 \357\356\344\352\353\376\367\350\362\374\361\377. \302\352\353\376\367\350\362\345 \361\356\357\360\377\346\345\355\350\345 \355\340 \363\361\362\360\356\351\361\362\342\345."); play_sound_async("error"); }
    } else if (act == 1) {
        strcpy(g_bt_status, "\323\361\362\360\356\351\361\362\342\356 \356\362\352\353\376\367\345\355\356."); play_sound_async("click");
    } else {
        strcpy(g_bt_status, "\323\361\362\360\356\351\361\362\342\356 \363\344\340\353\345\355\356 \350\347 \361\357\350\361\352\340."); play_sound_async("click");
    }
    g_bt_busy = 0; kos_request_redraw();
    pthread_mutex_unlock(&g_bt_mtx);
    return NULL;
}

static void bt_start_scan(void) {
    pthread_mutex_lock(&g_bt_mtx);
    if (g_bt_busy) { pthread_mutex_unlock(&g_bt_mtx); return; }
    g_bt_busy = 1; strcpy(g_bt_status, "\317\356\350\361\352 \363\361\362\360\356\351\361\362\342 Bluetooth (6 \361\345\352)...");
    pthread_mutex_unlock(&g_bt_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, bt_scan_thread, NULL) == 0) pthread_detach(th);
    else { pthread_mutex_lock(&g_bt_mtx); g_bt_busy = 0; pthread_mutex_unlock(&g_bt_mtx); }
}

static void bt_start_op(int action) {
    pthread_mutex_lock(&g_bt_mtx);
    if (g_bt_busy || g_bt_cnt <= 0 || g_bt_sel >= g_bt_cnt) { pthread_mutex_unlock(&g_bt_mtx); return; }
    g_bt_busy = 1;
    strcpy(g_bt_status, action == 0 ? "\317\356\344\352\353\376\367\345\355\350\345 Bluetooth..." : (action == 1 ? "\316\362\352\353\376\367\345\355\350\345..." : "\323\344\340\353\345\355\350\345..."));
    BtOpArgs* a = (BtOpArgs*)calloc(1, sizeof(BtOpArgs));
    if (!a) { g_bt_busy = 0; pthread_mutex_unlock(&g_bt_mtx); return; }
    snprintf(a->mac, sizeof(a->mac), "%.22s", g_bt_devs[g_bt_sel].mac);
    a->action = action;
    pthread_mutex_unlock(&g_bt_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, bt_op_thread, a) == 0) pthread_detach(th);
    else { free(a); pthread_mutex_lock(&g_bt_mtx); g_bt_busy = 0; pthread_mutex_unlock(&g_bt_mtx); }
}

#endif
