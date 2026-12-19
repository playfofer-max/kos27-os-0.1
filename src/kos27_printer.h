#ifndef KOS27_PRINTER_H
#define KOS27_PRINTER_H

#define PRN_MAX_ROWS 8
typedef struct {
    int  is_queue;
    char id[64];
    char desc[112];
} PrnRow;

static pthread_mutex_t g_prn_mtx = PTHREAD_MUTEX_INITIALIZER;
static PrnRow g_prn_rows[PRN_MAX_ROWS];
static int  g_prn_cnt     = 0;
static int  g_prn_cups_ok = 0;
static int  g_prn_drv_ok  = 0;
static int  g_prn_usb_ok  = 0;
static int  g_prn_jobs    = 0;
static int  g_prn_busy    = 0;
static char g_prn_def[64]     = "";
static char g_prn_status[144] = "\317\356\344\352\353\376\367\350\362\345 Panasonic KX-MB1500 \357\356 USB \350 \355\340\346\354\350\362\345 \253\315\340\351\362\350 \350 \355\340\361\362\360\356\350\362\374\273.";

static void* prn_status_thread(void* arg) {
    int keep_status = (arg != NULL);
    PrnRow tmp[PRN_MAX_ROWS];
    memset(tmp, 0, sizeof(tmp));
    int cnt = 0, cups_ok = 0, drv_ok = 0, usb_ok = 0, jobs = 0;
    char def_p[64] = "", sum_cp[144] = "";

    if (g_headless) {
        cups_ok = 1; drv_ok = 1; usb_ok = 1; jobs = 0;
        strcpy(def_p, "Panasonic_KX_MB1500");
        strcpy(sum_cp, "\303\356\362\356\342 \352 \357\345\367\340\362\350: Panasonic_KX_MB1500 (\344\360\340\351\342\345\360 mccgdi OK)");
        cnt = 2;
        tmp[0].is_queue = 0; strcpy(tmp[0].id, "usb://Panasonic/KX-MB1500"); strcpy(tmp[0].desc, "Panasonic KX-MB1500 (USB 04da)");
        tmp[1].is_queue = 1; strcpy(tmp[1].id, "Panasonic_KX_MB1500");       strcpy(tmp[1].desc, "\316\367\345\360\345\344\374 \340\352\362\350\342\355\340 (\357\356 \363\354\356\353\367\340\355\350\376, A4 600 DPI)");
    } else {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_WRONLY | O_CLOEXEC);
                if (dn >= 0) { dup2(dn, 2); close(dn); }
                execl("/usr/local/bin/kos27-printer.sh", "kos27-printer.sh", "status", (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) {
                    char ln[320];
                    while (fgets(ln, sizeof(ln), fp)) {
                        size_t l = strlen(ln);
                        while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l] = 0;
                        if (strncmp(ln, "META|", 5) == 0) {
                            char* p1 = strchr(ln + 5, '|'); if (!p1) continue; *p1++ = 0;
                            char* p2 = strchr(p1, '|');     if (!p2) continue; *p2++ = 0;
                            char* p3 = strchr(p2, '|');     if (!p3) continue; *p3++ = 0;
                            char* p4 = strchr(p3, '|');     if (!p4) continue; *p4++ = 0;
                            char* p5 = strchr(p4, '|');     if (!p5) continue; *p5++ = 0;
                            cups_ok = atoi(ln + 5);
                            drv_ok  = atoi(p1);
                            usb_ok  = atoi(p2);
                            snprintf(def_p, sizeof(def_p), "%.60s", p3);
                            jobs = atoi(p4);
                            utf8_to_cp1251(p5, sum_cp, (int)sizeof(sum_cp));
                        } else if ((strncmp(ln, "DEV|", 4) == 0 || strncmp(ln, "QUEUE|", 6) == 0) && cnt < PRN_MAX_ROWS) {
                            int isq = (ln[0] == 'Q');
                            char* rest = ln + (isq ? 6 : 4);
                            char* p1 = strchr(rest, '|'); if (!p1) continue; *p1++ = 0;
                            tmp[cnt].is_queue = isq;
                            snprintf(tmp[cnt].id, sizeof(tmp[cnt].id), "%.60s", rest);
                            utf8_to_cp1251(p1, tmp[cnt].desc, (int)sizeof(tmp[cnt].desc));
                            cnt++;
                        }
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0; waitpid(pid, &st, 0);
            } else { close(pfd[0]); close(pfd[1]); }
        }
    }

    pthread_mutex_lock(&g_prn_mtx);
    memcpy(g_prn_rows, tmp, sizeof(tmp));
    g_prn_cnt     = cnt;
    g_prn_cups_ok = cups_ok;
    g_prn_drv_ok  = drv_ok;
    g_prn_usb_ok  = usb_ok;
    g_prn_jobs    = jobs;
    snprintf(g_prn_def, sizeof(g_prn_def), "%.60s", def_p);
    if (!keep_status && sum_cp[0]) snprintf(g_prn_status, sizeof(g_prn_status), "%.140s", sum_cp);
    g_prn_busy = 0;
    pthread_mutex_unlock(&g_prn_mtx);
    kos_request_redraw();
    return NULL;
}

static void prn_refresh_ex(int keep_status) {
    pthread_mutex_lock(&g_prn_mtx);
    if (g_prn_busy) { pthread_mutex_unlock(&g_prn_mtx); show_toast("\317\360\350\355\362\345\360 \363\346\345 \347\340\355\377\362, \357\356\344\356\346\344\350\362\345 \347\340\342\345\360\370\345\355\350\377 \347\340\344\340\367\350...", 3); play_sound_async("error"); return; }
    g_prn_busy = 1;
    pthread_mutex_unlock(&g_prn_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, prn_status_thread, keep_status ? (void*)1 : NULL) == 0) pthread_detach(th);
    else { pthread_mutex_lock(&g_prn_mtx); g_prn_busy = 0; pthread_mutex_unlock(&g_prn_mtx); }
}
static void prn_refresh(void) { prn_refresh_ex(0); }

typedef struct { char cmd[32]; char arg[280]; } PrnActArgs;

static void* prn_action_thread(void* varg) {
    PrnActArgs* a = (PrnActArgs*)varg;
    char out[256] = "";
    int ok = 0;

    if (g_headless) {
        usleep(30000);
        ok = 1;
        snprintf(out, sizeof(out), "OK|\312\356\354\340\355\344\340 \342\373\357\356\353\355\345\355\340: %.32s", a->cmd);
    } else {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_WRONLY | O_CLOEXEC);
                if (dn >= 0) { dup2(dn, 2); close(dn); }
                if (a->arg[0]) execl("/usr/local/bin/kos27-printer.sh", "kos27-printer.sh", a->cmd, a->arg, (char*)NULL);
                else           execl("/usr/local/bin/kos27-printer.sh", "kos27-printer.sh", a->cmd, (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) {
                    char ln[256];
                    while (fgets(ln, sizeof(ln), fp)) {
                        size_t l = strlen(ln);
                        while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l] = 0;
                        if (ln[0]) snprintf(out, sizeof(out), "%.250s", ln);
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0;
                if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
            } else { close(pfd[0]); close(pfd[1]); }
        }
    }
    int was_scan = (strcmp(a->cmd, "scan") == 0);
    free(a);

    const char* msg_raw = out;
    if (strncmp(out, "OK|", 3) == 0) { msg_raw = out + 3; ok = 1; }
    else if (strncmp(out, "WARN|", 5) == 0) { msg_raw = out + 5; }
    else if (strncmp(out, "ERR|", 4) == 0) { msg_raw = out + 4; ok = 0; }
    char msg_cp[144];
    if (msg_raw[0]) utf8_to_cp1251(msg_raw, msg_cp, (int)sizeof(msg_cp));
    else strcpy(msg_cp, ok ? "\316\357\345\360\340\366\350\377 \357\345\367\340\362\350 \342\373\357\356\353\355\345\355\340!" : "\316\370\350\341\352\340 \356\357\345\360\340\366\350\350 \357\360\350\355\362\345\360\340.");

    pthread_mutex_lock(&g_prn_mtx);
    snprintf(g_prn_status, sizeof(g_prn_status), "%.140s", msg_cp);
    g_prn_busy = 0;
    pthread_mutex_unlock(&g_prn_mtx);
    if (ok && was_scan) g_need_fm_refresh = 1;
    show_toast(msg_cp, 4);
    play_sound_async(ok ? "ding" : "error");
    kos_request_redraw();
    if (!g_headless) prn_refresh_ex(1);
    return NULL;
}

static void prn_run_action(const char* cmd, const char* arg, const char* wait_msg) {
    pthread_mutex_lock(&g_prn_mtx);
    if (g_prn_busy) { pthread_mutex_unlock(&g_prn_mtx); return; }
    PrnActArgs* a = (PrnActArgs*)calloc(1, sizeof(PrnActArgs));
    if (!a) { pthread_mutex_unlock(&g_prn_mtx); return; }
    snprintf(a->cmd, sizeof(a->cmd), "%.30s", cmd);
    if (arg && arg[0]) snprintf(a->arg, sizeof(a->arg), "%.276s", arg);
    g_prn_busy = 1;
    snprintf(g_prn_status, sizeof(g_prn_status), "%.140s", wait_msg ? wait_msg : "\302\373\357\356\353\355\345\355\350\345 \356\357\345\360\340\366\350\350 \357\360\350\355\362\345\360\340...");
    pthread_mutex_unlock(&g_prn_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, prn_action_thread, a) == 0) pthread_detach(th);
    else { free(a); pthread_mutex_lock(&g_prn_mtx); g_prn_busy = 0; pthread_mutex_unlock(&g_prn_mtx); }
    kos_request_redraw();
}

static void prn_print_file(const char* full_path) {
    if (!full_path || !full_path[0]) return;
    prn_run_action("print", full_path, "\317\356\344\343\356\362\356\342\352\340 A4 \350 \356\362\357\360\340\342\352\340 \355\340 Panasonic KX-MB1500...");
}

#endif
