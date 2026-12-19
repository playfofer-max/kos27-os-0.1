#ifndef KOS27_DESKTOP_H
#define KOS27_DESKTOP_H

#define KOS_DESKTOP_DIR "/var/lib/kos27/drive_c/Rabochiy_stol"
#define KOS_DESK_POS    "/var/lib/kos27/desktop_pos.ini"
#define DESK_MAX_USER   36
#define DESK_MAX_POS    44

enum DeskKind {
    DK_FILE = 0,
    DK_DIR  = 1,
    DK_TXT  = 2,
    DK_XLSX = 3,
    DK_PPTX = 4,
    DK_LNK  = 5,
    DK_ARC  = 6,
    DK_IMG  = 7,
    DK_DEB  = 8
};

typedef struct {
    char     name[52];
    char     raw_name[128];
    int      kind;
    uint64_t size;
    int      lnk_app;
    char     lnk_path[180];
} DeskItem;

typedef struct {
    char key[132];
    int  col;
    int  row;
} DeskPos;

static DeskItem g_desk_items[DESK_MAX_USER];
static int      g_desk_cnt = 0;

/* Persistent custom desktop icon grid coordinates (Drag-and-Drop!) */
static DeskPos  g_desk_pos[DESK_MAX_POS];
static int      g_desk_pos_cnt = 0;
static int      g_desk_pos_loaded = 0;
static int      g_desk_drag_idx = -1;
static int      g_desk_drag_active = 0;
static int      g_desk_drag_sx = 0, g_desk_drag_sy = 0;
static int      g_desk_drag_cx = 0, g_desk_drag_cy = 0;

static int g_ctx_open   = 0; /* 0=closed, 1=empty desktop, 2=icon menu */
static int g_ctx_x      = 0, g_ctx_y = 0;
static int g_ctx_sub    = 0;
static int g_ctx_icon   = -1;
static int g_ctx_hover  = -1;
static int g_ctx_shover = -1;
static int g_lnk_dlg_open = 0;
static int g_tb_ctx_open = 0;

/* Universal Modal Input Dialog (Rename / Save As for Notepad, Excel, PowerPoint!) */
enum InpDlgMode {
    INP_NONE = 0,
    INP_RENAME_DESK = 1,
    INP_SAVEAS_NOTEPAD = 2,
    INP_SAVEAS_EXCEL = 3,
    INP_SAVEAS_PPT = 4,
    INP_RENAME_FM = 5
};
static int  g_inp_mode = 0;
static int  g_inp_dir_idx = 0; /* 0=C:\, 1=Rabochiy_stol, 2=Zagruzki */
static int  g_inp_target_idx = -1;
static char g_inp_title[64] = "";
static char g_inp_buf[80]   = "";
static char g_inp_err[80]   = "";

typedef struct { const char* label; const char* fname; int app_id; uint32_t col; } LnkPreset;
static const LnkPreset LNK_PRESETS[8] = {
    { "\301\360\340\363\347\345\360 Chromium",     "Chromium.klnk",    ACT_CHROMIUM, C_CYAN   },
    { "Happ VPN (Xray)",           "Happ_VPN.klnk",    ACT_HAPP,     C_PURPLE },
    { "\322\340\341\353\350\366\373 (Excel)",      "Excel.klnk",       APP_EXCEL,    C_GREEN  },
    { "\317\360\345\347\345\355\362\340\366\350\350 (PPT)",    "PowerPoint.klnk",  APP_PPT,      C_RED    },
    { "\301\353\356\352\355\356\362",              "Bloknot.klnk",     APP_NOTEPAD,  C_TEAL   },
    { "\317\360\356\342\356\344\355\350\352 (C: / D:)",  "Provodnik.klnk",   APP_FILEMGR,  C_YELLOW },
    { "\314\340\343\340\347\350\355 \357\360\356\343\360\340\354\354",     "Magazin.klnk",     APP_STORE,    C_BLUE   },
    { "Steam (\310\343\360\373 3D)",      "Steam.klnk",       ACT_STEAM,    C_NAVY   }
};

static void desk_key_for_idx(int total_idx, char* out, size_t n) {
    if (total_idx < 3) snprintf(out, n, "sys:%d", total_idx);
    else if (total_idx - 3 < g_desk_cnt) snprintf(out, n, "%.126s", g_desk_items[total_idx - 3].raw_name);
    else out[0] = 0;
}

static void desk_pos_load(void) {
    g_desk_pos_loaded = 1;
    g_desk_pos_cnt = 0;
    FILE* f = fopen(KOS_DESK_POS, "r");
    if (!f) return;
    char ln[200];
    while (fgets(ln, sizeof(ln), f) && g_desk_pos_cnt < DESK_MAX_POS) {
        size_t l = strlen(ln);
        while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l] = 0;
        char* p1 = strchr(ln, '|'); if (!p1) continue; *p1++ = 0;
        char* p2 = strchr(p1, '|'); if (!p2) continue; *p2++ = 0;
        int c = atoi(p1), r = atoi(p2);
        if (ln[0] && c >= 0 && c < 24 && r >= 0 && r < 16) {
            snprintf(g_desk_pos[g_desk_pos_cnt].key, sizeof(g_desk_pos[0].key), "%.128s", ln);
            g_desk_pos[g_desk_pos_cnt].col = c;
            g_desk_pos[g_desk_pos_cnt].row = r;
            g_desk_pos_cnt++;
        }
    }
    fclose(f);
}

static void desk_pos_save(void) {
    mkdir(KOS_DATA_DIR, 0755);
    char tp[180]; snprintf(tp, sizeof(tp), "%s.tmp", KOS_DESK_POS);
    int fd = open(tp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return;
    FILE* f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tp); return; }
    int ok = 1;
    for (int i = 0; ok && i < g_desk_pos_cnt; i++) {
        if (fprintf(f, "%s|%d|%d\n", g_desk_pos[i].key, g_desk_pos[i].col, g_desk_pos[i].row) <= 0) ok = 0;
    }
    int fl = fflush(f);
    int sy = (ok && fl == 0) ? fdatasync(fileno(f)) : -1;
    int cl = fclose(f);
    if (!ok || fl != 0 || sy != 0 || cl != 0 || rename(tp, KOS_DESK_POS) != 0) unlink(tp);
}

static int desk_pos_find_key(const char* key) {
    for (int i = 0; i < g_desk_pos_cnt; i++) {
        if (strcmp(g_desk_pos[i].key, key) == 0) return i;
    }
    return -1;
}

static void desk_pos_set(const char* key, int col, int row) {
    if (!key || !key[0]) return;
    int idx = desk_pos_find_key(key);
    if (idx >= 0) {
        g_desk_pos[idx].col = col;
        g_desk_pos[idx].row = row;
    } else if (g_desk_pos_cnt < DESK_MAX_POS) {
        snprintf(g_desk_pos[g_desk_pos_cnt].key, sizeof(g_desk_pos[0].key), "%.128s", key);
        g_desk_pos[g_desk_pos_cnt].col = col;
        g_desk_pos[g_desk_pos_cnt].row = row;
        g_desk_pos_cnt++;
    }
    desk_pos_save();
}

static void desk_pos_reset_all(void) {
    g_desk_pos_cnt = 0;
    unlink(KOS_DESK_POS);
}

static int desk_cmp_items(const void* a, const void* b) {
    const DeskItem* da = (const DeskItem*)a;
    const DeskItem* db = (const DeskItem*)b;
    int pa = (da->kind == DK_DIR) ? 0 : ((da->kind == DK_LNK) ? 1 : 2);
    int pb = (db->kind == DK_DIR) ? 0 : ((db->kind == DK_LNK) ? 1 : 2);
    if (pa != pb) return pa - pb;
    return strcasecmp(da->raw_name, db->raw_name);
}

static void desk_parse_shortcut(const char* fp, DeskItem* di) {
    di->lnk_app = -1;
    di->lnk_path[0] = 0;
    FILE* f = fopen(fp, "r");
    if (!f) return;
    char ln[256];
    while (fgets(ln, sizeof(ln), f)) {
        size_t l = strlen(ln);
        while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l] = 0;
        if (strncmp(ln, "NAME=", 5) == 0 && ln[5]) {
            utf8_to_cp1251(ln + 5, di->name, (int)sizeof(di->name));
        } else if (strncmp(ln, "APP=", 4) == 0) {
            di->lnk_app = atoi(ln + 4);
        } else if (strncmp(ln, "PATH=", 5) == 0) {
            snprintf(di->lnk_path, sizeof(di->lnk_path), "%.176s", ln + 5);
        }
    }
    fclose(f);
}

static void desk_refresh(void) {
    mkdir(KOS_DATA_DIR, 0755);
    mkdir(KOS_DRIVE_C, 0755);
    mkdir(KOS_DESKTOP_DIR, 0755);
    if (!g_desk_pos_loaded) desk_pos_load();
    g_desk_cnt = 0;
    DIR* d = opendir(KOS_DESKTOP_DIR);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) != NULL && g_desk_cnt < DESK_MAX_USER) {
        if (e->d_name[0] == '.') continue;
        DeskItem* di = &g_desk_items[g_desk_cnt++];
        memset(di, 0, sizeof(*di));
        di->lnk_app = -1;
        snprintf(di->raw_name, sizeof(di->raw_name), "%.126s", e->d_name);
        utf8_to_cp1251(e->d_name, di->name, (int)sizeof(di->name));
        char fp[320];
        snprintf(fp, sizeof(fp), "%s/%.126s", KOS_DESKTOP_DIR, e->d_name);
        struct stat st;
        if (stat(fp, &st) == 0) {
            di->size = (uint64_t)st.st_size;
            if (S_ISDIR(st.st_mode)) {
                di->kind = DK_DIR;
            } else if (has_ext_ci(e->d_name, ".klnk") || has_ext_ci(e->d_name, ".lnk")) {
                di->kind = DK_LNK;
                char* dot = strrchr(di->name, '.');
                if (dot) *dot = 0;
                desk_parse_shortcut(fp, di);
            } else if (has_ext_ci(e->d_name, ".deb")) {
                di->kind = DK_DEB;
            } else if (has_ext_ci(e->d_name, ".xlsx") || has_ext_ci(e->d_name, ".csv")) {
                di->kind = DK_XLSX;
            } else if (has_ext_ci(e->d_name, ".pptx") || has_ext_ci(e->d_name, ".kpt")) {
                di->kind = DK_PPTX;
            } else if (has_ext_ci(e->d_name, ".txt") || has_ext_ci(e->d_name, ".md")) {
                di->kind = DK_TXT;
            } else if (is_archive_ext(e->d_name)) {
                di->kind = DK_ARC;
            } else if (is_image_ext(e->d_name)) {
                di->kind = DK_IMG;
            } else {
                di->kind = DK_FILE;
            }
        }
    }
    closedir(d);
    if (g_desk_cnt > 1) qsort(g_desk_items, (size_t)g_desk_cnt, sizeof(DeskItem), desk_cmp_items);
    if (g_desk_sel >= 3 + g_desk_cnt) g_desk_sel = -1;
}

static void desk_icon_pos(int total_idx, int* ox, int* oy) {
    int max_rows = (g_scr_h - 56) / 92;
    if (max_rows < 3) max_rows = 3;
    int max_cols = (g_scr_w - 48) / 94;
    if (max_cols < 2) max_cols = 2;

    char key[132];
    desk_key_for_idx(total_idx, key, sizeof(key));
    int pi = key[0] ? desk_pos_find_key(key) : -1;
    int col, row;
    if (pi >= 0) {
        col = g_desk_pos[pi].col;
        row = g_desk_pos[pi].row;
        if (col >= max_cols) col = max_cols - 1;
        if (row >= max_rows) row = max_rows - 1;
    } else {
        col = total_idx / max_rows;
        row = total_idx % max_rows;
    }
    *ox = 36 + col * 94;
    *oy = 28 + row * 92;
}

static void desk_finish_drag(int mx, int my) {
    if (g_desk_drag_idx < 0) return;
    int idx = g_desk_drag_idx;
    int was_drag = g_desk_drag_active;
    g_desk_drag_idx = -1;
    g_desk_drag_active = 0;
    if (!was_drag) return;

    int max_rows = (g_scr_h - 56) / 92; if (max_rows < 3) max_rows = 3;
    int max_cols = (g_scr_w - 48) / 94; if (max_cols < 2) max_cols = 2;
    int col = (mx - 10) / 94;
    int row = (my - 12) / 92;
    if (col < 0) col = 0;
    if (col >= max_cols) col = max_cols - 1;
    if (row < 0) row = 0;
    if (row >= max_rows) row = max_rows - 1;

    /* Avoid stacking directly onto another icon's cell */
    int total = 3 + g_desk_cnt;
    for (int tries = 0; tries < max_rows * max_cols; tries++) {
        int busy = 0;
        for (int i = 0; i < total; i++) {
            if (i == idx) continue;
            int ix, iy; desk_icon_pos(i, &ix, &iy);
            if ((ix - 36) / 94 == col && (iy - 28) / 92 == row) { busy = 1; break; }
        }
        if (!busy) break;
        row++;
        if (row >= max_rows) { row = 0; col = (col + 1) % max_cols; }
    }

    char key[132];
    desk_key_for_idx(idx, key, sizeof(key));
    desk_pos_set(key, col, row);
    play_sound_async("click");
    g_need_redraw = 1;
}

static void draw_desk_custom_icon(int x, int y, int kind) {
    if (kind == DK_DIR) {
        fill_rect(x + 2, y + 6, 12, 4, 0x00D4A018u);
        draw_rect_outline(x + 2, y + 6, 12, 5, 0x007A5808u);
        fill_rect(x + 2, y + 10, 28, 18, 0x00F5CC44u);
        fill_rect(x + 3, y + 11, 26, 3,  0x00FFE888u);
        draw_rect_outline(x + 2, y + 10, 28, 18, 0x007A5808u);
    } else if (kind == DK_XLSX) {
        fill_rect(x + 4, y + 2, 24, 28, C_WHITE);
        draw_rect_outline(x + 4, y + 2, 24, 28, 0x00185C37u);
        fill_rect(x + 4, y + 2, 24, 9,  0x001D6F42u);
        fill_rect(x + 6, y + 14, 20, 1, 0x00B8D8C4u);
        fill_rect(x + 6, y + 19, 20, 1, 0x00B8D8C4u);
        fill_rect(x + 6, y + 24, 20, 1, 0x00B8D8C4u);
        fill_rect(x + 15, y + 12, 1, 16, 0x00B8D8C4u);
        fill_rect(x + 2, y + 10, 14, 14, 0x001D6F42u);
        draw_rect_outline(x + 2, y + 10, 14, 14, C_BLACK);
        draw_text_bold(x + 5, y + 10, "X", C_WHITE, 0);
    } else if (kind == DK_PPTX) {
        fill_rect(x + 4, y + 2, 24, 28, C_WHITE);
        draw_rect_outline(x + 4, y + 2, 24, 28, 0x009E2A14u);
        fill_rect(x + 4, y + 2, 24, 9,  0x00D24726u);
        fill_rect(x + 18, y + 15, 7, 7, 0x00F4A084u);
        fill_rect(x + 2, y + 10, 14, 14, 0x00D24726u);
        draw_rect_outline(x + 2, y + 10, 14, 14, C_BLACK);
        draw_text_bold(x + 5, y + 10, "P", C_WHITE, 0);
    } else if (kind == DK_TXT) {
        fill_rect(x + 5, y + 2, 22, 28, C_WHITE);
        draw_rect_outline(x + 5, y + 2, 22, 28, C_NAVY);
        fill_rect(x + 5, y + 2, 22, 6,  C_SKY);
        for (int r = 0; r < 4; r++) fill_rect(x + 8, y + 12 + r * 4, (r == 3) ? 10 : 16, 1, C_MUTED);
    } else if (kind == DK_DEB) {
        /* Blue package box icon for .deb installers */
        fill_rect(x + 3, y + 4, 26, 24, 0x002266B8u);
        draw_rect_outline(x + 3, y + 4, 26, 24, C_BLACK);
        fill_rect(x + 3, y + 12, 26, 4, C_YELLOW);
        fill_rect(x + 14, y + 4, 4, 24, C_YELLOW);
    } else if (kind == DK_LNK) {
        fill_rect(x + 3, y + 3, 26, 26, 0x002462B8u);
        draw_rect_outline(x + 3, y + 3, 26, 26, C_BLACK);
        fill_rect(x + 5, y + 5, 22, 6,  C_CYAN);
        draw_text_bold(x + 11, y + 12, "@", C_WHITE, 0);
        fill_rect(x + 2, y + 19, 11, 11, C_WHITE);
        draw_rect_outline(x + 2, y + 19, 11, 11, C_BLACK);
        draw_line(x + 4, y + 27, x + 9, y + 22, C_BLACK);
        fill_rect(x + 6, y + 22, 4, 2, C_BLACK);
        fill_rect(x + 8, y + 22, 2, 4, C_BLACK);
    } else if (kind == DK_ARC) {
        draw_kosrar_icon(x, y, 2);
    } else if (kind == DK_IMG) {
        fill_rect(x + 3, y + 4, 26, 24, C_WHITE);
        draw_rect_outline(x + 3, y + 4, 26, 24, C_NAVY);
        fill_rect(x + 5, y + 6, 22, 12, C_SKY);
        fill_rect(x + 5, y + 18, 22, 8, C_GREEN);
        fill_rect(x + 20, y + 8, 4, 4, C_YELLOW);
    } else {
        fill_rect(x + 5, y + 2, 22, 28, C_LIGHT);
        draw_rect_outline(x + 5, y + 2, 22, 28, C_DARK);
        fill_rect(x + 9, y + 10, 14, 2, C_NAVY);
        fill_rect(x + 9, y + 15, 14, 2, C_MUTED);
        fill_rect(x + 9, y + 20, 10, 2, C_MUTED);
    }
}

static void draw_desktop_all_icons(int top_app) {
    int total = 3 + g_desk_cnt;
    for (int idx = 0; idx < total; idx++) {
        int ix, iy;
        if (g_desk_drag_active && g_desk_drag_idx == idx) {
            ix = g_desk_drag_cx - 16;
            iy = g_desk_drag_cy - 16;
        } else {
            desk_icon_pos(idx, &ix, &iy);
        }
        if (ix + 48 > g_scr_w) continue;
        const char* label = "";
        char short_lbl[18];
        if (idx < 3) {
            draw_icon(ix, iy, (idx == 0) ? ICON_MYPC : ((idx == 1) ? (g_trash_cnt > 0 ? ICON_TRASH_FULL : ICON_TRASH_EMPTY) : ICON_SETTINGS));
            label = DESK_LABELS[idx];
        } else {
            DeskItem* di = &g_desk_items[idx - 3];
            draw_desk_custom_icon(ix, iy, di->kind);
            snprintf(short_lbl, sizeof(short_lbl), "%.13s", di->name);
            label = short_lbl;
        }
        int tw = text_width(label, 0);
        int lx = ix + 16 - tw / 2, ly = iy + 36;
        if (lx < 4) lx = 4;
        if (top_app < 0 && !g_start_open && !g_ctx_open && g_desk_sel == idx) {
            fill_rect(lx - 4, ly - 1, tw + 8, 17, C_NAVY);
            draw_text(lx, ly, label, C_WHITE, 0);
        } else {
            draw_text(lx + 1, ly + 1, label, C_BLACK, 0);
            draw_text(lx, ly, label, C_WHITE, 0);
        }
    }
}

static void desk_open_user_item(int u_idx) {
    if (u_idx < 0 || u_idx >= g_desk_cnt) return;
    DeskItem* di = &g_desk_items[u_idx];
    char fp[320];
    snprintf(fp, sizeof(fp), "%s/%.126s", KOS_DESKTOP_DIR, di->raw_name);
    if (di->kind == DK_DIR) {
        g_fm_drive_idx = -1;
        snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%.178s", fp);
        open_app(APP_FILEMGR);
        fm_refresh();
        return;
    }
    if (di->kind == DK_LNK) {
        if (di->lnk_app >= 0) { open_app(di->lnk_app); return; }
        if (di->lnk_path[0]) {
            const char* bn = strrchr(di->lnk_path, '/'); bn = bn ? (bn + 1) : di->lnk_path;
            fm_open_universal_path(di->lnk_path, bn);
            return;
        }
    }
    fm_open_universal_path(fp, di->raw_name);
}

static void desk_delete_user_item(int u_idx) {
    if (u_idx < 0 || u_idx >= g_desk_cnt) return;
    DeskItem* di = &g_desk_items[u_idx];
    char fp[320]; snprintf(fp, sizeof(fp), "%s/%.126s", KOS_DESKTOP_DIR, di->raw_name);
    if (di->kind == DK_DIR) {
        if (rmdir(fp) == 0) { desk_refresh(); show_toast("\317\363\361\362\340\377 \357\340\357\352\340 \363\344\340\353\345\355\340.", 3); play_sound_async("click"); }
        else { show_toast("\321\355\340\367\340\353\340 \356\367\350\361\362\350\362\345 \364\340\351\353\373 \342\355\363\362\360\350 \357\340\357\352\350.", 3); play_sound_async("error"); }
    } else {
        if (trash_move_file(fp, di->raw_name)) { desk_refresh(); show_toast("\317\345\360\345\354\345\371\345\355\356 \342 \312\356\360\347\350\355\363.", 3); play_sound_async("click"); }
        else { show_toast("\315\345 \363\344\340\353\356\361\374 \363\344\340\353\350\362\374 \364\340\351\353.", 3); play_sound_async("error"); }
    }
}

static void desk_create_folder(void) {
    mkdir(KOS_DESKTOP_DIR, 0755);
    char fn[48], fp[320];
    int ok = 0;
    for (int i = 1; i <= 99; i++) {
        snprintf(fn, sizeof(fn), "Novaya_papka_%02d", i);
        snprintf(fp, sizeof(fp), "%s/%s", KOS_DESKTOP_DIR, fn);
        if (mkdir(fp, 0755) == 0) { ok = 1; break; }
        if (errno != EEXIST) break;
    }
    if (ok) {
        desk_refresh();
        char msg[88]; snprintf(msg, sizeof(msg), "\321\356\347\344\340\355\340 \357\340\357\352\340: %s", fn);
        show_toast(msg, 3); play_sound_async("ding");
    } else {
        show_toast("\315\345 \363\344\340\353\356\361\374 \361\356\347\344\340\362\374 \357\340\357\352\363 \355\340 \360\340\341\356\367\345\354 \361\362\356\353\345.", 3); play_sound_async("error");
    }
}

static void desk_create_txt(void) {
    mkdir(KOS_DESKTOP_DIR, 0755);
    char fn[48], fp[320];
    FILE* f = NULL;
    for (int i = 1; i <= 99; i++) {
        snprintf(fn, sizeof(fn), "Dokument_%02d.txt", i);
        snprintf(fp, sizeof(fp), "%s/%s", KOS_DESKTOP_DIR, fn);
        f = fopen(fp, "wx");
        if (f) break;
        if (errno != EEXIST) break;
    }
    if (!f) { show_toast("\315\345 \363\344\340\353\356\361\374 \361\356\347\344\340\362\374 .txt \344\356\352\363\354\345\355\362.", 3); play_sound_async("error"); return; }
    int ok = (fprintf(f, "\315\356\342\373\351 \362\345\352\361\362\356\342\373\351 \344\356\352\363\354\345\355\362 KOS27\n") > 0);
    int fl = fflush(f), cl = fclose(f);
    if (!ok || fl != 0 || cl != 0) { unlink(fp); show_toast("\316\370\350\341\352\340 \347\340\357\350\361\350 .txt \364\340\351\353\340.", 3); play_sound_async("error"); return; }
    desk_refresh();
    char msg[88]; snprintf(msg, sizeof(msg), "\321\356\347\344\340\355 \364\340\351\353: %s", fn);
    show_toast(msg, 3); play_sound_async("ding");
}

static void desk_create_xlsx(void) {
    mkdir(KOS_DESKTOP_DIR, 0755);
    char fn[48], fp[320];
    int found = 0;
    for (int i = 1; i <= 99; i++) {
        snprintf(fn, sizeof(fn), "Tablica_%02d.xlsx", i);
        snprintf(fp, sizeof(fp), "%s/%s", KOS_DESKTOP_DIR, fn);
        if (access(fp, F_OK) != 0) { found = 1; break; }
    }
    if (!found) { show_toast("\321\353\350\370\352\356\354 \354\355\356\343\356 \362\340\341\353\350\366 \355\340 \360\340\341\356\367\345\354 \361\362\356\353\345.", 3); play_sound_async("error"); return; }
    int ok = 0;
    if (!g_headless) {
        pid_t pid = fork();
        if (pid == 0) {
            int dn = open("/dev/null", O_RDWR | O_CLOEXEC);
            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); close(dn); }
            execlp("python3", "python3", "/usr/local/bin/kos27-office.py", "xlsx-new", fp, (char*)NULL);
            _exit(127);
        } else if (pid > 0) {
            int st = 0;
            if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
        }
    } else {
        FILE* f = fopen(fp, "wx");
        if (f) {
            int w = (fprintf(f, "A;B;C\n1;2;=A2+B2\n") > 0 && fflush(f) == 0);
            if (fclose(f) == 0 && w) ok = 1; else unlink(fp);
        }
    }
    if (ok) {
        desk_refresh();
        char msg[88]; snprintf(msg, sizeof(msg), "\321\356\347\344\340\355\340 \362\340\341\353\350\366\340 Excel: %s", fn);
        show_toast(msg, 3); play_sound_async("ding");
    } else {
        show_toast("\316\370\350\341\352\340 \361\356\347\344\340\355\350\377 \362\340\341\353\350\366\373 .xlsx.", 3); play_sound_async("error");
    }
}

static void desk_create_pptx(void) {
    mkdir(KOS_DESKTOP_DIR, 0755);
    char fn[48], fp[320];
    int found = 0;
    for (int i = 1; i <= 99; i++) {
        snprintf(fn, sizeof(fn), "Prezentaciya_%02d.pptx", i);
        snprintf(fp, sizeof(fp), "%s/%s", KOS_DESKTOP_DIR, fn);
        if (access(fp, F_OK) != 0) { found = 1; break; }
    }
    if (!found) { show_toast("\321\353\350\370\352\356\354 \354\355\356\343\356 \357\360\345\347\345\355\362\340\366\350\351 \355\340 \361\362\356\353\345.", 3); play_sound_async("error"); return; }
    int ok = 0;
    if (!g_headless) {
        pid_t pid = fork();
        if (pid == 0) {
            int dn = open("/dev/null", O_RDWR | O_CLOEXEC);
            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); close(dn); }
            execlp("python3", "python3", "/usr/local/bin/kos27-office.py", "pptx-new", fp, (char*)NULL);
            _exit(127);
        } else if (pid > 0) {
            int st = 0;
            if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
        }
    } else {
        FILE* f = fopen(fp, "wx");
        if (f) {
            int w = (fprintf(f, "KPT1 1\nSLIDE 0 0\nDemo\n\n\n\n\n") > 0 && fflush(f) == 0);
            if (fclose(f) == 0 && w) ok = 1; else unlink(fp);
        }
    }
    if (ok) {
        desk_refresh();
        char msg[88]; snprintf(msg, sizeof(msg), "\321\356\347\344\340\355\340 \357\360\345\347\345\355\362\340\366\350\377: %s", fn);
        show_toast(msg, 3); play_sound_async("ding");
    } else {
        show_toast("\316\370\350\341\352\340 \361\356\347\344\340\355\350\377 \357\360\345\347\345\355\362\340\366\350\350 .pptx.", 3); play_sound_async("error");
    }
}

static void desk_create_shortcut_preset(int idx) {
    if (idx < 0 || idx >= 8) return;
    mkdir(KOS_DESKTOP_DIR, 0755);
    const LnkPreset* lp = &LNK_PRESETS[idx];
    char fp[320], fn[64];
    FILE* f = NULL;
    for (int n = 0; n < 20; n++) {
        if (n == 0) snprintf(fn, sizeof(fn), "%s", lp->fname);
        else        snprintf(fn, sizeof(fn), "%d_%s", n, lp->fname);
        snprintf(fp, sizeof(fp), "%s/%s", KOS_DESKTOP_DIR, fn);
        f = fopen(fp, "wx");
        if (f) break;
        if (errno != EEXIST) break;
    }
    if (!f) { show_toast("\337\360\353\373\352 \363\346\345 \361\363\371\345\361\362\342\363\345\362 \350\353\350 \355\345\362 \357\360\340\342.", 3); play_sound_async("error"); return; }
    char name_u8[96]; cp1251_to_utf8(lp->label, name_u8, (int)sizeof(name_u8));
    int ok = (fprintf(f, "NAME=%s\nAPP=%d\n", name_u8, lp->app_id) > 0);
    int fl = fflush(f), cl = fclose(f);
    if (!ok || fl != 0 || cl != 0) { unlink(fp); show_toast("\316\370\350\341\352\340 \361\356\347\344\340\355\350\377 \377\360\353\373\352\340.", 3); play_sound_async("error"); return; }
    desk_refresh();
    char msg[88]; snprintf(msg, sizeof(msg), "\321\356\347\344\340\355 \377\360\353\373\352: %.42s", lp->label);
    show_toast(msg, 3); play_sound_async("ding");
}

static void desk_paste_clipboard(void) {
    if (!g_fm_copy_src[0] || !g_fm_copy_name[0]) {
        show_toast("\301\363\364\345\360 \364\340\351\353\356\342 \357\363\361\362 (\361\355\340\367\340\353\340 \361\352\356\357\350\360\363\351\362\345 \364\340\351\353).", 3);
        play_sound_async("error");
        return;
    }
    mkdir(KOS_DESKTOP_DIR, 0755);
    char dst[320];
    snprintf(dst, sizeof(dst), "%s/%.126s", KOS_DESKTOP_DIR, g_fm_copy_name);
    if (strcmp(dst, g_fm_copy_src) == 0) snprintf(dst, sizeof(dst), "%s/Copy_%.120s", KOS_DESKTOP_DIR, g_fm_copy_name);
    int rc = kos27_copy_file_excl(g_fm_copy_src, dst);
    if (rc == 1) {
        desk_refresh();
        char msg[88]; snprintf(msg, sizeof(msg), "\302\361\362\340\342\353\345\355\356 \355\340 \361\362\356\353: %.40s", g_fm_copy_name);
        show_toast(msg, 3); play_sound_async("ding");
    } else if (rc == -1) {
        show_toast("\324\340\351\353 \361 \362\340\352\350\354 \350\354\345\355\345\354 \363\346\345 \345\361\362\374 \355\340 \360\340\341\356\367\345\354 \361\362\356\353\345.", 3);
        play_sound_async("error");
    } else {
        show_toast("\316\370\350\341\352\340 \352\356\357\350\360\356\342\340\355\350\377 \364\340\351\353\340 \355\340 \360\340\341\356\367\350\351 \361\362\356\353.", 3);
        play_sound_async("error");
    }
}

/* ---- Universal Input Modal: Rename & Save As ---- */
static void inp_dlg_open(int mode, const char* title, const char* init_name, int target_idx) {
    sm_close(); g_ctx_open = 0; g_ctx_sub = 0; g_lnk_dlg_open = 0;
    g_inp_mode = mode;
    g_inp_dir_idx = (mode == INP_RENAME_DESK) ? 1 : 0;
    g_inp_target_idx = target_idx;
    snprintf(g_inp_title, sizeof(g_inp_title), "%.60s", title ? title : "");
    snprintf(g_inp_buf, sizeof(g_inp_buf), "%.74s", init_name ? init_name : "");
    g_inp_err[0] = 0;
    play_sound_async("click");
    g_need_redraw = 1;
}

static int inp_name_is_safe(const char* nm) {
    if (!nm || !nm[0] || nm[0] == '.') return 0;
    if (strcmp(nm, ".") == 0 || strcmp(nm, "..") == 0) return 0;
    for (int i = 0; nm[i]; i++) {
        char ch = nm[i];
        if (ch == '/' || ch == '\\' || ch == '|' || ch == '\n' || ch == '\r' || ch == ':') return 0;
    }
    return 1;
}

static void inp_dlg_commit(void) {
    size_t l = strlen(g_inp_buf);
    while (l > 0 && g_inp_buf[l - 1] == ' ') g_inp_buf[--l] = 0;
    if (!inp_name_is_safe(g_inp_buf)) {
        strcpy(g_inp_err, "\315\345\344\356\357\363\361\362\350\354\356\345 \350\354\377 (\341\345\347 / \\\\ : | \350 \355\345 \357\363\361\362\356\345).");
        play_sound_async("error"); g_need_redraw = 1; return;
    }
    char name_u8[160];
    cp1251_to_utf8(g_inp_buf, name_u8, (int)sizeof(name_u8));
    if (!inp_name_is_safe(name_u8)) {
        strcpy(g_inp_err, "\315\345\344\356\357\363\361\362\350\354\373\345 \361\350\354\342\356\353\373 \342 \350\354\345\355\350 \364\340\351\353\340.");
        play_sound_async("error"); g_need_redraw = 1; return;
    }

    if (g_inp_mode == INP_RENAME_DESK) {
        int ui = g_inp_target_idx;
        if (ui < 0 || ui >= g_desk_cnt) { g_inp_mode = 0; return; }
        char oldp[320], newp[320];
        snprintf(oldp, sizeof(oldp), "%s/%.126s", KOS_DESKTOP_DIR, g_desk_items[ui].raw_name);
        snprintf(newp, sizeof(newp), "%s/%.126s", KOS_DESKTOP_DIR, name_u8);
        if (strcmp(oldp, newp) == 0) { g_inp_mode = 0; g_need_redraw = 1; return; }
        if (renameat2(AT_FDCWD, oldp, AT_FDCWD, newp, RENAME_NOREPLACE) != 0) {
            strcpy(g_inp_err, (errno == EEXIST) ? "\324\340\351\353 \361 \362\340\352\350\354 \350\354\345\355\345\354 \363\346\345 \361\363\371\345\361\362\342\363\345\362!" : "\315\345 \363\344\340\353\356\361\374 \357\345\360\345\350\354\345\355\356\342\340\362\374 \364\340\351\353.");
            play_sound_async("error"); g_need_redraw = 1; return;
        }
        /* Preserve custom dragged position under the new filename! */
        int pi = desk_pos_find_key(g_desk_items[ui].raw_name);
        if (pi >= 0) {
            snprintf(g_desk_pos[pi].key, sizeof(g_desk_pos[0].key), "%.128s", name_u8);
            desk_pos_save();
        }
        if (g_desk_items[ui].kind == DK_LNK) {
            char lnk_lbl[128]; snprintf(lnk_lbl, sizeof(lnk_lbl), "%.120s", name_u8);
            char* dot = strrchr(lnk_lbl, '.'); if (dot) *dot = 0;
            char tp[340]; snprintf(tp, sizeof(tp), "%.320s.tmp", newp);
            int lfd = open(tp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (lfd >= 0) {
                FILE* lf = fdopen(lfd, "w");
                if (lf) {
                    int w1 = (fprintf(lf, "NAME=%s\n", lnk_lbl) > 0);
                    if (g_desk_items[ui].lnk_app >= 0) w1 = w1 && (fprintf(lf, "APP=%d\n", g_desk_items[ui].lnk_app) > 0);
                    if (g_desk_items[ui].lnk_path[0])  w1 = w1 && (fprintf(lf, "PATH=%s\n", g_desk_items[ui].lnk_path) > 0);
                    if (w1 && fflush(lf) == 0 && fclose(lf) == 0 && rename(tp, newp) == 0) { /* updated */ }
                    else unlink(tp);
                } else { close(lfd); unlink(tp); }
            }
        }
        g_inp_mode = 0;
        desk_refresh();
        show_toast("\324\340\351\353 \357\345\360\345\350\354\345\355\356\342\340\355.", 3);
        play_sound_async("ding"); g_need_redraw = 1; return;
    }
    if (g_inp_mode == INP_RENAME_FM) {
        int fi = g_inp_target_idx;
        if (fi < 0 || fi >= g_fm_ecnt) { g_inp_mode = 0; return; }
        const char* old_raw = g_fm_entries[fi].raw_name[0] ? g_fm_entries[fi].raw_name : g_fm_entries[fi].name;
        char oldp[320], newp[320];
        snprintf(oldp, sizeof(oldp), "%.175s/%.126s", g_fm_cur_dir, old_raw);
        snprintf(newp, sizeof(newp), "%.175s/%.126s", g_fm_cur_dir, name_u8);
        if (strcmp(oldp, newp) == 0) { g_inp_mode = 0; g_need_redraw = 1; return; }
        if (renameat2(AT_FDCWD, oldp, AT_FDCWD, newp, RENAME_NOREPLACE) != 0) {
            strcpy(g_inp_err, (errno == EEXIST) ? "\324\340\351\353 \361 \362\340\352\350\354 \350\354\345\355\345\354 \363\346\345 \361\363\371\345\361\362\342\363\345\362!" : "\315\345 \363\344\340\353\356\361\374 \357\345\360\345\350\354\345\355\356\342\340\362\374 \364\340\351\353.");
            play_sound_async("error"); g_need_redraw = 1; return;
        }
        if (strcmp(g_fm_cur_dir, KOS_DESKTOP_DIR) == 0) {
            int pi = desk_pos_find_key(old_raw);
            if (pi >= 0) { snprintf(g_desk_pos[pi].key, sizeof(g_desk_pos[0].key), "%.128s", name_u8); desk_pos_save(); }
        }
        if (has_ext_ci(newp, ".klnk")) {
            char lapp_s[64] = "", lpath_s[260] = "";
            FILE* rf = fopen(newp, "r");
            if (rf) {
                char lln[300];
                while (fgets(lln, sizeof(lln), rf)) {
                    size_t ll = strlen(lln); while (ll > 0 && (lln[ll-1]=='\n'||lln[ll-1]=='\r')) lln[--ll] = 0;
                    if (strncmp(lln, "APP=", 4) == 0) snprintf(lapp_s, sizeof(lapp_s), "%.60s", lln + 4);
                    else if (strncmp(lln, "PATH=", 5) == 0) snprintf(lpath_s, sizeof(lpath_s), "%.255s", lln + 5);
                }
                fclose(rf);
            }
            char lnk_lbl[128]; snprintf(lnk_lbl, sizeof(lnk_lbl), "%.120s", name_u8);
            char* dot = strrchr(lnk_lbl, '.'); if (dot) *dot = 0;
            char tp[340]; snprintf(tp, sizeof(tp), "%.320s.tmp", newp);
            int lfd = open(tp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (lfd >= 0) {
                FILE* lf = fdopen(lfd, "w");
                if (lf) {
                    int w1 = (fprintf(lf, "NAME=%s\n", lnk_lbl) > 0);
                    if (lapp_s[0])  w1 = w1 && (fprintf(lf, "APP=%s\n", lapp_s) > 0);
                    if (lpath_s[0]) w1 = w1 && (fprintf(lf, "PATH=%s\n", lpath_s) > 0);
                    if (w1 && fflush(lf) == 0 && fclose(lf) == 0 && rename(tp, newp) == 0) { /* ok */ }
                    else unlink(tp);
                } else { close(lfd); unlink(tp); }
            }
        }
        g_inp_mode = 0;
        fm_refresh(); desk_refresh();
        show_toast("\317\345\360\345\350\354\345\355\356\342\340\355\356.", 3);
        play_sound_async("ding"); g_need_redraw = 1; return;
    }

    /* Save As target folder */
    char dir[200];
    if (g_inp_dir_idx == 1)      snprintf(dir, sizeof(dir), "%s", KOS_DESKTOP_DIR);
    else if (g_inp_dir_idx == 2) snprintf(dir, sizeof(dir), "%s/Zagruzki", KOS_DRIVE_C);
    else                         snprintf(dir, sizeof(dir), "%s", KOS_DRIVE_C);
    mkdir(dir, 0755);

    if (g_inp_mode == INP_SAVEAS_NOTEPAD) {
        if (!strchr(name_u8, '.') || is_office_ext(name_u8) || is_archive_ext(name_u8) || is_image_ext(name_u8) ||
            has_ext_ci(name_u8, ".pdf") || has_ext_ci(name_u8, ".deb") || has_ext_ci(name_u8, ".exe") || has_ext_ci(name_u8, ".kpt")) {
            strncat(name_u8, ".txt", sizeof(name_u8) - strlen(name_u8) - 1);
        }
        g_note_readonly = 0;
        snprintf(g_note_dir, sizeof(g_note_dir), "%.175s", dir);
        snprintf(g_note_file, sizeof(g_note_file), "%.120s", name_u8);
        notepad_save();
        desk_refresh(); fm_refresh();
    } else if (g_inp_mode == INP_SAVEAS_EXCEL) {
        if (!has_ext_ci(name_u8, ".xlsx") && !has_ext_ci(name_u8, ".csv"))
            strncat(name_u8, ".xlsx", sizeof(name_u8) - strlen(name_u8) - 1);
        snprintf(g_xls.path, sizeof(g_xls.path), "%.160s/%.90s", dir, name_u8);
        utf8_to_cp1251(name_u8, g_xls.name, (int)sizeof(g_xls.name));
        xls_save_file();
        desk_refresh(); fm_refresh();
    } else if (g_inp_mode == INP_SAVEAS_PPT) {
        if (!has_ext_ci(name_u8, ".pptx") && !has_ext_ci(name_u8, ".kpt"))
            strncat(name_u8, ".pptx", sizeof(name_u8) - strlen(name_u8) - 1);
        snprintf(g_ppt.path, sizeof(g_ppt.path), "%.160s/%.90s", dir, name_u8);
        utf8_to_cp1251(name_u8, g_ppt.name, (int)sizeof(g_ppt.name));
        ppt_save_file();
        desk_refresh(); fm_refresh();
    }
    g_inp_mode = 0;
    g_need_redraw = 1;
}

static void inp_dlg_rect(int* ox, int* oy, int* ow, int* oh) {
    *ow = 440;
    *oh = (g_inp_mode == INP_RENAME_DESK || g_inp_mode == INP_RENAME_FM) ? 156 : 196;
    *ox = (g_scr_w - *ow) / 2;
    *oy = (g_scr_h - 32 - *oh) / 2;
}

static void draw_inp_dialog(void) {
    if (!g_inp_mode) return;
    int x, y, w, h;
    inp_dlg_rect(&x, &y, &w, &h);
    draw_soft_shadow(x, y, w, h);
    draw_bevel_box(x, y, w, h, C_FACE, 0);
    fill_hgrad(x + 4, y + 4, w - 8, 24, C_NAVY, C_SKY);
    draw_text_bold(x + 12, y + 8, g_inp_title, C_WHITE, 0);

    int fy = y + 38;
    if (g_inp_mode != INP_RENAME_DESK && g_inp_mode != INP_RENAME_FM) {
        draw_text(x + 16, fy, "\317\340\357\352\340:", C_INK, 0);
        draw_toggle_btn(x + 76,  fy - 4, 72,  24, "C:\\", g_inp_dir_idx == 0);
        draw_toggle_btn(x + 154, fy - 4, 134, 24, "\320\340\341\356\367\350\351 \361\362\356\353", g_inp_dir_idx == 1);
        draw_toggle_btn(x + 294, fy - 4, 130, 24, "\307\340\343\360\363\347\352\350", g_inp_dir_idx == 2);
        fy += 36;
    }
    draw_text(x + 16, fy, "\310\354\377 \364\340\351\353\340:", C_INK, 0);
    draw_bevel_box(x + 16, fy + 20, w - 32, 26, C_WHITE, 1);
    char show_b[88]; snprintf(show_b, sizeof(show_b), "%.48s_", g_inp_buf);
    draw_text(x + 24, fy + 25, show_b, C_INK, 0);
    if (g_inp_err[0]) draw_text_bold(x + 16, fy + 52, g_inp_err, C_RED, 0);

    draw_button(x + w - 216, y + h - 38, 102, 26, "\321\356\365\360\340\355\350\362\374");
    draw_button(x + w - 106, y + h - 38, 90,  26, "\316\362\354\345\355\340");
}

static int inp_dlg_handle_click(int mx, int my, int is_right) {
    if (!g_inp_mode) return 0;
    if (is_right) { g_inp_mode = 0; g_need_redraw = 1; return 1; }
    int x, y, w, h;
    inp_dlg_rect(&x, &y, &w, &h);
    if (!in_rect(mx, my, x, y, w, h) || in_rect(mx, my, x + w - 106, y + h - 38, 90, 26)) {
        g_inp_mode = 0; play_sound_async("click"); g_need_redraw = 1; return 1;
    }
    if (g_inp_mode != INP_RENAME_DESK && g_inp_mode != INP_RENAME_FM) {
        int fy = y + 34;
        if (in_rect(mx, my, x + 76,  fy, 72,  24)) { g_inp_dir_idx = 0; play_sound_async("click"); g_need_redraw = 1; return 1; }
        if (in_rect(mx, my, x + 154, fy, 134, 24)) { g_inp_dir_idx = 1; play_sound_async("click"); g_need_redraw = 1; return 1; }
        if (in_rect(mx, my, x + 294, fy, 130, 24)) { g_inp_dir_idx = 2; play_sound_async("click"); g_need_redraw = 1; return 1; }
    }
    if (in_rect(mx, my, x + w - 216, y + h - 38, 102, 26)) {
        inp_dlg_commit();
        return 1;
    }
    return 1;
}

static int inp_dlg_handle_key(int code, uint8_t ch, int ctrl) {
    if (!g_inp_mode) return 0;
    if (code == KEY_ESC) { g_inp_mode = 0; g_need_redraw = 1; return 1; }
    if (code == KEY_ENTER || ch == '\n') { inp_dlg_commit(); return 1; }
    if (ctrl && code == KEY_V && g_clipboard[0]) {
        append_str_capped(g_inp_buf, sizeof(g_inp_buf), g_clipboard);
        g_inp_err[0] = 0; g_need_redraw = 1; return 1;
    }
    size_t l = strlen(g_inp_buf);
    if (ch == '\b' && l > 0) { g_inp_buf[l - 1] = 0; g_inp_err[0] = 0; g_need_redraw = 1; return 1; }
    if (ch >= 32 && ch != '/' && ch != '\\' && ch != '|' && ch != ':' && l < 64) {
        g_inp_buf[l] = (char)ch; g_inp_buf[l + 1] = 0;
        g_inp_err[0] = 0; g_need_redraw = 1;
    }
    return 1;
}

/* ---- Desktop Right-Click Context Menu ---- */
#define CTX_W      216
#define CTX_SUB_W  224
#define CTX_ROW_H  24

static void ctx_menu_rect(int* ox, int* oy, int* ow, int* oh) {
    int rows = (g_ctx_open == 1) ? 6 : ((g_ctx_icon < 3) ? (g_ctx_icon == 1 ? 3 : 2) : 5);
    *ow = CTX_W;
    *oh = 10 + rows * CTX_ROW_H + ((g_ctx_open == 1) ? 12 : 0);
    *ox = g_ctx_x;
    *oy = g_ctx_y;
    if (*ox + *ow > g_scr_w - 6) *ox = g_scr_w - *ow - 6;
    if (*oy + *oh > g_scr_h - 36) *oy = g_scr_h - 36 - *oh;
    if (*ox < 4) *ox = 4;
    if (*oy < 4) *oy = 4;
}

static void ctx_sub_rect(int* ox, int* oy, int* ow, int* oh) {
    int mx, my, mw, mh;
    ctx_menu_rect(&mx, &my, &mw, &mh);
    *ow = CTX_SUB_W;
    *oh = 10 + 5 * CTX_ROW_H;
    *ox = mx + mw - 2;
    if (*ox + *ow > g_scr_w - 4) *ox = mx - *ow + 2;
    if (*ox < 4) *ox = 4;
    *oy = my;
    if (*oy + *oh > g_scr_h - 36) *oy = g_scr_h - 36 - *oh;
    if (*oy < 4) *oy = 4;
}

static void ctx_open_at(int mx, int my, int icon_idx) {
    sm_close(); g_vol_open = 0; g_brt_open = 0; g_tb_ctx_open = 0; g_lnk_dlg_open = 0; g_inp_mode = 0;
    g_ctx_x = mx; g_ctx_y = my;
    g_ctx_icon = icon_idx;
    g_ctx_open = (icon_idx >= 0) ? 2 : 1;
    g_ctx_sub  = 0;
    g_ctx_hover = -1;
    g_ctx_shover = -1;
    if (icon_idx >= 0) g_desk_sel = icon_idx;
    play_sound_async("click");
    g_need_redraw = 1;
}

static void draw_desktop_context_menu(void) {
    if (!g_ctx_open) return;
    int x, y, w, h;
    ctx_menu_rect(&x, &y, &w, &h);
    draw_soft_shadow(x, y, w, h);
    draw_bevel_box(x, y, w, h, C_FACE, 0);

    if (g_ctx_open == 1) {
        static const char* ITEMS[6] = {
            "\321\356\347\344\340\362\374                 >",
            "\316\341\355\356\342\350\362\374",
            "\302\361\362\340\342\350\362\374",
            "\323\357\356\360\377\344\356\367\350\362\374 \347\355\340\367\352\350",
            "\320\340\347\360\345\370\345\355\350\345 \375\352\360\340\355\340",
            "\317\345\360\361\356\355\340\353\350\347\340\366\350\377 (\316\341\356\350)"
        };
        int ry = y + 5;
        for (int i = 0; i < 6; i++) {
            if (i == 1 || i == 4) {
                fill_rect(x + 6, ry + 2, w - 12, 1, C_DARK);
                fill_rect(x + 6, ry + 3, w - 12, 1, C_WHITE);
                ry += 6;
            }
            int dis = (i == 2 && !g_fm_copy_src[0]);
            int hi  = (!dis && (g_ctx_hover == i || (i == 0 && g_ctx_sub)));
            if (hi) fill_rect(x + 4, ry, w - 8, CTX_ROW_H - 1, C_NAVY);
            draw_text(x + 14, ry + 4, ITEMS[i], dis ? C_MUTED : (hi ? C_WHITE : C_INK), 0);
            ry += CTX_ROW_H;
        }
        if (g_ctx_sub) {
            int sx, sy, sw, sh;
            ctx_sub_rect(&sx, &sy, &sw, &sh);
            draw_soft_shadow(sx, sy, sw, sh);
            draw_bevel_box(sx, sy, sw, sh, C_FACE, 0);
            static const char* SUBS[5] = {
                "\317\340\357\352\363",
                "\337\360\353\373\352 (.lnk)...",
                "\322\345\352\361\362\356\342\373\351 \344\356\352\363\354\345\355\362 (.txt)",
                "\322\340\341\353\350\366\363 Excel (.xlsx)",
                "\317\360\345\347\345\355\362\340\366\350\376 (.pptx)"
            };
            static const uint32_t SCOLS[5] = { 0x00E5B828u, C_BLUE, C_TEAL, 0x001D6F42u, 0x00D24726u };
            for (int k = 0; k < 5; k++) {
                int sry = sy + 5 + k * CTX_ROW_H;
                int hi = (g_ctx_shover == k);
                if (hi) fill_rect(sx + 4, sry, sw - 8, CTX_ROW_H - 1, C_NAVY);
                fill_rect(sx + 10, sry + 6, 11, 11, SCOLS[k]);
                draw_rect_outline(sx + 10, sry + 6, 11, 11, hi ? C_WHITE : C_BLACK);
                draw_text(sx + 28, sry + 4, SUBS[k], hi ? C_WHITE : C_INK, 0);
            }
        }
    } else if (g_ctx_open == 2) {
        if (g_ctx_icon < 3) {
            int cnt = (g_ctx_icon == 1) ? 3 : 2;
            const char* lbls[3] = { "\316\362\352\360\373\362\374", (g_ctx_icon == 1) ? "\316\367\350\361\362\350\362\374 \352\356\360\347\350\355\363" : "\316\341\355\356\342\350\362\374", "\316\341\355\356\342\350\362\374" };
            for (int i = 0; i < cnt; i++) {
                int ry = y + 5 + i * CTX_ROW_H;
                int hi = (g_ctx_hover == i);
                if (hi) fill_rect(x + 4, ry, w - 8, CTX_ROW_H - 1, C_NAVY);
                draw_text(x + 14, ry + 4, lbls[i], hi ? C_WHITE : C_INK, 0);
            }
        } else {
            static const char* UITEMS[5] = { "\316\362\352\360\373\362\374", "\317\345\360\345\350\354\345\355\356\342\340\362\374 (F2)", "\312\356\357\350\360\356\342\340\362\374", "\323\344\340\353\350\362\374 \342 \312\356\360\347\350\355\363", "\321\342\356\351\361\362\342\340" };
            for (int i = 0; i < 5; i++) {
                int ry = y + 5 + i * CTX_ROW_H;
                int hi = (g_ctx_hover == i);
                if (hi) fill_rect(x + 4, ry, w - 8, CTX_ROW_H - 1, C_NAVY);
                draw_text(x + 14, ry + 4, UITEMS[i], hi ? C_WHITE : (i == 3 ? C_RED : C_INK), 0);
            }
        }
    }
}

static void ctx_update_hover(int mx, int my) {
    if (!g_ctx_open) return;
    int old_h = g_ctx_hover, old_s = g_ctx_sub, old_sh = g_ctx_shover;
    int x, y, w, h;
    ctx_menu_rect(&x, &y, &w, &h);
    if (g_ctx_open == 1 && g_ctx_sub) {
        int sx, sy, sw, sh;
        ctx_sub_rect(&sx, &sy, &sw, &sh);
        if (in_rect(mx, my, sx, sy, sw, sh)) {
            int k = (my - (sy + 5)) / CTX_ROW_H;
            g_ctx_shover = (k >= 0 && k < 5) ? k : -1;
            if (g_ctx_shover != old_sh) g_need_redraw = 1;
            return;
        }
        g_ctx_shover = -1;
    }
    if (in_rect(mx, my, x, y, w, h)) {
        if (g_ctx_open == 1) {
            int ry = y + 5, found = -1;
            for (int i = 0; i < 6; i++) {
                if (i == 1 || i == 4) ry += 6;
                if (my >= ry && my < ry + CTX_ROW_H) { found = i; break; }
                ry += CTX_ROW_H;
            }
            g_ctx_hover = found;
            if (found == 0) g_ctx_sub = 1;
            else if (found > 0) g_ctx_sub = 0;
        } else {
            int cnt = (g_ctx_icon < 3) ? (g_ctx_icon == 1 ? 3 : 2) : 5;
            int k = (my - (y + 5)) / CTX_ROW_H;
            g_ctx_hover = (k >= 0 && k < cnt) ? k : -1;
        }
    } else {
        g_ctx_hover = -1;
    }
    if (g_ctx_hover != old_h || g_ctx_sub != old_s || g_ctx_shover != old_sh) g_need_redraw = 1;
}

static int ctx_handle_click(int mx, int my, int is_right) {
    if (!g_ctx_open) return 0;
    if (is_right) { g_ctx_open = 0; g_ctx_sub = 0; g_need_redraw = 1; return 0; }

    if (g_ctx_open == 1 && g_ctx_sub) {
        int sx, sy, sw, sh;
        ctx_sub_rect(&sx, &sy, &sw, &sh);
        if (in_rect(mx, my, sx, sy, sw, sh)) {
            int k = (my - (sy + 5)) / CTX_ROW_H;
            g_ctx_open = 0; g_ctx_sub = 0; g_need_redraw = 1;
            if (k == 0) desk_create_folder();
            else if (k == 1) { g_lnk_dlg_open = 1; play_sound_async("click"); }
            else if (k == 2) desk_create_txt();
            else if (k == 3) desk_create_xlsx();
            else if (k == 4) desk_create_pptx();
            return 1;
        }
    }

    int x, y, w, h;
    ctx_menu_rect(&x, &y, &w, &h);
    if (!in_rect(mx, my, x, y, w, h)) {
        g_ctx_open = 0; g_ctx_sub = 0; g_need_redraw = 1;
        return 1;
    }

    if (g_ctx_open == 1) {
        int ry = y + 5, hit = -1;
        for (int i = 0; i < 6; i++) {
            if (i == 1 || i == 4) ry += 6;
            if (my >= ry && my < ry + CTX_ROW_H) { hit = i; break; }
            ry += CTX_ROW_H;
        }
        if (hit == 0) {
            g_ctx_sub = !g_ctx_sub; play_sound_async("click"); g_need_redraw = 1;
            return 1;
        }
        g_ctx_open = 0; g_ctx_sub = 0; g_need_redraw = 1;
        if (hit == 1) { desk_refresh(); ext_drives_scan(); trash_refresh(); show_toast("\320\340\341\356\367\350\351 \361\362\356\353 \356\341\355\356\342\353\270\355.", 2); play_sound_async("click"); }
        else if (hit == 2) { desk_paste_clipboard(); }
        else if (hit == 3) { desk_pos_reset_all(); desk_refresh(); show_toast("\307\355\340\367\352\350 \363\357\356\360\377\344\356\367\345\355\373 \357\356 \361\345\362\352\345.", 2); play_sound_async("click"); }
        else if (hit == 4) { open_app(APP_DISPLAY); }
        else if (hit == 5) { open_app(APP_SETTINGS); }
        return 1;
    }

    int icon = g_ctx_icon;
    int hit = (my - (y + 5)) / CTX_ROW_H;
    g_ctx_open = 0; g_ctx_sub = 0; g_need_redraw = 1;
    if (icon < 3) {
        if (hit == 0) open_app(icon);
        else if (icon == 1 && hit == 1) { trash_empty_all(); }
        else { desk_refresh(); play_sound_async("click"); }
        return 1;
    }
    int ui = icon - 3;
    if (ui < 0 || ui >= g_desk_cnt) return 1;
    DeskItem* di = &g_desk_items[ui];
    char fp[320]; snprintf(fp, sizeof(fp), "%s/%.126s", KOS_DESKTOP_DIR, di->raw_name);
    if (hit == 0) {
        desk_open_user_item(ui);
    } else if (hit == 1) {
        char nm_cp[80]; utf8_to_cp1251(di->raw_name, nm_cp, (int)sizeof(nm_cp));
        inp_dlg_open(INP_RENAME_DESK, "\317\345\360\345\350\354\345\355\356\342\340\362\374 \364\340\351\353 / \357\340\357\352\363", nm_cp, ui);
    } else if (hit == 2) {
        if (di->kind == DK_DIR) { show_toast("\312\356\357\350\360\356\342\340\355\350\345 \357\340\357\356\352 \357\356\352\340 \355\345\344\356\361\362\363\357\355\356.", 3); play_sound_async("error"); }
        else {
            snprintf(g_fm_copy_src, sizeof(g_fm_copy_src), "%.316s", fp);
            snprintf(g_fm_copy_name, sizeof(g_fm_copy_name), "%.126s", di->raw_name);
            char msg[88]; snprintf(msg, sizeof(msg), "\321\352\356\357\350\360\356\342\340\355\356: %.44s", di->name);
            show_toast(msg, 3); play_sound_async("click");
        }
    } else if (hit == 3) {
        desk_delete_user_item(ui);
    } else if (hit == 4) {
        char sz[24], msg[120];
        if (di->kind == DK_DIR) strcpy(sz, "\317\340\357\352\340");
        else if (di->kind == DK_LNK) strcpy(sz, "\337\360\353\373\352");
        else fmt_bytes_ru(di->size, sz, sizeof(sz));
        snprintf(msg, sizeof(msg), "%.34s  (%s)", di->name, sz);
        show_toast(msg, 4); play_sound_async("click");
    }
    return 1;
}

static void lnk_dlg_rect(int* ox, int* oy, int* ow, int* oh) {
    *ow = 440; *oh = 250;
    *ox = (g_scr_w - *ow) / 2;
    *oy = (g_scr_h - 32 - *oh) / 2;
}

static void draw_lnk_dialog(void) {
    if (!g_lnk_dlg_open) return;
    int x, y, w, h;
    lnk_dlg_rect(&x, &y, &w, &h);
    draw_soft_shadow(x, y, w, h);
    draw_bevel_box(x, y, w, h, C_FACE, 0);
    fill_hgrad(x + 4, y + 4, w - 8, 24, C_NAVY, C_SKY);
    draw_text_bold(x + 12, y + 8, "\321\356\347\344\340\362\374 \377\360\353\373\352 \355\340 \360\340\341\356\367\345\354 \361\362\356\353\345", C_WHITE, 0);
    draw_text(x + 16, y + 36, "\302\373\341\345\360\350\362\345 \357\360\356\343\360\340\354\354\363 \344\353\377 \361\356\347\344\340\355\350\377 \377\360\353\373\352\340 (.lnk):", C_INK, 0);
    for (int i = 0; i < 8; i++) {
        int bx = x + 16 + (i % 2) * 208;
        int by = y + 60 + (i / 2) * 34;
        draw_button(bx, by, 200, 28, LNK_PRESETS[i].label);
        fill_rect(bx + 6, by + 8, 10, 10, LNK_PRESETS[i].col);
        draw_rect_outline(bx + 6, by + 8, 10, 10, C_BLACK);
    }
    draw_button(x + w - 104, y + h - 38, 88, 26, "\316\362\354\345\355\340");
}

static int lnk_dlg_handle_click(int mx, int my, int is_right) {
    if (!g_lnk_dlg_open) return 0;
    if (is_right) { g_lnk_dlg_open = 0; g_need_redraw = 1; return 1; }
    int x, y, w, h;
    lnk_dlg_rect(&x, &y, &w, &h);
    if (!in_rect(mx, my, x, y, w, h) || in_rect(mx, my, x + w - 104, y + h - 38, 88, 26)) {
        g_lnk_dlg_open = 0; play_sound_async("click"); g_need_redraw = 1; return 1;
    }
    for (int i = 0; i < 8; i++) {
        int bx = x + 16 + (i % 2) * 208;
        int by = y + 60 + (i / 2) * 34;
        if (in_rect(mx, my, bx, by, 200, 28)) {
            g_lnk_dlg_open = 0;
            desk_create_shortcut_preset(i);
            g_need_redraw = 1;
            return 1;
        }
    }
    return 1;
}


/* ---- Windows-10 Style Taskbar & Tab Right-Click Context Menu ---- */
static int g_tb_ctx_x     = 0;
static int g_tb_ctx_id    = -1;
static int g_tb_ctx_hover = -1;

static void tb_ctx_rect(int* ox, int* oy, int* ow, int* oh) {
    int rows = (g_tb_ctx_open == 1) ? 3 : 2;
    *ow = 196;
    *oh = 10 + rows * 24;
    *ox = g_tb_ctx_x;
    if (*ox + *ow > g_scr_w - 6) *ox = g_scr_w - *ow - 6;
    if (*ox < 4) *ox = 4;
    *oy = g_scr_h - 34 - *oh;
    if (*oy < 4) *oy = 4;
}

static void tb_ctx_open_at(int mx, int kind, int id) {
    sm_close(); g_vol_open = 0; g_brt_open = 0; g_ctx_open = 0; g_ctx_sub = 0; g_lnk_dlg_open = 0; g_inp_mode = 0;
    g_tb_ctx_open  = kind;
    g_tb_ctx_x     = mx;
    g_tb_ctx_id    = id;
    g_tb_ctx_hover = -1;
    int x, y, w, h; tb_ctx_rect(&x, &y, &w, &h);
    if (g_x11_mode && !g_headless) x11_iconify_overlapping(x, y, w, h);
    play_sound_async("click");
    g_need_redraw = 1;
}

static void draw_tb_context_menu(void) {
    if (!g_tb_ctx_open) return;
    int x, y, w, h; tb_ctx_rect(&x, &y, &w, &h);
    draw_soft_shadow(x, y, w, h);
    draw_bevel_box(x, y, w, h, C_FACE, 0);
    if (g_tb_ctx_open == 1) {
        static const char* ITEMS[3] = { "\304\350\361\357\345\362\367\345\360 \347\340\344\340\367", "\321\342\345\360\355\363\362\374 \342\361\345 (Win+D)", "\315\340\361\362\360\356\351\352\350" };
        for (int i = 0; i < 3; i++) {
            int ry = y + 5 + i * 24;
            int hi = (g_tb_ctx_hover == i);
            if (hi) fill_rect(x + 4, ry, w - 8, 23, C_NAVY);
            draw_text(x + 12, ry + 4, ITEMS[i], hi ? C_WHITE : C_INK, 0);
        }
    } else {
        int is_min = (g_tb_ctx_open == 2 && g_tb_ctx_id >= 0 && g_tb_ctx_id < APP_COUNT) ? g_wins[g_tb_ctx_id].minimized
                   : ((g_tb_ctx_open == 3 && g_tb_ctx_id >= 0 && g_tb_ctx_id < g_xwin_cnt) ? g_xwins[g_tb_ctx_id].hidden : 0);
        const char* lbl0 = is_min ? "\320\340\347\342\345\360\355\363\362\374" : "\321\342\345\360\355\363\362\374";
        const char* lbl1 = "\307\340\352\360\373\362\374 \356\352\355\356";
        for (int i = 0; i < 2; i++) {
            int ry = y + 5 + i * 24;
            int hi = (g_tb_ctx_hover == i);
            if (hi) fill_rect(x + 4, ry, w - 8, 23, C_NAVY);
            draw_text(x + 12, ry + 4, i == 0 ? lbl0 : lbl1, hi ? C_WHITE : (i == 1 ? C_RED : C_INK), 0);
        }
    }
}

static void tb_ctx_update_hover(int mx, int my) {
    if (!g_tb_ctx_open) return;
    int x, y, w, h; tb_ctx_rect(&x, &y, &w, &h);
    int rows = (g_tb_ctx_open == 1) ? 3 : 2;
    int nh = in_rect(mx, my, x, y, w, h) ? (my - (y + 5)) / 24 : -1;
    if (nh < 0 || nh >= rows) nh = -1;
    if (nh != g_tb_ctx_hover) { g_tb_ctx_hover = nh; g_need_redraw = 1; }
}

static void show_desktop_toggle(void);

static int tb_ctx_handle_click(int mx, int my, int is_right) {
    if (!g_tb_ctx_open) return 0;
    if (is_right) { g_tb_ctx_open = 0; g_need_redraw = 1; return 0; }
    int x, y, w, h; tb_ctx_rect(&x, &y, &w, &h);
    if (!in_rect(mx, my, x, y, w, h)) { g_tb_ctx_open = 0; g_need_redraw = 1; return 1; }
    int hit = (my - (y + 5)) / 24;
    int kind = g_tb_ctx_open, id = g_tb_ctx_id;
    g_tb_ctx_open = 0; g_need_redraw = 1;
    if (kind == 1) {
        if (hit == 0) open_app(APP_TASKMGR);
        else if (hit == 1) show_desktop_toggle();
        else if (hit == 2) open_app(APP_SETTINGS);
    } else if (kind == 2 && id >= 0 && id < APP_COUNT) {
        if (hit == 0) { if (g_wins[id].minimized) wm_focus(id); else wm_minimize(id); }
        else if (hit == 1) wm_close(id);
    } else if (kind == 3 && id >= 0 && id < g_xwin_cnt) {
        if (hit == 0) { if (g_xwins[id].hidden) x11_xwin_activate(g_xwins[id].xid); else x11_xwin_iconify(g_xwins[id].xid); }
        else if (hit == 1) {
            x11_xwin_close(g_xwins[id].xid, g_xwins[id].pid, 0);
            if (g_x11_mode && !g_headless) { usleep(30000); x11_refresh_clients(); }
        }
        play_sound_async("click");
    }
    return 1;
}

#endif