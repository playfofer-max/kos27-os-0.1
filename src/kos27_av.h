#ifndef KOS27_AV_H
#define KOS27_AV_H

#define AV_MAX_ITEMS 48
typedef struct {
    int  state;        /* 0=CLEAN, 1=WARN, 2=INFECTED */
    char rel[80];      /* CP1251 display path */
    char raw_rel[160]; /* UTF-8 relative path on USB */
    char sha256[68];
    char detail[96];
} AvItem;

static pthread_mutex_t g_av_mtx = PTHREAD_MUTEX_INITIALIZER;
static AvItem g_av_items[AV_MAX_ITEMS];
static int  g_av_cnt      = 0;
static int  g_av_sel      = 0;
static int  g_av_scroll   = 0;
static int  g_av_busy     = 0;
static int  g_av_infected = 0;
static int  g_av_warns    = 0;
static int  g_av_vt_cnt   = 0;
static int  g_av_prog_cur = 0;
static int  g_av_prog_tot = 0;
static _Atomic pid_t g_av_pid = -1;
static char g_av_target_dir[180] = "";
static char g_av_target_lbl[64]  = "\324\353\345\370\352\340 / \307\340\343\360\363\347\352\350";
static char g_av_vt_key[80]      = "";
static char g_av_status[144]     = "\302\361\362\340\342\374\362\345 \364\353\345\370\352\363 \350\353\350 \355\340\346\354\350\362\345 \253\321\352\340\355\350\360\356\342\340\362\374\273 \344\353\377 \357\360\356\342\345\360\352\350 VirusTotal.";

/* Automatic USB Insertion Prompt Modal (with "Проверить (VirusTotal)" & "Пропустить"!) */
static int  g_av_prompt_open   = 0;
static _Atomic int g_av_prompt_need_focus = 0;
static char g_av_prompt_letter = 'D';
static char g_av_prompt_dev[32]   = "";
static char g_av_prompt_mount[96] = "";
static char g_av_prompt_label[40] = "";
static uint64_t g_av_prompt_mb    = 0;

/* Known drives tracker so only NEWLY inserted USB flash drives trigger the popup! */
static char g_av_known_devs[8][32];
static int  g_av_known_cnt    = 0;
static int  g_av_known_inited = 0;

static void av_load_vt_key(void) {
    char p[180]; snprintf(p, sizeof(p), "%s/vt_api_key.txt", KOS_DRIVE_C);
    FILE* f = fopen(p, "r");
    if (!f) return;
    char buf[96] = "";
    if (fgets(buf, sizeof(buf), f)) {
        size_t l = strlen(buf);
        while (l > 0 && (buf[l-1]=='\n'||buf[l-1]=='\r'||buf[l-1]==' ')) buf[--l]=0;
        pthread_mutex_lock(&g_av_mtx);
        snprintf(g_av_vt_key, sizeof(g_av_vt_key), "%.72s", buf);
        pthread_mutex_unlock(&g_av_mtx);
    }
    fclose(f);
}

static void av_save_vt_key(void) {
    mkdir(KOS_DRIVE_C, 0755);
    char p[180]; snprintf(p, sizeof(p), "%s/vt_api_key.txt", KOS_DRIVE_C);
    char kbuf[80];
    pthread_mutex_lock(&g_av_mtx);
    snprintf(kbuf, sizeof(kbuf), "%.72s", g_av_vt_key);
    pthread_mutex_unlock(&g_av_mtx);
    char tp[200]; snprintf(tp, sizeof(tp), "%.176s.tmp", p);
    int fd = open(tp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    FILE* f = (fd >= 0) ? fdopen(fd, "w") : NULL;
    if (!f && fd >= 0) { close(fd); unlink(tp); }
    int ok = 0;
    if (f) {
        int w_ok = (fprintf(f, "%s\n", kbuf) > 0);
        int fl = fflush(f);
        int sy = (w_ok && fl == 0) ? fdatasync(fileno(f)) : -1;
        int cl = fclose(f);
        if (w_ok && fl == 0 && sy == 0 && cl == 0 && rename(tp, p) == 0) ok = 1;
        else unlink(tp);
    }
    pthread_mutex_lock(&g_av_mtx);
    if (ok) strcpy(g_av_status, kbuf[0] ? "API-\352\353\376\367 VirusTotal \361\356\365\360\340\355\270\355 \342 C:\\vt_api_key.txt!" : "API-\352\353\376\367 \356\367\350\371\345\355 (\353\356\352\340\353\374\355\373\351 + \341\360\340\363\347\345\360\355\373\351 \360\345\346\350\354 VT).");
    else    strcpy(g_av_status, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 vt_api_key.txt!");
    pthread_mutex_unlock(&g_av_mtx);
    play_sound_async(ok ? "ding" : "error");
    kos_request_redraw();
}

static void av_cancel_scan(void) {
    pid_t p = g_av_pid;
    if (p > 0) {
        kill(p, SIGTERM);
    }
    pthread_mutex_lock(&g_av_mtx);
    if (g_av_busy) {
        strcpy(g_av_status, "\317\360\356\342\345\360\352\340 \357\360\356\357\363\371\345\355\340 / \356\361\362\340\355\356\342\353\345\355\340 \357\356\353\374\347\356\342\340\362\345\353\345\354.");
    }
    pthread_mutex_unlock(&g_av_mtx);
    play_sound_async("click");
    kos_request_redraw();
}

typedef struct { char dir[180]; char key[80]; } AvScanArgs;

static void* av_scan_thread(void* varg) {
    AvScanArgs* a = (AvScanArgs*)varg;
    AvItem* tmp = (AvItem*)calloc(AV_MAX_ITEMS, sizeof(AvItem));
    int cnt = 0, inf = 0, wrn = 0, vtc = 0, cancelled = 0;
    char mode_msg[96] = "";

    if (tmp && g_headless) {
        usleep(40000);
        cnt = 2;
        tmp[0].state = 0; strcpy(tmp[0].rel, "Referat.pdf"); strcpy(tmp[0].raw_rel, "Referat.pdf");
        strcpy(tmp[0].sha256, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
        strcpy(tmp[0].detail, "VirusTotal: \367\350\361\362\356 (0/72)");
        tmp[1].state = 0; strcpy(tmp[1].rel, "Setup_Game.exe"); strcpy(tmp[1].raw_rel, "Setup_Game.exe");
        strcpy(tmp[1].sha256, "275a021bbfb6489e54d471899f7db9d1663fc695ec2fe2a2c4538aabf651fd0f");
        strcpy(tmp[1].detail, "VirusTotal: \367\350\361\362\356 (0/72)");
        vtc = 2;
        strcpy(mode_msg, "VirusTotal API v3");
    } else if (tmp) {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_WRONLY | O_CLOEXEC);
                if (dn >= 0) { dup2(dn, 2); close(dn); }
                if (a->key[0]) execlp("python3", "python3", "/usr/local/bin/kos27-av.py", "scan", a->dir, a->key, (char*)NULL);
                else           execlp("python3", "python3", "/usr/local/bin/kos27-av.py", "scan", a->dir, (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                g_av_pid = pid;
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) {
                    char ln[512];
                    while (fgets(ln, sizeof(ln), fp)) {
                        size_t l = strlen(ln);
                        while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l]=0;
                        if (strncmp(ln, "PROG|", 5) == 0) {
                            char* p1 = strchr(ln + 5, '|');
                            char* p2 = p1 ? strchr(p1 + 1, '|') : NULL;
                            if (p1 && p2) {
                                *p1 = 0; *p2 = 0;
                                int cur_n = atoi(ln + 5), tot_n = atoi(p1 + 1);
                                char fcp[64]; utf8_to_cp1251(p2 + 1, fcp, (int)sizeof(fcp));
                                pthread_mutex_lock(&g_av_mtx);
                                g_av_prog_cur = cur_n; g_av_prog_tot = tot_n;
                                snprintf(g_av_status, sizeof(g_av_status), "\317\360\356\342\345\360\352\340 (%d/%d): %.56s", cur_n, tot_n, fcp);
                                pthread_mutex_unlock(&g_av_mtx);
                                kos_request_redraw();
                            }
                        } else if (strncmp(ln, "ITEM|", 5) == 0 && cnt < AV_MAX_ITEMS) {
                            char* p1 = strchr(ln + 5, '|'); if (!p1) continue; *p1++ = 0;
                            char* p2 = strchr(p1, '|');     if (!p2) continue; *p2++ = 0;
                            char* p3 = strchr(p2, '|');     if (!p3) continue; *p3++ = 0;
                            AvItem* it = &tmp[cnt++];
                            if (strcmp(ln + 5, "INFECTED") == 0) { it->state = 2; inf++; }
                            else if (strcmp(ln + 5, "WARN") == 0) { it->state = 1; wrn++; }
                            else { it->state = 0; }
                            snprintf(it->raw_rel, sizeof(it->raw_rel), "%.156s", p1);
                            utf8_to_cp1251(p1, it->rel, (int)sizeof(it->rel));
                            snprintf(it->sha256, sizeof(it->sha256), "%.64s", p2);
                            utf8_to_cp1251(p3, it->detail, (int)sizeof(it->detail));
                            /* Live incremental single-item update (zero O(N^2) full-array copies!) */
                            pthread_mutex_lock(&g_av_mtx);
                            g_av_items[cnt - 1] = *it;
                            g_av_cnt = cnt; g_av_infected = inf; g_av_warns = wrn;
                            pthread_mutex_unlock(&g_av_mtx);
                            kos_request_redraw();
                        } else if (strncmp(ln, "SUM|", 4) == 0) {
                            char* p1 = strchr(ln + 4, '|');
                            char* p2 = p1 ? strchr(p1 + 1, '|') : NULL;
                            char* p3 = p2 ? strchr(p2 + 1, '|') : NULL;
                            char* p4 = p3 ? strchr(p3 + 1, '|') : NULL;
                            if (p3 && p4) {
                                vtc = atoi(p3 + 1);
                                utf8_to_cp1251(p4 + 1, mode_msg, (int)sizeof(mode_msg));
                            }
                        }
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0;
                if (waitpid(pid, &st, 0) > 0 && WIFSIGNALED(st)) cancelled = 1;
                g_av_pid = -1;
            } else { close(pfd[0]); close(pfd[1]); }
        }
    }
    free(a);

    pthread_mutex_lock(&g_av_mtx);
    if (tmp) {
        memcpy(g_av_items, tmp, sizeof(AvItem) * (size_t)cnt);
        free(tmp);
    }
    g_av_cnt = cnt; g_av_infected = inf; g_av_warns = wrn; g_av_vt_cnt = vtc;
    if (g_av_sel >= cnt) g_av_sel = 0;
    if (g_av_scroll >= cnt) g_av_scroll = 0;
    g_av_busy = 0;
    if (cancelled) {
        strcpy(g_av_status, "\317\360\356\342\345\360\352\340 \357\360\356\357\363\371\345\355\340 \357\356\353\374\347\356\342\340\362\345\353\345\354. \324\353\345\370\352\340 \343\356\362\356\342\340 \352 \360\340\341\356\362\345.");
    } else if (inf > 0) {
        snprintf(g_av_status, sizeof(g_av_status), "\302\315\310\314\300\315\310\305! \315\340\351\344\345\355\356 \363\343\360\356\347: %d! \315\340\346\354\350\362\345 \253\302 \352\340\360\340\355\362\350\355\273!", inf);
        show_toast("\300\315\322\310\302\310\320\323\321: \316\341\355\340\360\363\346\345\355\340 \363\343\360\356\347\340 \355\340 USB!", 5);
        play_sound_async("error");
    } else if (wrn > 0) {
        snprintf(g_av_status, sizeof(g_av_status), "\317\360\356\342\345\360\345\355\356: %d, \357\356\344\356\347\360\350\362\345\353\374\355\373\365: %d | %.56s", cnt, wrn, mode_msg);
        play_sound_async("notify");
    } else {
        snprintf(g_av_status, sizeof(g_av_status), "\323\343\360\356\347 \355\345 \356\341\355\340\360\363\346\345\355\356! (\324\340\351\353\356\342: %d | %.56s)", cnt, mode_msg[0] ? mode_msg : "OK");
        play_sound_async("ding");
    }
    pthread_mutex_unlock(&g_av_mtx);
    kos_request_redraw();
    return NULL;
}

static void av_start_scan(const char* dir, const char* label) {
    if (!dir || !dir[0]) return;
    pthread_mutex_lock(&g_av_mtx); int has_k = (g_av_vt_key[0] != 0); pthread_mutex_unlock(&g_av_mtx);
    if (!has_k) av_load_vt_key();
    pthread_mutex_lock(&g_av_mtx);
    if (g_av_busy) { pthread_mutex_unlock(&g_av_mtx); return; }
    AvScanArgs* a = (AvScanArgs*)calloc(1, sizeof(AvScanArgs));
    if (!a) { pthread_mutex_unlock(&g_av_mtx); return; }
    snprintf(g_av_target_dir, sizeof(g_av_target_dir), "%.176s", dir);
    snprintf(g_av_target_lbl, sizeof(g_av_target_lbl), "%.60s", label ? label : dir);
    snprintf(a->dir, sizeof(a->dir), "%.176s", dir);
    snprintf(a->key, sizeof(a->key), "%.76s", g_av_vt_key);
    g_av_cnt = 0; g_av_sel = 0; g_av_scroll = 0;
    g_av_infected = 0; g_av_warns = 0; g_av_vt_cnt = 0;
    g_av_prog_cur = 0; g_av_prog_tot = 0;
    g_av_busy = 1;
    snprintf(g_av_status, sizeof(g_av_status), "\307\340\357\363\361\352 \357\360\356\342\345\360\352\350 %.40s (VirusTotal)...", g_av_target_lbl);
    pthread_mutex_unlock(&g_av_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, av_scan_thread, a) == 0) pthread_detach(th);
    else { free(a); pthread_mutex_lock(&g_av_mtx); g_av_busy = 0; pthread_mutex_unlock(&g_av_mtx); }
    kos_request_redraw();
}

typedef struct { char full[360]; int idx; } AvQuarArgs;
static void* av_quarantine_thread(void* varg) {
    AvQuarArgs* qa = (AvQuarArgs*)varg;
    int ok = 0;
    char out[192] = "";
    if (g_headless) { ok = 1; }
    else {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_RDWR | O_CLOEXEC); if (dn >= 0) { dup2(dn,0); dup2(dn,2); close(dn); }
                execlp("python3", "python3", "/usr/local/bin/kos27-av.py", "quarantine", qa->full, (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                ssize_t nr = read(pfd[0], out, sizeof(out) - 1);
                if (nr > 0) out[nr] = 0;
                close(pfd[0]);
                int st = 0;
                if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
            } else { close(pfd[0]); close(pfd[1]); }
        }
    }
    int idx = qa->idx; free(qa);
    size_t ol = strlen(out); while (ol > 0 && (out[ol-1]=='\n'||out[ol-1]=='\r')) out[--ol] = 0;
    pthread_mutex_lock(&g_av_mtx);
    g_av_busy = 0;
    if (ok) {
        if (idx >= 0 && idx < g_av_cnt) {
            int prev_st = g_av_items[idx].state;
            g_av_items[idx].state = 0;
            strcpy(g_av_items[idx].detail, "\316\301\305\307\302\320\305\306\305\315\316: \357\345\360\345\354\345\371\345\355\356 \342 \352\340\360\340\355\362\350\355 (chmod 000)");
            if (prev_st == 2 && g_av_infected > 0) g_av_infected--;
            else if (prev_st == 1 && g_av_warns > 0) g_av_warns--;
        }
        strcpy(g_av_status, "\324\340\351\353 \350\347\356\353\350\360\356\342\340\355 \342 \352\340\360\340\355\362\350\355 (/var/lib/kos27/quarantine).");
        pthread_mutex_unlock(&g_av_mtx);
        g_need_fm_refresh = 1;
        show_toast("\300\355\362\350\342\350\360\363\361: \364\340\351\353 \357\356\354\345\371\270\355 \342 \352\340\360\340\355\362\350\355!", 4);
        play_sound_async("notify");
    } else {
        const char* er = (strncmp(out, "ERR|", 4) == 0) ? (out + 4) : "";
        char ecp[112];
        if (er[0]) utf8_to_cp1251(er, ecp, (int)sizeof(ecp));
        else strcpy(ecp, "\315\345 \363\344\340\353\356\361\374 \357\345\360\345\354\345\361\362\350\362\374 \364\340\351\353 \342 \352\340\360\340\355\362\350\355 (\347\340\371\350\371\270\355 \356\362 \347\340\357\350\361\350?)");
        snprintf(g_av_status, sizeof(g_av_status), "%.110s", ecp);
        pthread_mutex_unlock(&g_av_mtx);
        show_toast(ecp, 4);
        play_sound_async("error");
    }
    kos_request_redraw();
    return NULL;
}

static void av_quarantine_selected(void) {
    pthread_mutex_lock(&g_av_mtx);
    if (g_av_busy || g_av_cnt <= 0 || g_av_sel < 0 || g_av_sel >= g_av_cnt) {
        pthread_mutex_unlock(&g_av_mtx); play_sound_async("error"); return;
    }
    AvQuarArgs* qa = (AvQuarArgs*)calloc(1, sizeof(AvQuarArgs));
    if (!qa) { pthread_mutex_unlock(&g_av_mtx); return; }
    snprintf(qa->full, sizeof(qa->full), "%.176s/%.156s", g_av_target_dir, g_av_items[g_av_sel].raw_rel);
    qa->idx = g_av_sel;
    g_av_busy = 1;
    strcpy(g_av_status, "\317\345\360\345\354\345\371\345\355\350\345 \364\340\351\353\340 \342 \352\340\360\340\355\362\350\355...");
    pthread_mutex_unlock(&g_av_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, av_quarantine_thread, qa) == 0) pthread_detach(th);
    else { free(qa); pthread_mutex_lock(&g_av_mtx); g_av_busy = 0; pthread_mutex_unlock(&g_av_mtx); }
    kos_request_redraw();
}

static void av_open_selected_in_vt(void) {
    char url[160] = "";
    pthread_mutex_lock(&g_av_mtx);
    if (g_av_cnt > 0 && g_av_sel < g_av_cnt && g_av_items[g_av_sel].sha256[0]) {
        snprintf(url, sizeof(url), "https://www.virustotal.com/gui/file/%.64s", g_av_items[g_av_sel].sha256);
    }
    pthread_mutex_unlock(&g_av_mtx);
    if (url[0]) launch_real_browser(url);
    else launch_real_browser("https://www.virustotal.com/gui/home/upload");
}

/* Called whenever ext_drives_scan_thread() finishes: detects NEWLY inserted USB flash drives! */
static void av_on_drives_updated(const ExtDrive* drives, int cnt) {
    if (g_headless || g_in_setup) return;
    pthread_mutex_lock(&g_av_mtx);
    if (!g_av_known_inited) {
        /* First boot baseline: record already-connected partitions without nagging */
        g_av_known_cnt = 0;
        for (int i = 0; i < cnt && g_av_known_cnt < 8; i++) {
            snprintf(g_av_known_devs[g_av_known_cnt++], 32, "%.30s", drives[i].dev);
        }
        g_av_known_inited = 1;
        pthread_mutex_unlock(&g_av_mtx);
        return;
    }
    /* Check if ANY drive in current list was not in known list -> newly plugged in USB! */
    int new_idx = -1;
    for (int i = 0; i < cnt; i++) {
        int found = 0;
        for (int k = 0; k < g_av_known_cnt; k++) {
            if (strcmp(g_av_known_devs[k], drives[i].dev) == 0) { found = 1; break; }
        }
        if (!found) { new_idx = i; break; }
    }
    /* Refresh known list to currently present drives (so unplug + replug prompts again!) */
    g_av_known_cnt = 0;
    for (int i = 0; i < cnt && g_av_known_cnt < 8; i++) {
        snprintf(g_av_known_devs[g_av_known_cnt++], 32, "%.30s", drives[i].dev);
    }
    if (new_idx >= 0 && !g_av_busy) {
        g_av_prompt_open   = 1;
        g_av_prompt_need_focus = 1;
        g_av_prompt_letter = drives[new_idx].letter;
        snprintf(g_av_prompt_dev,   sizeof(g_av_prompt_dev),   "%.30s", drives[new_idx].dev);
        snprintf(g_av_prompt_mount, sizeof(g_av_prompt_mount), "%.90s", drives[new_idx].mount);
        snprintf(g_av_prompt_label, sizeof(g_av_prompt_label), "%.36s", drives[new_idx].label);
        g_av_prompt_mb     = drives[new_idx].size_mb;
        play_sound_async("notify");
        kos_request_redraw();
    }
    pthread_mutex_unlock(&g_av_mtx);
}

static void av_usb_popup_rect(int* ox, int* oy, int* ow, int* oh) {
    *ow = 480; *oh = 216;
    *ox = (g_scr_w - *ow) / 2;
    *oy = (g_scr_h - 32 - *oh) / 2;
}

static void draw_av_usb_popup(void) {
    pthread_mutex_lock(&g_av_mtx);
    int is_open = g_av_prompt_open;
    char lt = g_av_prompt_letter;
    char lbl[40], dev[32]; uint64_t sz_mb = g_av_prompt_mb;
    snprintf(lbl, sizeof(lbl), "%.36s", g_av_prompt_label);
    snprintf(dev, sizeof(dev), "%.30s", g_av_prompt_dev);
    pthread_mutex_unlock(&g_av_mtx);
    if (!is_open) return;

    int x, y, w, h;
    av_usb_popup_rect(&x, &y, &w, &h);
    draw_soft_shadow(x, y, w, h);
    draw_bevel_box(x, y, w, h, C_FACE, 0);
    fill_hgrad(x + 4, y + 4, w - 8, 24, C_GREEN, C_TEAL);
    draw_text_bold(x + 12, y + 8, "KOS27 \300\355\362\350\342\350\360\363\361 \227 \317\356\344\352\353\376\367\345\355\340 USB-\364\353\345\370\352\340", C_WHITE, 0);

    draw_icon(x + 20, y + 44, ICON_AV);
    char s1[96], s2[96], szs[24];
    fmt_mb_ru(sz_mb, szs, sizeof(szs));
    snprintf(s1, sizeof(s1), "\316\341\355\340\360\363\346\345\355 \355\356\342\373\351 \344\350\361\352 (%c:): %.22s (%s)", lt, lbl, szs);
    snprintf(s2, sizeof(s2), "\323\361\362\360\356\351\361\362\342\356: %s  |  \317\360\356\342\345\360\352\340: SHA-256 + VirusTotal", dev);
    draw_text_bold(x + 66, y + 44, s1, C_NAVY, 0);
    draw_text(x + 66, y + 66, s2, C_MUTED, 0);

    draw_bevel_box(x + 18, y + 96, w - 36, 56, C_WHITE, 1);
    draw_text(x + 28, y + 106, "\317\360\356\342\345\360\350\362\374 \364\353\345\370\352\363 \355\340 \342\350\360\363\361\373 \367\345\360\345\347 VirusTotal \357\345\360\345\344 \360\340\341\356\362\356\351?", C_INK, 0);
    draw_text(x + 28, y + 128, "\302\373 \354\356\346\345\362\345 \347\340\357\363\361\362\350\362\374 \357\360\356\342\345\360\352\363 \361\345\351\367\340\361 \350\353\350 \355\340\346\340\362\374 \253\317\360\356\357\363\361\362\350\362\374\273.", C_MUTED, 0);

    draw_button(x + 18,      y + h - 42, 214, 28, "\317\360\356\342\345\360\350\362\374 (VirusTotal)");
    draw_button(x + 242,     y + h - 42, 118, 28, "\317\360\356\357\363\361\362\350\362\374");
    draw_button(x + w - 110, y + h - 42, 92,  28, "\316\362\352\360\373\362\374");
}

#endif
