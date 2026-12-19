#ifndef KOS27_KOSRAR_H
#define KOS27_KOSRAR_H

/* ---------------- Universal File Type Classification ---------------- */
static int has_ext_ci(const char* fn, const char* ext) {
    size_t fl = strlen(fn), el = strlen(ext);
    return (fl > el && strcasecmp(fn + fl - el, ext) == 0);
}

static int is_archive_ext(const char* fn) {
    return has_ext_ci(fn, ".zip") || has_ext_ci(fn, ".rar") || has_ext_ci(fn, ".7z") ||
           has_ext_ci(fn, ".tar") || has_ext_ci(fn, ".tgz") || has_ext_ci(fn, ".gz") ||
           has_ext_ci(fn, ".bz2") || has_ext_ci(fn, ".tbz2") || has_ext_ci(fn, ".xz") ||
           has_ext_ci(fn, ".txz") || has_ext_ci(fn, ".zst") || has_ext_ci(fn, ".cab") ||
           has_ext_ci(fn, ".iso") || has_ext_ci(fn, ".deb") || has_ext_ci(fn, ".apk");
}

static int is_image_ext(const char* fn) {
    return has_ext_ci(fn, ".bmp") || has_ext_ci(fn, ".png") || has_ext_ci(fn, ".jpg") ||
           has_ext_ci(fn, ".jpeg") || has_ext_ci(fn, ".gif") || has_ext_ci(fn, ".webp") ||
           has_ext_ci(fn, ".ico") || has_ext_ci(fn, ".tif") || has_ext_ci(fn, ".tiff") ||
           has_ext_ci(fn, ".tga") || has_ext_ci(fn, ".ppm");
}

static int is_web_pdf_ext(const char* fn) {
    return has_ext_ci(fn, ".pdf") || has_ext_ci(fn, ".html") || has_ext_ci(fn, ".htm") ||
           has_ext_ci(fn, ".svg") || has_ext_ci(fn, ".mhtml");
}

static int is_office_ext(const char* fn) {
    return has_ext_ci(fn, ".docx") || has_ext_ci(fn, ".xlsx") || has_ext_ci(fn, ".pptx") ||
           has_ext_ci(fn, ".odt") || has_ext_ci(fn, ".ods") || has_ext_ci(fn, ".odp") ||
           has_ext_ci(fn, ".rtf");
}

/* ---------------- Iconic 3-Book WinRAR-style Pixel-Art Icon (16x16) ---------------- */
static const char* KOSRAR_ICON16[16] = {
    "..KKKKKKKKKKKK..",
    ".KPPPPPPPPPPPPK.",
    ".KPWWYYYYYYWWPK.",
    ".KPPPPPPPPPPPPK.",
    "..KKKKKKKKKKKK..",
    ".KBBBBBBBBBBBBK.",
    ".KBWWYYYYYYWWBK.",
    ".KBBBBBBBBBBBBK.",
    "..KKKKKKKKKKKK..",
    ".KEEEEEEEEEEEEK.",
    ".KEWWYYYYYYWWEK.",
    ".KEEEEEEEEEEEEK.",
    "..KKKKKKKKKKKK..",
    ".....KYYYYK.....",
    ".....KOOOOK.....",
    "......KKKK......"
};

static void draw_kosrar_icon(int x, int y, int scale) {
    for (int r = 0; r < 16; r++) {
        for (int col = 0; col < 16; col++) {
            char ch = KOSRAR_ICON16[r][col];
            if (ch == '.' || !ch) continue;
            uint32_t c = 0x00101010u;
            if (ch == 'P') c = 0x009628A8u;
            else if (ch == 'B') c = 0x001D64D4u;
            else if (ch == 'E') c = 0x001E9842u;
            else if (ch == 'Y') c = 0x00F6CA28u;
            else if (ch == 'O') c = 0x00B87A14u;
            else if (ch == 'W') c = 0x00FFFFFFu;
            fill_rect(x + col * scale, y + r * scale, scale, scale, c);
        }
    }
}

/* ---------------- KOSRAR Archive Manager State ---------------- */
#define RAR_MAX_ITEMS 128
typedef struct {
    char name[96];
    char raw_name[128];
    int  is_dir;
    uint64_t size;
} RarEntry;

static pthread_mutex_t g_rar_mtx = PTHREAD_MUTEX_INITIALIZER;
static RarEntry g_rar_items[RAR_MAX_ITEMS];
static int  g_rar_cnt    = 0;
static int  g_rar_sel    = 0;
static int  g_rar_scroll = 0;
static int  g_rar_busy   = 0;
static char g_rar_path[256]   = "";
static char g_rar_title[64]   = "\300\360\365\350\342 \355\345 \356\362\352\360\373\362";
static char g_rar_status[112] = "\316\362\352\360\356\351\362\345 \353\376\341\356\351 \340\360\365\350\342 (ZIP/RAR/7Z/TAR/ISO/CAB/DEB/APK) \367\345\360\345\347 \317\360\356\342\356\344\355\350\352!";

/* Deferred single-file open request (set by extract-one worker, handled on main thread!) */
static char g_rar_open_ready_path[256] = "";
static char g_rar_open_ready_name[64]  = "";

static int run_archive_cmd(char* const argv[], char* out, size_t out_n) {
    out[0] = 0;
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0) return -1;
    pid_t pid = fork();
    if (pid == 0) {
        close(pfd[0]); dup2(pfd[1], 1); dup2(pfd[1], 2); close(pfd[1]);
        execv(argv[0], argv);
        _exit(127);
    } else if (pid < 0) {
        close(pfd[0]); close(pfd[1]);
        return -1;
    }
    close(pfd[1]);
    FILE* fp = fdopen(pfd[0], "r");
    if (fp) {
        char ln[256];
        while (fgets(ln, sizeof(ln), fp)) {
            size_t l = strlen(ln);
            while (l > 0 && (ln[l-1] == '\n' || ln[l-1] == '\r')) ln[--l] = 0;
            if (l > 0) snprintf(out, out_n, "%s", ln);
        }
        fclose(fp);
    } else close(pfd[0]);
    int st = 0;
    if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st)) return WEXITSTATUS(st);
    return -1;
}

static void* kosrar_list_thread(void* varg) {
    char* path = (char*)varg;
    RarEntry* tmp = (RarEntry*)calloc(RAR_MAX_ITEMS, sizeof(RarEntry));
    int cnt = 0;
    if (tmp && !g_headless) {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_WRONLY | O_CLOEXEC); if (dn >= 0) { dup2(dn, 2); close(dn); }
                execl("/usr/local/bin/kos27-archive.sh", "kos27-archive.sh", "list", path, (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) {
                    char ln[256];
                    while (fgets(ln, sizeof(ln), fp) && cnt < RAR_MAX_ITEMS) {
                        size_t l = strlen(ln); while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l]=0;
                        char* p1 = strchr(ln, '|'); if (!p1) continue; *p1++ = 0;
                        char* p2 = strchr(p1, '|'); if (!p2) continue; *p2++ = 0;
                        tmp[cnt].is_dir = (ln[0] == 'D') ? 1 : 0;
                        tmp[cnt].size   = (uint64_t)strtoull(p1, NULL, 10);
                        snprintf(tmp[cnt].raw_name, sizeof(tmp[cnt].raw_name), "%.126s", p2);
                        utf8_to_cp1251(p2, tmp[cnt].name, sizeof(tmp[cnt].name));
                        cnt++;
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0; waitpid(pid, &st, 0);
            } else {
                close(pfd[0]); close(pfd[1]);
            }
        }
    } else if (tmp && g_headless) {
        cnt = 4;
        strcpy(tmp[0].name, "README.txt");    strcpy(tmp[0].raw_name, "README.txt");    tmp[0].is_dir = 0; tmp[0].size = 4210;
        strcpy(tmp[1].name, "data/");         strcpy(tmp[1].raw_name, "data/");         tmp[1].is_dir = 1; tmp[1].size = 0;
        strcpy(tmp[2].name, "data/game.exe"); strcpy(tmp[2].raw_name, "data/game.exe"); tmp[2].is_dir = 0; tmp[2].size = 1843200;
        strcpy(tmp[3].name, "preview.png");   strcpy(tmp[3].raw_name, "preview.png");   tmp[3].is_dir = 0; tmp[3].size = 248112;
    }
    free(path);
    pthread_mutex_lock(&g_rar_mtx);
    if (tmp) {
        memcpy(g_rar_items, tmp, sizeof(RarEntry) * (size_t)cnt);
        free(tmp);
    }
    g_rar_cnt = cnt;
    g_rar_sel = 0;
    g_rar_scroll = 0;
    g_rar_busy = 0;
    if (cnt > 0) snprintf(g_rar_status, sizeof(g_rar_status), "\324\340\351\353\356\342 \342 \340\360\365\350\342\345: %d. \315\340\346\354\350\362\345 \253\310\347\342\353\345\367\374\273 \350\353\350 \253\316\362\352\360\373\362\374 \364\340\351\353\273.", cnt);
    else         strcpy(g_rar_status, "\300\360\365\350\342 \357\363\361\362, \347\340\371\350\371\270\355 \357\340\360\356\353\345\354 \350\353\350 \364\356\360\354\340\362 \355\345 \357\356\344\344\345\360\346\350\342\340\345\362\361\377.");
    pthread_mutex_unlock(&g_rar_mtx);
    kos_request_redraw();
    return NULL;
}

static void kosrar_open_archive(const char* full_path, const char* display_name) {
    pthread_mutex_lock(&g_rar_mtx);
    if (g_rar_busy) { pthread_mutex_unlock(&g_rar_mtx); return; }
    snprintf(g_rar_path, sizeof(g_rar_path), "%.250s", full_path);
    utf8_to_cp1251(display_name, g_rar_title, (int)sizeof(g_rar_title));
    g_rar_cnt = 0; g_rar_sel = 0; g_rar_scroll = 0; g_rar_busy = 1;
    strcpy(g_rar_status, "\327\362\345\355\350\345 \356\343\353\340\342\353\345\355\350\377 \340\360\365\350\342\340 KOSRAR...");
    char* copy = strdup(g_rar_path);
    pthread_mutex_unlock(&g_rar_mtx);
    if (!copy) { pthread_mutex_lock(&g_rar_mtx); g_rar_busy = 0; pthread_mutex_unlock(&g_rar_mtx); return; }
    pthread_t th;
    if (pthread_create(&th, NULL, kosrar_list_thread, copy) == 0) pthread_detach(th);
    else { free(copy); pthread_mutex_lock(&g_rar_mtx); g_rar_busy = 0; pthread_mutex_unlock(&g_rar_mtx); }
    kos_request_redraw();
}

typedef struct {
    int  op; /* 0=extract_all, 1=test, 2=extract_one_and_open, 3=pack_zip */
    char arg1[256];
    char arg2[256];
} RarOpArgs;

static void* kosrar_op_thread(void* varg) {
    RarOpArgs* a = (RarOpArgs*)varg;
    char out[256] = "OK";
    int rc = 0;

    if (!g_headless) {
        if (a->op == 0) {
            char* av[] = { "/usr/local/bin/kos27-archive.sh", "extract", a->arg1, a->arg2, NULL };
            rc = run_archive_cmd(av, out, sizeof(out));
        } else if (a->op == 1) {
            char* av[] = { "/usr/local/bin/kos27-archive.sh", "test", a->arg1, NULL };
            rc = run_archive_cmd(av, out, sizeof(out));
        } else if (a->op == 2) {
            char* av[] = { "/usr/local/bin/kos27-archive.sh", "extract-one", a->arg1, a->arg2, "/tmp/kos27_rar_view", NULL };
            rc = run_archive_cmd(av, out, sizeof(out));
        } else if (a->op == 3) {
            char* av[] = { "/usr/local/bin/kos27-archive.sh", "pack", a->arg1, a->arg2, NULL };
            rc = run_archive_cmd(av, out, sizeof(out));
        }
    } else {
        usleep(30000);
        if (a->op == 0) snprintf(out, sizeof(out), "OK|%.220s/extracted", a->arg2);
        else if (a->op == 1) strcpy(out, "OK|\300\360\365\350\342 \357\360\356\342\345\360\345\355: \356\370\350\341\356\352 \355\345\362!");
        else if (a->op == 3) strcpy(out, "OK|ZIP-\340\360\365\350\342 \363\361\357\345\370\355\356 \361\356\347\344\340\355!");
    }

    char out_cp[256]; utf8_to_cp1251(out, out_cp, sizeof(out_cp));
    int op = a->op;
    free(a);

    pthread_mutex_lock(&g_rar_mtx);
    g_rar_busy = 0;
    if (rc == 0 && strncmp(out, "OK|", 3) == 0) {
        if (op == 0) {
            snprintf(g_rar_status, sizeof(g_rar_status), "\320\340\361\357\340\352\356\342\340\355\356 \342: %.82s", out_cp + 3);
            show_toast("KOSRAR: \300\360\365\350\342 \363\361\357\345\370\355\356 \360\340\361\357\340\352\356\342\340\355!", 4);
            play_sound_async("notify");
        } else if (op == 1) {
            snprintf(g_rar_status, sizeof(g_rar_status), "%.106s", out_cp + 3);
            play_sound_async("ding");
        } else if (op == 2) {
            const char* extr = out + 3;
            const char* base = strrchr(extr, '/');
            base = base ? (base + 1) : extr;
            char base_cp[64]; utf8_to_cp1251(base, base_cp, (int)sizeof(base_cp));
            snprintf(g_rar_open_ready_path, sizeof(g_rar_open_ready_path), "%.250s", extr);
            snprintf(g_rar_open_ready_name, sizeof(g_rar_open_ready_name), "%.60s", base);
            snprintf(g_rar_status, sizeof(g_rar_status), "\316\362\352\360\373\362\350\345 \364\340\351\353\340: %.60s", base_cp);
            play_sound_async("ding");
        } else if (op == 3) {
            snprintf(g_rar_status, sizeof(g_rar_status), "%.106s", out_cp + 3);
            show_toast("KOSRAR: \324\340\351\353 \363\357\340\352\356\342\340\355 \342 ZIP!", 4);
            play_sound_async("notify");
        }
    } else {
        const char* msg = (strncmp(out_cp, "ERR|", 4) == 0) ? (out_cp + 4) : "\316\370\350\341\352\340 \356\357\345\360\340\366\350\350 \340\360\365\350\342\340\362\356\360\340 KOSRAR";
        snprintf(g_rar_status, sizeof(g_rar_status), "\316\370\350\341\352\340: %.94s", msg);
        play_sound_async("error");
    }
    pthread_mutex_unlock(&g_rar_mtx);
    kos_request_redraw();
    return NULL;
}

static void kosrar_start_op(int op, const char* a1, const char* a2, const char* busy_msg) {
    pthread_mutex_lock(&g_rar_mtx);
    if (g_rar_busy) { pthread_mutex_unlock(&g_rar_mtx); return; }
    g_rar_busy = 1;
    snprintf(g_rar_status, sizeof(g_rar_status), "%.106s", busy_msg);
    RarOpArgs* a = (RarOpArgs*)calloc(1, sizeof(RarOpArgs));
    if (!a) { g_rar_busy = 0; pthread_mutex_unlock(&g_rar_mtx); return; }
    a->op = op;
    snprintf(a->arg1, sizeof(a->arg1), "%.250s", a1 ? a1 : "");
    snprintf(a->arg2, sizeof(a->arg2), "%.250s", a2 ? a2 : "");
    pthread_mutex_unlock(&g_rar_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, kosrar_op_thread, a) == 0) pthread_detach(th);
    else { free(a); pthread_mutex_lock(&g_rar_mtx); g_rar_busy = 0; pthread_mutex_unlock(&g_rar_mtx); }
    kos_request_redraw();
}

static void kosrar_extract_to(const char* dest_dir) {
    char p[256];
    pthread_mutex_lock(&g_rar_mtx);
    snprintf(p, sizeof(p), "%.250s", g_rar_path);
    pthread_mutex_unlock(&g_rar_mtx);
    if (!p[0]) { play_sound_async("error"); return; }
    kosrar_start_op(0, p, dest_dir, "\320\340\361\357\340\352\356\342\352\340 \340\360\365\350\342\340 KOSRAR... \317\356\344\356\346\344\350\362\345.");
}

static void kosrar_test_archive(void) {
    char p[256];
    pthread_mutex_lock(&g_rar_mtx);
    snprintf(p, sizeof(p), "%.250s", g_rar_path);
    pthread_mutex_unlock(&g_rar_mtx);
    if (!p[0]) { play_sound_async("error"); return; }
    kosrar_start_op(1, p, "", "\317\360\356\342\345\360\352\340 \366\345\353\356\361\362\355\356\361\362\350 \340\360\365\350\342\340...");
}

static void kosrar_open_selected(void) {
    char p[256], ent[128];
    pthread_mutex_lock(&g_rar_mtx);
    if (!g_rar_path[0] || g_rar_cnt <= 0 || g_rar_sel >= g_rar_cnt || g_rar_items[g_rar_sel].is_dir) {
        strcpy(g_rar_status, "\302\373\341\345\360\350\362\345 \364\340\351\353 (\355\345 \357\340\357\352\363) \342\355\363\362\360\350 \340\360\365\350\342\340 \344\353\377 \356\362\352\360\373\362\350\377.");
        pthread_mutex_unlock(&g_rar_mtx);
        play_sound_async("error");
        return;
    }
    snprintf(p, sizeof(p), "%.250s", g_rar_path);
    snprintf(ent, sizeof(ent), "%.126s", g_rar_items[g_rar_sel].raw_name[0] ? g_rar_items[g_rar_sel].raw_name : g_rar_items[g_rar_sel].name);
    pthread_mutex_unlock(&g_rar_mtx);
    kosrar_start_op(2, p, ent, "\310\347\342\353\345\367\345\355\350\345 \364\340\351\353\340 \344\353\377 \357\360\356\361\354\356\362\360\340...");
}

static void kosrar_pack_item(const char* src_path, const char* base_name, const char* out_dir) {
    char dest_zip[256];
    snprintf(dest_zip, sizeof(dest_zip), "%.175s/%.46s.zip", out_dir, base_name);
    kosrar_start_op(3, dest_zip, src_path, "\323\357\340\352\356\342\352\340 \342 ZIP-\340\360\365\350\342 KOSRAR...");
}

#endif
