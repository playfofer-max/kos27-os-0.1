
#ifndef KOS27_PPT_H
#define KOS27_PPT_H

#define PPT_MAX_SLIDES 12
#define PPT_FIELDS     5 /* 0=Title, 1..4=Bullets / Subtitle / Columns */

typedef struct {
    char    f[PPT_FIELDS][76];
    uint8_t theme;  /* 0..5 */
    uint8_t layout; /* 0=\322\350\362\363\353\374\355\373\351, 1=\321\357\350\361\356\352 (4 \357\363\355\352\362\340), 2=\304\342\345 \352\356\353\356\355\352\350 */
} PptSlide;

typedef struct {
    PptSlide slides[PPT_MAX_SLIDES];
    int      cnt, cur, edit_f, presenting, inited, dirty, close_warn;
    char     path[260];
    char     name[64];
    char     status[88];
} PptState;

static PptState g_ppt;

static const char* PPT_THEMES[6]  = { "\321\350\355\377\377", "\322\270\354\355\340\377", "\301\350\347\355\345\361", "\310\347\363\354\360\363\344", "\307\340\352\340\362", "\303\360\340\364\350\362" };
static const char* PPT_LAYOUTS[3] = { "\322\350\362\363\353\374\355\373\351", "\321\357\350\361\356\352", "2 \352\356\353\356\355\352\350" };

static void ppt_theme_colors(uint8_t th, uint32_t* bg0, uint32_t* bg1, uint32_t* bar, uint32_t* tc, uint32_t* bc, uint32_t* acc) {
    switch (th % 6) {
        case 1: *bg0=0x00121826u; *bg1=0x001E2842u; *bar=0x004B308Cu; *tc=C_YELLOW; *bc=C_WHITE;  *acc=C_CYAN;   break;
        case 2: *bg0=0x00FFFFFFu; *bg1=0x00EEF2F7u; *bar=0x000A246Au; *tc=C_WHITE;  *bc=C_INK;    *acc=C_BLUE;   break;
        case 3: *bg0=0x000E3B2Eu; *bg1=0x001B5C48u; *bar=0x0009261Eu; *tc=C_WHITE;  *bc=0x00E8FFF4u; *acc=C_YELLOW; break;
        case 4: *bg0=0x00522038u; *bg1=0x008A3A28u; *bar=0x00331224u; *tc=C_WHITE;  *bc=0x00FFF2DCu; *acc=C_YELLOW; break;
        case 5: *bg0=0x002B3038u; *bg1=0x003D4450u; *bar=0x001C2026u; *tc=C_WHITE;  *bc=C_LIGHT;  *acc=C_SKY;    break;
        default:*bg0=0x000A246Au; *bg1=0x001A4A96u; *bar=0x00061848u; *tc=C_WHITE;  *bc=C_WHITE;  *acc=C_YELLOW; break;
    }
}

static int ppt_write_kpt_file(const char* dst_path) {
    char tmp[280]; snprintf(tmp, sizeof(tmp), "%.260s.tmp", dst_path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return 0;
    FILE* fp = fdopen(fd, "w");
    if (!fp) { close(fd); unlink(tmp); return 0; }
    int ok = (fprintf(fp, "KPT1 %d\n", g_ppt.cnt) > 0);
    for (int i = 0; ok && i < g_ppt.cnt; i++) {
        if (fprintf(fp, "SLIDE %u %u\n", g_ppt.slides[i].theme, g_ppt.slides[i].layout) <= 0) ok = 0;
        for (int k = 0; ok && k < PPT_FIELDS; k++) {
            char clean[76]; memcpy(clean, g_ppt.slides[i].f[k], 76); clean[75] = 0;
            for (int j = 0; clean[j]; j++) if (clean[j] == '\n' || clean[j] == '\r') clean[j] = ' ';
            if (fprintf(fp, "%s\n", clean) <= 0) ok = 0;
        }
    }
    int fl = fflush(fp);
    int sy = (ok && fl == 0) ? fdatasync(fileno(fp)) : -1;
    int cl = fclose(fp);
    if (!ok || fl != 0 || sy != 0 || cl != 0 || rename(tmp, dst_path) != 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}

static void ppt_save_file(void) {
    if (!g_ppt.path[0]) {
        snprintf(g_ppt.path, sizeof(g_ppt.path), "%s/Prezentaciya.kpt", KOS_DRIVE_C);
        strcpy(g_ppt.name, "Prezentaciya.kpt");
    }
    if (has_ext_ci(g_ppt.path, ".pptx") && !g_headless) {
        char ktmp[64] = "/tmp/kos27_ppt_XXXXXX";
        int kfd = mkostemp(ktmp, O_CLOEXEC);
        if (kfd < 0) { strcpy(g_ppt.status, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 \357\360\345\347\345\355\362\340\366\350\350!"); play_sound_async("error"); return; }
        close(kfd);
        if (!ppt_write_kpt_file(ktmp)) {
            unlink(ktmp);
            strcpy(g_ppt.status, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 \357\360\345\347\345\355\362\340\366\350\350!");
            play_sound_async("error");
            return;
        }
        int ok = 0;
        pid_t pid = fork();
        if (pid == 0) {
            int dn = open("/dev/null", O_RDWR | O_CLOEXEC);
            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); close(dn); }
            execlp("python3", "python3", "/usr/local/bin/kos27-office.py", "pptx-save", g_ppt.path, ktmp, (char*)NULL);
            _exit(127);
        } else if (pid > 0) {
            int st = 0;
            if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
        }
        unlink(ktmp);
        if (ok) { g_ppt.dirty = 0; g_ppt.close_warn = 0; snprintf(g_ppt.status, sizeof(g_ppt.status), "\321\356\365\360\340\355\345\355\356 PowerPoint (.pptx): %.38s", g_ppt.name); play_sound_async("ding"); }
        else    { strcpy(g_ppt.status, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 .pptx!"); play_sound_async("error"); }
        return;
    }
    if (ppt_write_kpt_file(g_ppt.path)) {
        g_ppt.dirty = 0; g_ppt.close_warn = 0;
        snprintf(g_ppt.status, sizeof(g_ppt.status), "\321\356\365\360\340\355\345\355\356 \355\340 \344\350\361\352: %.48s", g_ppt.name);
        play_sound_async("ding");
    } else {
        strcpy(g_ppt.status, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 \357\360\345\347\345\355\362\340\366\350\350!");
        play_sound_async("error");
    }
}

static int ppt_parse_kpt_stream(FILE* fp, int is_utf8) {
    char hdr[64] = "";
    if (!fgets(hdr, sizeof(hdr), fp)) return 0;
    int cnt = 0;
    if (sscanf(hdr, "KPT1 %d", &cnt) != 1 || cnt < 1 || cnt > PPT_MAX_SLIDES) return 0;
    int loaded = 0;
    for (int i = 0; i < cnt; i++) {
        char sh[64] = "";
        unsigned th = 0, ly = 1;
        if (!fgets(sh, sizeof(sh), fp) || sscanf(sh, "SLIDE %u %u", &th, &ly) != 2) break;
        g_ppt.slides[i].theme = (uint8_t)(th % 6); g_ppt.slides[i].layout = (uint8_t)(ly % 3);
        for (int k = 0; k < PPT_FIELDS; k++) {
            char raw_l[160] = "";
            if (!fgets(raw_l, sizeof(raw_l), fp)) raw_l[0] = 0;
            size_t l = strlen(raw_l);
            while (l > 0 && (raw_l[l-1]=='\n'||raw_l[l-1]=='\r')) raw_l[--l] = 0;
            if (is_utf8) utf8_to_cp1251(raw_l, g_ppt.slides[i].f[k], 76);
            else snprintf(g_ppt.slides[i].f[k], 76, "%.75s", raw_l);
        }
        loaded++;
    }
    return loaded;
}

static int ppt_open_path(const char* full_path, const char* display_name) {
    char p_cp[260], n_cp[64];
    snprintf(p_cp, sizeof(p_cp), "%.256s", full_path);
    snprintf(n_cp, sizeof(n_cp), "%.60s", display_name ? display_name : "Prezentaciya.pptx");
    memset(&g_ppt, 0, sizeof(g_ppt));
    g_ppt.inited = 1;
    snprintf(g_ppt.path, sizeof(g_ppt.path), "%.256s", p_cp);
    utf8_to_cp1251(n_cp, g_ppt.name, (int)sizeof(g_ppt.name));

    int loaded = 0;
    if (has_ext_ci(p_cp, ".pptx") && !g_headless) {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_WRONLY | O_CLOEXEC);
                if (dn >= 0) { dup2(dn, 2); close(dn); }
                execlp("python3", "python3", "/usr/local/bin/kos27-office.py", "pptx-load", p_cp, (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) { loaded = ppt_parse_kpt_stream(fp, 1); fclose(fp); }
                else close(pfd[0]);
                int st = 0; waitpid(pid, &st, 0);
            } else { close(pfd[0]); close(pfd[1]); }
        }
    } else {
        FILE* fp = fopen(p_cp, "r");
        if (fp) { loaded = ppt_parse_kpt_stream(fp, 0); fclose(fp); }
    }
    if (loaded > 0) {
        g_ppt.cnt = loaded;
        snprintf(g_ppt.status, sizeof(g_ppt.status), "\316\362\352\360\373\362\340 \357\360\345\347\345\355\362\340\366\350\377: %.42s", g_ppt.name);
        return 1;
    }
    g_ppt.cnt = 1;
    g_ppt.slides[0].theme = 0; g_ppt.slides[0].layout = 0;
    strcpy(g_ppt.slides[0].f[0], "\315\356\342\340\377 \357\360\345\347\345\355\362\340\366\350\377 KOS27");
    strcpy(g_ppt.slides[0].f[1], "\315\340\346\354\350\362\345 \355\340 \362\345\352\361\362, \367\362\356\341\373 \356\362\360\345\344\340\352\362\350\360\356\342\340\362\374");
    snprintf(g_ppt.status, sizeof(g_ppt.status), "\315\356\342\340\377 \357\360\345\347\345\355\362\340\366\350\377: %.42s", g_ppt.name);
    return 0;
}

static int ppt_load_file(void) {
    char p[160]; snprintf(p, sizeof(p), "%s/Prezentaciya.kpt", KOS_DRIVE_C);
    if (access(p, R_OK) != 0) return 0;
    return ppt_open_path(p, "Prezentaciya.kpt");
}

static void ppt_init(const char* username) {
    if (ppt_load_file()) return;
    memset(&g_ppt, 0, sizeof(g_ppt)); g_ppt.inited = 1; g_ppt.cnt = 3;
    snprintf(g_ppt.path, sizeof(g_ppt.path), "%s/Prezentaciya.kpt", KOS_DRIVE_C); strcpy(g_ppt.name, "Prezentaciya.kpt");
    g_ppt.slides[0].theme = 0; g_ppt.slides[0].layout = 0;
    strcpy(g_ppt.slides[0].f[0], "\314\356\377 \357\360\345\347\345\355\362\340\366\350\377 \342 KOS27");
    snprintf(g_ppt.slides[0].f[1], 76, "\317\356\344\343\356\362\356\342\350\353: %.40s", username);
    strcpy(g_ppt.slides[0].f[2], "\312\353\350\352\355\350\362\345 \357\360\377\354\356 \355\340 \362\345\352\361\362 \361\353\340\351\344\340, \367\362\356\341\373 \350\347\354\345\355\350\362\374 \345\343\356");

    g_ppt.slides[1].theme = 2; g_ppt.slides[1].layout = 1;
    strcpy(g_ppt.slides[1].f[0], "\316\361\355\356\342\355\373\345 \350\344\345\350 \357\360\356\345\352\362\340");
    strcpy(g_ppt.slides[1].f[1], "\323\344\356\341\355\356\345 \360\345\344\340\352\362\350\360\356\342\340\355\350\345 \357\360\377\354\356 \355\340 \361\353\340\351\344\345");
    strcpy(g_ppt.slides[1].f[2], "6 \352\360\340\361\350\342\373\365 \362\345\354 \356\364\356\360\354\353\345\355\350\377 \350 3 \354\340\352\345\362\340 \361\353\340\351\344\340");
    strcpy(g_ppt.slides[1].f[3], "\317\356\353\355\356\375\352\360\340\355\355\373\351 \357\356\352\340\347 \357\356 \352\353\340\342\350\370\345 F5");
    strcpy(g_ppt.slides[1].f[4], "\300\342\362\356\354\340\362\350\367\345\361\352\356\345 \361\356\365\360\340\355\345\355\350\345 \342 C:\\Prezentaciya.kpt");

    g_ppt.slides[2].theme = 3; g_ppt.slides[2].layout = 2;
    strcpy(g_ppt.slides[2].f[0], "\321\360\340\342\355\345\355\350\345 \350 \350\362\356\343\350");
    strcpy(g_ppt.slides[2].f[1], "\317\353\376\361\373: \341\373\361\362\360\356, \352\360\340\361\350\342\356, \341\345\347 \353\350\370\355\345\343\356");
    strcpy(g_ppt.slides[2].f[2], "Wi-Fi, VPN, \312\340\354\345\360\340 \350 \354\355\356\343\356\347\340\344\340\367\355\356\361\362\374");
    strcpy(g_ppt.slides[2].f[3], "\317\353\340\355\373: \344\356\341\340\342\350\362\374 \341\356\353\374\370\345 \361\353\340\351\344\356\342 (+ \321\353\340\351\344)");
    strcpy(g_ppt.slides[2].f[4], "\321\357\340\361\350\341\356 \347\340 \342\355\350\354\340\355\350\345!");
    strcpy(g_ppt.status, "\312\353\350\352\355\350\362\345 \355\340 \353\376\341\363\376 \361\362\360\356\352\363 \355\340 \361\353\340\351\344\345 \344\353\377 \342\342\356\344\340. F5 - \357\356\352\340\347.");
}

static void ppt_add_slide(int duplicate) {
    if (g_ppt.cnt >= PPT_MAX_SLIDES) { strcpy(g_ppt.status, "\314\340\352\361\350\354\363\354 12 \361\353\340\351\344\356\342."); play_sound_async("error"); return; }
    int ns = g_ppt.cnt++;
    if (duplicate) {
        g_ppt.slides[ns] = g_ppt.slides[g_ppt.cur];
        strcpy(g_ppt.status, "\321\353\340\351\344 \344\363\341\353\350\360\356\342\340\355.");
    } else {
        memset(&g_ppt.slides[ns], 0, sizeof(PptSlide));
        g_ppt.slides[ns].theme = (uint8_t)(ns % 6); g_ppt.slides[ns].layout = 1;
        snprintf(g_ppt.slides[ns].f[0], 76, "\315\356\342\373\351 \361\353\340\351\344 %d", ns + 1);
        strcpy(g_ppt.slides[ns].f[1], "\317\345\360\342\373\351 \357\363\355\352\362");
        strcpy(g_ppt.slides[ns].f[2], "\302\362\356\360\356\351 \357\363\355\352\362");
        strcpy(g_ppt.status, "\304\356\341\340\342\353\345\355 \355\356\342\373\351 \361\353\340\351\344.");
    }
    g_ppt.cur = ns; g_ppt.edit_f = 0; g_ppt.dirty = 1; g_ppt.close_warn = 0; play_sound_async("click");
}

static void ppt_del_slide(void) {
    if (g_ppt.cnt <= 1) { strcpy(g_ppt.status, "\315\345\353\374\347\377 \363\344\340\353\350\362\374 \357\356\361\353\345\344\355\350\351 \361\353\340\351\344."); play_sound_async("error"); return; }
    for (int i = g_ppt.cur; i < g_ppt.cnt - 1; i++) g_ppt.slides[i] = g_ppt.slides[i + 1];
    g_ppt.cnt--; if (g_ppt.cur >= g_ppt.cnt) g_ppt.cur = g_ppt.cnt - 1;
    strcpy(g_ppt.status, "\321\353\340\351\344 \363\344\340\353\270\355."); g_ppt.dirty = 1; g_ppt.close_warn = 0; play_sound_async("click");
}

static void ppt_move_slide(int dir) {
    int dst = g_ppt.cur + dir;
    if (dst < 0 || dst >= g_ppt.cnt) return;
    PptSlide tmp = g_ppt.slides[g_ppt.cur];
    g_ppt.slides[g_ppt.cur] = g_ppt.slides[dst];
    g_ppt.slides[dst] = tmp;
    g_ppt.cur = dst; g_ppt.dirty = 1; g_ppt.close_warn = 0; play_sound_async("click");
}

static void ppt_draw_slide(int x, int y, int w, int h, const PptSlide* sl, int full, int edit_field) {
    uint32_t bg0, bg1, bar, tc, bc, acc;
    ppt_theme_colors(sl->theme, &bg0, &bg1, &bar, &tc, &bc, &acc);
    for (int r = 0; r < h; r++) fill_rect(x, y + r, w, 1, rgb_lerp(bg0, bg1, r, h));

    if (sl->layout == 0) {
        /* \322\350\362\363\353\374\355\373\351 \361\353\340\351\344 (Title centered + Subtitle + Footer note) */
        fill_rect(x, y + h/2 - (full?52:24), w, 3, acc);
        int ty = y + h/2 - (full?96:46);
        int tw = text_width(sl->f[0], 0);
        if (edit_field == 0) draw_rect_outline(x + 20, ty - 6, w - 40, 28, acc);
        draw_text_bold(x + (w - tw)/2, ty, sl->f[0], tc, 0);
        int sy = y + h/2 - (full?26:8), sw = text_width(sl->f[1], 0);
        if (edit_field == 1) draw_rect_outline(x + 20, sy - 6, w - 40, 26, acc);
        draw_text(x + (w - sw)/2, sy, sl->f[1], bc, 0);
        int ny = y + h - (full?90:48), nw = text_width(sl->f[2], 0);
        if (edit_field == 2) draw_rect_outline(x + 20, ny - 6, w - 40, 26, acc);
        draw_text(x + (w - nw)/2, ny, sl->f[2], acc, 0);
    } else if (sl->layout == 1) {
        /* \321\357\350\361\356\352 (Header bar + 4 Bullet points) */
        int hh = full ? 82 : 46;
        fill_rect(x, y, w, hh, bar); fill_rect(x, y + hh, w, 3, acc);
        if (edit_field == 0) draw_rect_outline(x + 12, y + (full?22:10), w - 24, 26, acc);
        draw_text_bold(x + (full?36:18), y + (full?28:15), sl->f[0], tc, 0);
        int step = full ? 72 : 42, by0 = y + hh + (full ? 42 : 22);
        for (int i = 1; i <= 4; i++) {
            int by = by0 + (i - 1) * step;
            if (edit_field == i) draw_rect_outline(x + 14, by - 5, w - 28, 26, acc);
            if (sl->f[i][0] || edit_field == i) {
                fill_rect(x + (full?36:20), by + 4, 8, 8, acc);
                draw_text(x + (full?56:36), by, sl->f[i][0] ? sl->f[i] : "(\357\363\361\362\356\351 \357\363\355\352\362)", bc, 0);
            }
        }
    } else {
        /* \304\342\345 \352\356\353\356\355\352\350 (Header bar + Left card [1,2] & Right card [3,4]) */
        int hh = full ? 82 : 46;
        fill_rect(x, y, w, hh, bar); fill_rect(x, y + hh, w, 3, acc);
        if (edit_field == 0) draw_rect_outline(x + 12, y + (full?22:10), w - 24, 26, acc);
        draw_text_bold(x + (full?36:18), y + (full?28:15), sl->f[0], tc, 0);
        int cw = (w - 42) / 2, ch = h - hh - (full ? 84 : 34), cy = y + hh + 16;
        draw_rect_outline(x + 14, cy, cw, ch, acc);
        draw_rect_outline(x + 28 + cw, cy, cw, ch, acc);
        for (int k = 0; k < 2; k++) {
            int ry = cy + 20 + k * (full ? 76 : 48);
            if (edit_field == 1 + k) draw_rect_outline(x + 20, ry - 5, cw - 12, 26, C_YELLOW);
            draw_text(x + 26, ry, sl->f[1 + k], bc, 0);
            if (edit_field == 3 + k) draw_rect_outline(x + 34 + cw, ry - 5, cw - 12, 26, C_YELLOW);
            draw_text(x + 40 + cw, ry, sl->f[3 + k], bc, 0);
        }
    }
    if (!full) draw_rect_outline(x, y, w, h, C_BLACK);
}

#endif
