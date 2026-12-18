#ifndef KOS27_DIAG_H
#define KOS27_DIAG_H

#define DIAG_MAX_ITEMS 24

typedef struct {
    char code[16];
    char title[40];
    char detail[112];
    int  state; /* 0=OK, 1=WARN, 2=FAIL */
} DiagItem;

static pthread_mutex_t g_diag_mtx = PTHREAD_MUTEX_INITIALIZER;
static DiagItem g_diag_items[DIAG_MAX_ITEMS];
static int  g_diag_cnt      = 0;
static int  g_diag_sel      = 0;
static int  g_diag_scroll   = 0;
static int  g_diag_busy     = 0;
static int  g_diag_saving   = 0;
static int  g_diag_ok_cnt   = 0;
static int  g_diag_warn_cnt = 0;
static int  g_diag_fail_cnt = 0;
static int  g_diag_has_run  = 0;
static char g_diag_status[192] = "\315\340\346\354\350\362\345 \253\317\360\356\342\345\360\350\362\374 \361\355\356\342\340\273 \344\353\377 \340\342\362\356\354\340\362\350\367\345\361\352\356\351 \344\350\340\343\355\356\361\362\350\352\350 KOS27.";

static void* diag_run_thread(void* varg) {
    int do_fix = *(int*)varg;
    free(varg);

    DiagItem* tmp = (DiagItem*)calloc(DIAG_MAX_ITEMS, sizeof(DiagItem));
    int cnt = 0, ok_c = 0, warn_c = 0, fail_c = 0;
    char fix_note[64] = "";

    if (tmp && g_headless) {
        static const char* DEMO[8][4] = {
            {"OK",   "CPU",     "\317\360\356\366\345\361\361\356\360 \350 \362\345\354\357\345\360\340\362\363\360\340",  "Intel Core i5-5200U (4 \377\344\360., 2500 MHz, 49C)"},
            {"OK",   "RAM",     "\316\357\345\360\340\362\350\342\355\340\377 \357\340\354\377\362\374",       "11480 MB \361\342\356\341. \350\347 12288 MB (/tmp=tmpfs)"},
            {"OK",   "DISK",    "\304\350\361\352 C: \350 \360\340\347\344\345\353\373",        "\321\342\356\341\356\344\355\356 482000 MB \350\347 498000 MB (resize=OK)"},
            {"OK",   "GPU3D",   "3D-\343\360\340\364\350\352\340 (Mesa/Vulkan)", "DRI \340\352\362\350\342\345\355 (i915, Vulkan=ANV, VA-API=i965)"},
            {"OK",   "AUDIO",   "\307\342\363\352 (PCH / HDMI / PA)",   "\312\340\360\362\340=1, PulseAudio=analog-stereo"},
            {"OK",   "SOUNDS",  "\314\363\347\373\352\340 \363\361\362\340\355\356\342\352\350 \350 \347\342\363\352\350", "7/7 WAV, setup_music.m4a (5033 KB)"},
            {"WARN", "NET",     "\321\345\362\374 \350 Wi-Fi",             "\315\345\362 \357\356\344\352\353\376\367\345\355\350\377 (NM=\340\352\362\350\342\345\355)"},
            {"OK",   "KOSRAR",  "\300\360\365\350\342\340\362\356\360 \350 \364\340\351\353\373 (PIL)",  "7z unrar unzip zip tar zstd PIL=OK"}
        };
        for (int i = 0; i < 8; i++) {
            tmp[cnt].state = (strcmp(DEMO[i][0], "OK") == 0) ? 0 : ((strcmp(DEMO[i][0], "WARN") == 0) ? 1 : 2);
            if (tmp[cnt].state == 0) ok_c++; else if (tmp[cnt].state == 1) warn_c++; else fail_c++;
            snprintf(tmp[cnt].code, sizeof(tmp[cnt].code), "%.14s", DEMO[i][1]);
            snprintf(tmp[cnt].title, sizeof(tmp[cnt].title), "%.38s", DEMO[i][2]);
            snprintf(tmp[cnt].detail, sizeof(tmp[cnt].detail), "%.108s", DEMO[i][3]);
            cnt++;
        }
        if (do_fix) snprintf(fix_note, sizeof(fix_note), "audio, rfkill, cache");
    } else if (tmp) {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_WRONLY | O_CLOEXEC); if (dn >= 0) { dup2(dn, 2); close(dn); }
                if (do_fix) execl("/usr/local/bin/kos27-check.sh", "kos27-check.sh", "--pipe", "--fix", (char*)NULL);
                else        execl("/usr/local/bin/kos27-check.sh", "kos27-check.sh", "--pipe", (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) {
                    char ln[320];
                    while (fgets(ln, sizeof(ln), fp)) {
                        size_t l = strlen(ln);
                        while (l > 0 && (ln[l-1] == '\n' || ln[l-1] == '\r')) ln[--l] = 0;
                        if (strncmp(ln, "SUM|", 4) == 0) {
                            char* p = strrchr(ln, '|');
                            if (p && p[1]) snprintf(fix_note, sizeof(fix_note), "%.60s", p + 1);
                            continue;
                        }
                        if (cnt >= DIAG_MAX_ITEMS) continue;
                        char* p1 = strchr(ln, '|'); if (!p1) continue; *p1++ = 0;
                        char* p2 = strchr(p1, '|'); if (!p2) continue; *p2++ = 0;
                        char* p3 = strchr(p2, '|'); if (!p3) continue; *p3++ = 0;
                        DiagItem* it = &tmp[cnt++];
                        if (strcmp(ln, "OK") == 0)        { it->state = 0; ok_c++; }
                        else if (strcmp(ln, "WARN") == 0) { it->state = 1; warn_c++; }
                        else                              { it->state = 2; fail_c++; }
                        snprintf(it->code, sizeof(it->code), "%.14s", p1);
                        utf8_to_cp1251(p2, it->title, (int)sizeof(it->title));
                        utf8_to_cp1251(p3, it->detail, (int)sizeof(it->detail));
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0; waitpid(pid, &st, 0);
            } else {
                close(pfd[0]); close(pfd[1]);
            }
        }
    }

    pthread_mutex_lock(&g_diag_mtx);
    if (tmp) {
        memcpy(g_diag_items, tmp, sizeof(DiagItem) * (size_t)cnt);
        free(tmp);
    }
    g_diag_cnt      = cnt;
    g_diag_ok_cnt   = ok_c;
    g_diag_warn_cnt = warn_c;
    g_diag_fail_cnt = fail_c;
    g_diag_has_run  = 1;
    if (g_diag_sel >= cnt) g_diag_sel = 0;
    if (g_diag_scroll >= cnt) g_diag_scroll = 0;
    g_diag_busy = 0;
    if (cnt == 0) {
        strcpy(g_diag_status, "\315\345 \363\344\340\353\356\361\374 \347\340\357\363\361\362\350\362\374 /usr/local/bin/kos27-check.sh.");
        play_sound_async("error");
    } else if (do_fix) {
        snprintf(g_diag_status, sizeof(g_diag_status),
                 "\300\342\362\356\350\361\357\360\340\342\353\345\355\350\345 (%.40s). OK:%d \317\320\305\304.:%d \316\330\310\301.:%d",
                 fix_note[0] ? fix_note : "OK", ok_c, warn_c, fail_c);
        show_toast("\317\360\356\342\345\360\352\340 \361\350\361\362\345\354\373: \340\342\362\356\350\361\357\360\340\342\353\345\355\350\345 \342\373\357\356\353\355\345\355\356!", 3);
        play_sound_async("notify");
    } else if (fail_c > 0) {
        snprintf(g_diag_status, sizeof(g_diag_status),
                 "\316\341\355\340\360\363\346\345\355\356 \356\370\350\341\356\352: %d! \317\356\357\360\356\341\363\351\362\345 \253\300\342\362\356\350\361\357\360\340\342\353\345\355\350\345\273.", fail_c);
        play_sound_async("error");
    } else {
        snprintf(g_diag_status, sizeof(g_diag_status),
                 "\317\360\356\342\345\360\352\340 \347\340\342\345\360\370\345\355\340: %d \316\312, %d \357\360\345\344., %d \356\370\350\341.", ok_c, warn_c, fail_c);
        play_sound_async("ding");
    }
    pthread_mutex_unlock(&g_diag_mtx);
    kos_request_redraw();
    return NULL;
}

static void diag_start(int do_fix) {
    pthread_mutex_lock(&g_diag_mtx);
    if (g_diag_busy) { pthread_mutex_unlock(&g_diag_mtx); return; }
    int* arg = (int*)calloc(1, sizeof(int));
    if (!arg) { pthread_mutex_unlock(&g_diag_mtx); return; }
    *arg = do_fix;
    g_diag_busy = 1;
    strcpy(g_diag_status, do_fix
        ? "\302\373\357\356\353\355\377\345\362\361\377 \340\342\362\356\350\361\357\360\340\342\353\345\355\350\345 \350 \357\356\342\362\356\360\355\340\377 \357\360\356\342\345\360\352\340..."
        : "\310\344\270\362 \340\342\362\356\354\340\362\350\367\345\361\352\340\377 \357\360\356\342\345\360\352\340 \342\361\345\365 \363\347\353\356\342 KOS27...");
    pthread_mutex_unlock(&g_diag_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, diag_run_thread, arg) == 0) pthread_detach(th);
    else {
        free(arg);
        pthread_mutex_lock(&g_diag_mtx);
        g_diag_busy = 0;
        strcpy(g_diag_status, "\316\370\350\341\352\340 \361\356\347\344\340\355\350\377 \357\356\362\356\352\340 \357\360\356\342\345\360\352\350.");
        pthread_mutex_unlock(&g_diag_mtx);
    }
    kos_request_redraw();
}

static void* diag_save_thread(void* arg) {
    (void)arg;
    int ok = 0;
    if (g_headless) {
        ok = 1;
    } else {
        pid_t pid = fork();
        if (pid == 0) {
            int dn = open("/dev/null", O_RDWR | O_CLOEXEC);
            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); close(dn); }
            execl("/usr/local/bin/kos27-check.sh", "kos27-check.sh", "--save",
                  "/var/lib/kos27/drive_c/Diag_Report.txt", (char*)NULL);
            _exit(127);
        } else if (pid > 0) {
            int st = 0;
            if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
        }
    }
    pthread_mutex_lock(&g_diag_mtx);
    g_diag_saving = 0;
    if (ok) {
        strcpy(g_diag_status, "\316\362\367\270\362 \361\356\365\360\340\355\270\355 \342 C:\\\\Diag_Report.txt!");
        show_toast("\321\356\365\360\340\355\270\355 \356\362\367\270\362: C:\\\\Diag_Report.txt", 4);
        play_sound_async("notify");
    } else {
        strcpy(g_diag_status, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 \356\362\367\270\362\340 C:\\\\Diag_Report.txt.");
        play_sound_async("error");
    }
    pthread_mutex_unlock(&g_diag_mtx);
    kos_request_redraw();
    return NULL;
}

static void diag_save_report(void) {
    pthread_mutex_lock(&g_diag_mtx);
    if (g_diag_saving) { pthread_mutex_unlock(&g_diag_mtx); return; }
    g_diag_saving = 1;
    pthread_mutex_unlock(&g_diag_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, diag_save_thread, NULL) == 0) pthread_detach(th);
    else { pthread_mutex_lock(&g_diag_mtx); g_diag_saving = 0; pthread_mutex_unlock(&g_diag_mtx); }
}

#endif
