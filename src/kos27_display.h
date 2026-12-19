#ifndef KOS27_DISPLAY_H
#define KOS27_DISPLAY_H

#define DISP_MAX_PORTS 6
typedef struct {
    char conn[24];     /* e.g. HDMI-A-1, VGA-1, eDP-1 */
    char type[16];     /* HDMI, VGA, DP, LAPTOP */
    int  connected;
    char max_mode[20]; /* e.g. 1920x1080, 2560x1440, 3840x2160 */
} DispPort;

static pthread_mutex_t g_disp_mtx = PTHREAD_MUTEX_INITIALIZER;
static DispPort g_disp_ports[DISP_MAX_PORTS];
static int  g_disp_cnt      = 0;
static int  g_disp_scanning = 0;
static int  g_disp_busy     = 0;
static int  g_disp_mode     = 0; /* 0=auto, 1=external, 2=mirror, 3=laptop */
static int  g_disp_res      = 0; /* 0=auto, 1=1280x720, 2=1600x900, 3=1920x1080, 4=2560x1440, 5=3840x2160 */
static int  g_disp_audio    = 0; /* 0=pch, 1=hdmi */
static char g_disp_status[96] = "\302\373\341\345\360\350\362\345 \360\340\347\360\345\370\345\355\350\345 (1600x900 / Full HD / 2K) \350 \355\340\346\354\350\362\345 \253\317\360\350\354\345\355\350\362\374\273.";

static const char* DISP_MODE_KEYS[4]   = { "auto", "external", "mirror", "laptop" };
static const char* DISP_MODE_LABELS[4] = {
    "\300\342\362\356 (\314\340\352\361.)",
    "\322\356\353\374\352\356 HDMI/VGA",
    "\304\363\341\353\350\360\356\342\340\362\374",
    "\322\356\353\374\352\356 \355\356\363\362\341\363\352"
};

static const char* DISP_RES_KEYS[6]   = { "auto", "1600x900", "1920x1080", "2560x1440", "3840x2160", "1280x720" };
static const char* DISP_RES_LABELS[6] = {
    "\320\356\344\355\356\345 1366x768 (1:1)",
    "1600x900 (HD+ \327\270\362\352\356)",
    "1920x1080 (Full HD)",
    "2560x1440 (2K QHD)",
    "3840x2160 (4K UHD)",
    "1280x720 (HD \310\343\360\373)"
};

static void disp_load_cfg(void) {
    FILE* f = fopen("/var/lib/kos27/display.conf", "r");
    if (!f) return;
    char ln[128];
    while (fgets(ln, sizeof(ln), f)) {
        size_t l = strlen(ln);
        while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r'||ln[l-1]==' ')) ln[--l] = 0;
        char* eq = strchr(ln, '=');
        if (!eq) continue;
        *eq++ = 0;
        if (*eq == '"' || *eq == '\'') eq++;
        size_t vl = strlen(eq);
        if (vl > 0 && (eq[vl-1] == '"' || eq[vl-1] == '\'')) eq[--vl] = 0;
        if (strcmp(ln, "DISP_MODE") == 0) {
            for (int i = 0; i < 4; i++) if (strcmp(eq, DISP_MODE_KEYS[i]) == 0) g_disp_mode = i;
        } else if (strcmp(ln, "DISP_RES") == 0) {
            for (int i = 0; i < 6; i++) if (strcmp(eq, DISP_RES_KEYS[i]) == 0) g_disp_res = i;
        } else if (strcmp(ln, "DISP_AUDIO") == 0) {
            if (strcmp(eq, "hdmi") == 0) g_disp_audio = 1;
            else if (strcmp(eq, "pch") == 0) g_disp_audio = 0;
        }
    }
    fclose(f);
}

static void* disp_scan_thread(void* arg) {
    (void)arg;
    DispPort tmp[DISP_MAX_PORTS];
    int cnt = 0;
    memset(tmp, 0, sizeof(tmp));
    FILE* fp = popen("/usr/local/bin/kos27-display.sh status 2>/dev/null", "re");
    if (fp) {
        char ln[160];
        while (fgets(ln, sizeof(ln), fp) && cnt < DISP_MAX_PORTS) {
            size_t l = strlen(ln); while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l]=0;
            char* p1 = strchr(ln, '|'); if (!p1) continue; *p1++ = 0;
            char* p2 = strchr(p1, '|'); if (!p2) continue; *p2++ = 0;
            char* p3 = strchr(p2, '|'); if (!p3) continue; *p3++ = 0;
            DispPort* dp = &tmp[cnt++];
            snprintf(dp->conn, sizeof(dp->conn), "%.22s", ln);
            snprintf(dp->type, sizeof(dp->type), "%.14s", p1);
            dp->connected = (strcmp(p2, "connected") == 0) ? 1 : 0;
            snprintf(dp->max_mode, sizeof(dp->max_mode), "%.18s", p3[0] ? p3 : "-");
        }
        pclose(fp);
    }
    pthread_mutex_lock(&g_disp_mtx);
    memcpy(g_disp_ports, tmp, sizeof(tmp));
    g_disp_cnt = cnt;
    g_disp_scanning = 0;
    kos_request_redraw();
    pthread_mutex_unlock(&g_disp_mtx);
    return NULL;
}

static void disp_scan_ports(void) {
    pthread_mutex_lock(&g_disp_mtx);
    if (g_headless) {
        g_disp_cnt = 3;
        strcpy(g_disp_ports[0].conn, "eDP-1");    strcpy(g_disp_ports[0].type, "LAPTOP"); g_disp_ports[0].connected = 1; strcpy(g_disp_ports[0].max_mode, "1366x768");
        strcpy(g_disp_ports[1].conn, "HDMI-A-1"); strcpy(g_disp_ports[1].type, "HDMI");   g_disp_ports[1].connected = 1; strcpy(g_disp_ports[1].max_mode, "3840x2160");
        strcpy(g_disp_ports[2].conn, "VGA-1");    strcpy(g_disp_ports[2].type, "VGA");    g_disp_ports[2].connected = 1; strcpy(g_disp_ports[2].max_mode, "1920x1080");
        pthread_mutex_unlock(&g_disp_mtx);
        return;
    }
    if (g_disp_scanning) { pthread_mutex_unlock(&g_disp_mtx); return; }
    g_disp_scanning = 1;
    pthread_mutex_unlock(&g_disp_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, disp_scan_thread, NULL) == 0) pthread_detach(th);
    else { pthread_mutex_lock(&g_disp_mtx); g_disp_scanning = 0; pthread_mutex_unlock(&g_disp_mtx); }
}

typedef struct { int mode, res, audio; } DispApplyArgs;
static _Atomic int g_disp_need_fb_recheck = 0;

static void* disp_apply_thread(void* varg) {
    DispApplyArgs* a = (DispApplyArgs*)varg;
    char out[128] = "OK";
    if (!g_headless) {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); dup2(pfd[1], 2); close(pfd[1]);
                execl("/usr/local/bin/kos27-display.sh", "kos27-display.sh", "apply-drm",
                      DISP_MODE_KEYS[a->mode % 4], DISP_RES_KEYS[a->res % 6],
                      a->audio ? "hdmi" : "pch", (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                ssize_t n = read(pfd[0], out, sizeof(out) - 1);
                if (n > 0) out[n] = 0;
                close(pfd[0]);
                int st = 0; waitpid(pid, &st, 0);
            } else {
                close(pfd[0]); close(pfd[1]);
            }
        }
    }
    int mode = a->mode, res = a->res, audio = a->audio;
    free(a);
    pthread_mutex_lock(&g_disp_mtx);
    g_disp_busy = 0;
    if (strncmp(out, "NOEXT", 5) == 0) {
        snprintf(g_disp_status, sizeof(g_disp_status), "HDMI/VGA \355\345 \357\356\344\352\353\376\367\270\355 \227 \356\361\362\340\342\353\345\355 \375\352\360\340\355 \355\356\363\362\341\363\352\340 (\347\340\371\350\362\340).");
        play_sound_async("error");
    } else {
        snprintf(g_disp_status, sizeof(g_disp_status), "\317\360\350\354\345\355\345\355\356: %s | %s | \307\342\363\352: %s",
                 DISP_MODE_LABELS[mode % 4], DISP_RES_LABELS[res % 6], audio ? "HDMI" : "PCH");
        play_sound_async("notify");
    }
    pthread_mutex_unlock(&g_disp_mtx);
    if (!g_headless && g_x11_mode) {
        pid_t xpid = fork();
        if (xpid == 0) {
            int dn = open("/dev/null", O_RDWR | O_CLOEXEC);
            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); close(dn); }
            execl("/usr/local/bin/kos27-display.sh", "kos27-display.sh", "apply-xrandr", (char*)NULL);
            _exit(127);
        } else if (xpid > 0) {
            int st = 0; waitpid(xpid, &st, 0);
        }
    }
    g_disp_need_fb_recheck = 1;
    kos_request_redraw();
    disp_scan_ports();
    return NULL;
}

static void disp_apply_now(void) {
    pthread_mutex_lock(&g_disp_mtx);
    if (g_disp_busy) { pthread_mutex_unlock(&g_disp_mtx); return; }
    g_disp_busy = 1;
    strcpy(g_disp_status, "\317\360\350\354\345\355\345\355\350\345 \360\345\346\350\354\340 HDMI / VGA...");
    DispApplyArgs* a = (DispApplyArgs*)calloc(1, sizeof(DispApplyArgs));
    if (!a) { g_disp_busy = 0; pthread_mutex_unlock(&g_disp_mtx); return; }
    a->mode = g_disp_mode; a->res = g_disp_res; a->audio = g_disp_audio;
    pthread_mutex_unlock(&g_disp_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, disp_apply_thread, a) == 0) pthread_detach(th);
    else { free(a); pthread_mutex_lock(&g_disp_mtx); g_disp_busy = 0; pthread_mutex_unlock(&g_disp_mtx); }
}

static void disp_switch_audio_quick(int to_hdmi) {
    g_disp_audio = to_hdmi ? 1 : 0;
    if (!g_headless) {
        char* av[] = { "/usr/local/bin/kos27-display.sh", "audio", g_disp_audio ? "hdmi" : "pch", NULL };
        spawn_detached(av);
    }
    pthread_mutex_lock(&g_disp_mtx);
    snprintf(g_disp_status, sizeof(g_disp_status),
             g_disp_audio ? "\300\363\344\350\356\342\373\365\356\344 \357\345\360\345\352\353\376\367\270\355 \355\340 HDMI (\322\302 / \354\356\355\350\362\356\360)."
                          : "\300\363\344\350\356\342\373\365\356\344 \357\345\360\345\352\353\376\367\270\355 \355\340 \344\350\355\340\354\350\352\350 \355\356\363\362\341\363\352\340 (PCH).");
    pthread_mutex_unlock(&g_disp_mtx);
    play_sound_async("ding");
    kos_request_redraw();
}

#endif
