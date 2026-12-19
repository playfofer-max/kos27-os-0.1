#ifndef KOS27_EXCEL_H
#define KOS27_EXCEL_H

#define XLS_COLS 8
#define XLS_ROWS 20

typedef struct {
    char   raw[XLS_ROWS][XLS_COLS][48];
    char   val[XLS_ROWS][XLS_COLS][48];
    double num[XLS_ROWS][XLS_COLS];
    int    is_num[XLS_ROWS][XLS_COLS];
    int    cur_r, cur_c;
    int    scroll_r;
    int    inited;
    char   path[260];
    char   name[64];
    char   status[96];
    int    dirty, close_warn;
} ExcelState;

static ExcelState g_xls;

static int xls_parse_cell_ref(const char* s, int* out_r, int* out_c, const char** endp) {
    if (!s || !s[0]) return 0;
    char ch = s[0];
    int c = -1;
    if (ch >= 'A' && ch <= 'H') c = ch - 'A';
    else if (ch >= 'a' && ch <= 'h') c = ch - 'a';
    else return 0;
    if (s[1] < '0' || s[1] > '9') return 0;
    int r = 0;
    const char* p = s + 1;
    while (*p >= '0' && *p <= '9') {
        if (r < 1000) r = r * 10 + (*p - '0');
        p++;
    }
    if (r < 1 || r > XLS_ROWS) return 0;
    *out_r = r - 1;
    *out_c = c;
    if (endp) *endp = p;
    return 1;
}

static int xls_parse_number(const char* s, double* out) {
    if (!s || !s[0]) return 0;
    char tmp[48];
    int j = 0;
    for (int i = 0; s[i] && j < 46; i++) {
        if (s[i] == ' ') continue;
        tmp[j++] = (s[i] == ',') ? '.' : s[i];
    }
    tmp[j] = 0;
    if (!tmp[0]) return 0;
    char* ep = NULL;
    double v = strtod(tmp, &ep);
    if (!ep || ep == tmp || *ep != 0) return 0;
    if (!(v == v) || v > 1e100 || v < -1e100) return 0;
    *out = v;
    return 1;
}

static void xls_fmt_num(double v, char* out, size_t n) {
    if (!(v == v)) { snprintf(out, n, "#ERR"); return; }
    if (v > -0.000001 && v < 0.000001) v = 0.0;
    if (v <= -1e12 || v >= 1e12) {
        snprintf(out, n, "%.6g", v);
        return;
    }
    long long iv = (long long)(v >= 0 ? (v + 0.5) : (v - 0.5));
    double diff = v - (double)iv;
    if (diff < 0) diff = -diff;
    if (diff < 1e-6) {
        snprintf(out, n, "%lld", iv);
    } else {
        long long cents = (long long)(v >= 0 ? (v * 100.0 + 0.5) : (v * 100.0 - 0.5));
        int neg = (cents < 0);
        if (neg) cents = -cents;
        snprintf(out, n, "%s%lld.%02lld", neg ? "-" : "", cents / 100LL, cents % 100LL);
    }
}

typedef struct {
    const char* p;
    int err;
    int depth;
    int self_r, self_c;
} XlsParser;

static double xls_parse_expr(XlsParser* ps);

static double xls_parse_func(XlsParser* ps, int fn_kind) {
    while (*ps->p == ' ') ps->p++;
    if (*ps->p != '(') { ps->err = 1; return 0.0; }
    ps->p++;
    while (*ps->p == ' ') ps->p++;
    int r1, c1, r2, c2;
    if (!xls_parse_cell_ref(ps->p, &r1, &c1, &ps->p)) { ps->err = 1; return 0.0; }
    while (*ps->p == ' ') ps->p++;
    if (*ps->p == ':') {
        ps->p++;
        while (*ps->p == ' ') ps->p++;
        if (!xls_parse_cell_ref(ps->p, &r2, &c2, &ps->p)) { ps->err = 1; return 0.0; }
    } else {
        r2 = r1; c2 = c1;
    }
    while (*ps->p == ' ') ps->p++;
    if (*ps->p == ')') ps->p++;
    else { ps->err = 1; return 0.0; }

    if (r1 > r2) { int t = r1; r1 = r2; r2 = t; }
    if (c1 > c2) { int t = c1; c1 = c2; c2 = t; }
    double acc = 0.0, mn = 1e30, mx = -1e30;
    int cnt = 0;
    for (int rr = r1; rr <= r2; rr++) {
        for (int cc = c1; cc <= c2; cc++) {
            if (rr == ps->self_r && cc == ps->self_c) continue;
            if (g_xls.is_num[rr][cc]) {
                double v = g_xls.num[rr][cc];
                acc += v;
                if (v < mn) mn = v;
                if (v > mx) mx = v;
                cnt++;
            }
        }
    }
    if (fn_kind == 1) return acc;
    if (fn_kind == 2) return (cnt > 0) ? (acc / (double)cnt) : 0.0;
    if (fn_kind == 3) return (cnt > 0) ? mn : 0.0;
    if (fn_kind == 4) return (cnt > 0) ? mx : 0.0;
    return (double)cnt;
}

static int xls_cp1251_ieq_prefix(const char* s, const char* upper_cp, size_t n) {
    for (size_t i = 0; i < n; i++) {
        uint8_t a = (uint8_t)s[i], b = (uint8_t)upper_cp[i];
        if (!a) return 0;
        if (a >= 'a' && a <= 'z') a = (uint8_t)(a - 32);
        else if (a >= 0xE0) a = (uint8_t)(a - 32);
        else if (a == 0xB8) a = 0xA8;
        if (a != b) return 0;
    }
    return 1;
}

static double xls_parse_primary(XlsParser* ps) {
    while (*ps->p == ' ') ps->p++;
    if (ps->depth > 16) { ps->err = 1; return 0.0; }
    if (*ps->p == '+') { ps->p++; return xls_parse_primary(ps); }
    if (*ps->p == '-') { ps->p++; return -xls_parse_primary(ps); }
    if (*ps->p == '(') {
        ps->p++; ps->depth++;
        double v = xls_parse_expr(ps);
        ps->depth--;
        while (*ps->p == ' ') ps->p++;
        if (*ps->p == ')') ps->p++;
        else ps->err = 1;
        return v;
    }
    if (strncasecmp(ps->p, "SUM(", 4) == 0)     { ps->p += 3; return xls_parse_func(ps, 1); }
    if (xls_cp1251_ieq_prefix(ps->p, "\321\323\314\314(", 5))   { ps->p += 4; return xls_parse_func(ps, 1); }
    if (strncasecmp(ps->p, "AVERAGE(", 8) == 0) { ps->p += 7; return xls_parse_func(ps, 2); }
    if (strncasecmp(ps->p, "AVG(", 4) == 0)     { ps->p += 3; return xls_parse_func(ps, 2); }
    if (xls_cp1251_ieq_prefix(ps->p, "\321\320\307\315\300\327(", 7)) { ps->p += 6; return xls_parse_func(ps, 2); }
    if (strncasecmp(ps->p, "MIN(", 4) == 0)     { ps->p += 3; return xls_parse_func(ps, 3); }
    if (xls_cp1251_ieq_prefix(ps->p, "\314\310\315(", 4))    { ps->p += 3; return xls_parse_func(ps, 3); }
    if (strncasecmp(ps->p, "MAX(", 4) == 0)     { ps->p += 3; return xls_parse_func(ps, 4); }
    if (xls_cp1251_ieq_prefix(ps->p, "\314\300\312\321(", 5))   { ps->p += 4; return xls_parse_func(ps, 4); }
    if (strncasecmp(ps->p, "COUNT(", 6) == 0)   { ps->p += 5; return xls_parse_func(ps, 5); }
    if (xls_cp1251_ieq_prefix(ps->p, "\321\327\305\322(", 5))   { ps->p += 4; return xls_parse_func(ps, 5); }

    int r, c;
    if (xls_parse_cell_ref(ps->p, &r, &c, &ps->p)) {
        if (r == ps->self_r && c == ps->self_c) { ps->err = 1; return 0.0; }
        return g_xls.is_num[r][c] ? g_xls.num[r][c] : 0.0;
    }
    char tmp[48]; int j = 0, has_d = 0;
    while ((*ps->p >= '0' && *ps->p <= '9') || *ps->p == '.' || *ps->p == ',') {
        if (*ps->p >= '0' && *ps->p <= '9') has_d = 1;
        if (j < 46) tmp[j++] = (*ps->p == ',') ? '.' : *ps->p;
        ps->p++;
    }
    tmp[j] = 0;
    if (!has_d) { ps->err = 1; return 0.0; }
    return strtod(tmp, NULL);
}

static double xls_parse_term(XlsParser* ps) {
    double v = xls_parse_primary(ps);
    while (!ps->err) {
        while (*ps->p == ' ') ps->p++;
        if (*ps->p == '*') { ps->p++; v *= xls_parse_primary(ps); }
        else if (*ps->p == '/') {
            ps->p++;
            double rhs = xls_parse_primary(ps);
            if (!ps->err) {
                if (rhs > -1e-12 && rhs < 1e-12) { ps->err = 2; return 0.0; }
                v /= rhs;
            }
        } else break;
    }
    return v;
}

static double xls_parse_expr(XlsParser* ps) {
    double v = xls_parse_term(ps);
    while (!ps->err) {
        while (*ps->p == ' ') ps->p++;
        if (*ps->p == '+') { ps->p++; v += xls_parse_term(ps); }
        else if (*ps->p == '-') { ps->p++; v -= xls_parse_term(ps); }
        else break;
    }
    return v;
}

static void xls_recalc(void) {
    for (int pass = 0; pass < 3; pass++) {
        for (int r = 0; r < XLS_ROWS; r++) {
            for (int c = 0; c < XLS_COLS; c++) {
                const char* raw = g_xls.raw[r][c];
                if (!raw[0]) {
                    g_xls.val[r][c][0] = 0;
                    g_xls.num[r][c] = 0.0;
                    g_xls.is_num[r][c] = 0;
                    continue;
                }
                if (raw[0] != '=') {
                    double dv = 0.0;
                    if (xls_parse_number(raw, &dv)) {
                        g_xls.num[r][c] = dv;
                        g_xls.is_num[r][c] = 1;
                        xls_fmt_num(dv, g_xls.val[r][c], sizeof(g_xls.val[r][c]));
                    } else {
                        g_xls.num[r][c] = 0.0;
                        g_xls.is_num[r][c] = 0;
                        memcpy(g_xls.val[r][c], raw, 47);
                        g_xls.val[r][c][47] = 0;
                    }
                    continue;
                }
                XlsParser ps;
                ps.p = raw + 1; ps.err = 0; ps.depth = 0; ps.self_r = r; ps.self_c = c;
                double res = xls_parse_expr(&ps);
                while (*ps.p == ' ') ps.p++;
                if (*ps.p != 0 && ps.err == 0) ps.err = 1;
                if (ps.err == 2) {
                    g_xls.is_num[r][c] = 0;
                    strcpy(g_xls.val[r][c], "#\304\305\313/0!");
                } else if (ps.err != 0 || !(res == res)) {
                    g_xls.is_num[r][c] = 0;
                    strcpy(g_xls.val[r][c], "#\324\316\320\314!");
                } else {
                    g_xls.num[r][c] = res;
                    g_xls.is_num[r][c] = 1;
                    xls_fmt_num(res, g_xls.val[r][c], sizeof(g_xls.val[r][c]));
                }
            }
        }
    }
}

static void xls_sanitize_cell(char* s) {
    for (int i = 0; s[i]; i++) {
        if (s[i] == '\n' || s[i] == '\r' || s[i] == '|') s[i] = ' ';
    }
}

static void xls_load_demo(void) {
    memset(g_xls.raw, 0, sizeof(g_xls.raw));
    strcpy(g_xls.raw[0][0], "\321\362\340\362\374\377 \360\340\361\365\356\344\356\342"); strcpy(g_xls.raw[0][1], "\312\356\353-\342\356");
    strcpy(g_xls.raw[0][2], "\326\345\355\340");            strcpy(g_xls.raw[0][3], "\321\363\354\354\340");
    strcpy(g_xls.raw[1][0], "\317\360\356\344\363\352\362\373");        strcpy(g_xls.raw[1][1], "4");  strcpy(g_xls.raw[1][2], "850");  strcpy(g_xls.raw[1][3], "=B2*C2");
    strcpy(g_xls.raw[2][0], "\310\355\362\345\360\355\345\362");        strcpy(g_xls.raw[2][1], "1");  strcpy(g_xls.raw[2][2], "700");  strcpy(g_xls.raw[2][3], "=B3*C3");
    strcpy(g_xls.raw[3][0], "\322\360\340\355\361\357\356\360\362");       strcpy(g_xls.raw[3][1], "20"); strcpy(g_xls.raw[3][2], "55");   strcpy(g_xls.raw[3][3], "=B4*C4");
    strcpy(g_xls.raw[4][0], "\310\322\316\303\316:");          strcpy(g_xls.raw[4][1], "=SUM(B2:B4)"); strcpy(g_xls.raw[4][3], "=SUM(D2:D4)");
    strcpy(g_xls.raw[5][0], "\321\360\345\344\355\345\345:");        strcpy(g_xls.raw[5][3], "=AVG(D2:D4)");
    g_xls.cur_r = 1; g_xls.cur_c = 0; g_xls.scroll_r = 0; g_xls.dirty = 0; g_xls.close_warn = 0;
    xls_recalc();
    strcpy(g_xls.status, "\307\340\343\360\363\346\345\355 \357\360\350\354\345\360 \362\340\341\353\350\366\373 \361 \364\356\360\354\363\353\340\354\350 (=B2*C2, =SUM, =AVG).");
}

static void xls_new_blank(void) {
    memset(g_xls.raw, 0, sizeof(g_xls.raw));
    g_xls.cur_r = 0; g_xls.cur_c = 0; g_xls.scroll_r = 0; g_xls.dirty = 0; g_xls.close_warn = 0;
    xls_recalc();
    strcpy(g_xls.status, "\321\356\347\344\340\355 \357\363\361\362\356\351 \353\350\361\362. \302\342\356\344\350\362\345 \362\345\352\361\362, \367\350\361\353\340 \350\353\350 \364\356\360\354\363\353\373 (=SUM(A1:A5)).");
    play_sound_async("click");
}

static int xls_save_file(void) {
    if (!g_xls.path[0]) {
        snprintf(g_xls.path, sizeof(g_xls.path), "%s/Tablica.xlsx", KOS_DRIVE_C);
        strcpy(g_xls.name, "Tablica.xlsx");
    }
    int is_xlsx = has_ext_ci(g_xls.path, ".xlsx");
    if (is_xlsx && !g_headless) {
        char tsv[64] = "/tmp/kos27_xls_XXXXXX";
        int fd = mkostemp(tsv, O_CLOEXEC);
        if (fd < 0) { strcpy(g_xls.status, "\316\370\350\341\352\340 \361\356\347\344\340\355\350\377 \342\360\345\354\345\355\355\356\343\356 \364\340\351\353\340!"); play_sound_async("error"); return 0; }
        FILE* f = fdopen(fd, "wb");
        if (!f) { close(fd); unlink(tsv); strcpy(g_xls.status, "\316\370\350\341\352\340 \347\340\357\350\361\350 \362\340\341\353\350\366\373!"); play_sound_async("error"); return 0; }
        int wr_ok = 1;
        for (int r = 0; wr_ok && r < XLS_ROWS; r++) {
            for (int c = 0; wr_ok && c < XLS_COLS; c++) {
                if (g_xls.raw[r][c][0]) {
                    char clean[48]; memcpy(clean, g_xls.raw[r][c], 48); clean[47] = 0;
                    xls_sanitize_cell(clean);
                    if (fprintf(f, "%d|%d|%s\n", r, c, clean) <= 0) wr_ok = 0;
                }
            }
        }
        int fl = fflush(f), cl = fclose(f);
        if (!wr_ok || fl != 0 || cl != 0) { unlink(tsv); strcpy(g_xls.status, "\316\370\350\341\352\340 \347\340\357\350\361\350 \341\363\364\345\360\340 \362\340\341\353\350\366\373!"); play_sound_async("error"); return 0; }
        int ok = 0;
        pid_t pid = fork();
        if (pid == 0) {
            int dn = open("/dev/null", O_RDWR | O_CLOEXEC);
            if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); close(dn); }
            execlp("python3", "python3", "/usr/local/bin/kos27-office.py", "xlsx-save", g_xls.path, tsv, (char*)NULL);
            _exit(127);
        } else if (pid > 0) {
            int st = 0;
            if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
        }
        unlink(tsv);
        if (ok) {
            g_xls.dirty = 0; g_xls.close_warn = 0;
            snprintf(g_xls.status, sizeof(g_xls.status), "\321\356\365\360\340\355\345\355\356 Excel (.xlsx): %.42s", g_xls.name);
            play_sound_async("ding");
            return 1;
        }
        strcpy(g_xls.status, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 .xlsx!");
        play_sound_async("error");
        return 0;
    }

    char tmp[280];
    snprintf(tmp, sizeof(tmp), "%.260s.tmp", g_xls.path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) { strcpy(g_xls.status, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 \362\340\341\353\350\366\373!"); play_sound_async("error"); return 0; }
    FILE* f = fdopen(fd, "wb");
    if (!f) { close(fd); unlink(tmp); return 0; }
    int last_r = -1;
    for (int r = 0; r < XLS_ROWS; r++)
        for (int c = 0; c < XLS_COLS; c++)
            if (g_xls.raw[r][c][0]) last_r = r;
    int ok = 1;
    for (int r = 0; r <= last_r; r++) {
        for (int c = 0; c < XLS_COLS; c++) {
            if (c > 0 && fputc(';', f) == EOF) ok = 0;
            if (g_xls.raw[r][c][0]) {
                char u8[160];
                cp1251_to_utf8(g_xls.raw[r][c], u8, (int)sizeof(u8));
                if (fputs(u8, f) == EOF) ok = 0;
            }
        }
        if (fputc('\n', f) == EOF) ok = 0;
    }
    int fl = fflush(f);
    int sy = (ok && fl == 0) ? fdatasync(fileno(f)) : -1;
    int cl = fclose(f);
    if (!ok || fl != 0 || sy != 0 || cl != 0 || rename(tmp, g_xls.path) != 0) {
        unlink(tmp);
        strcpy(g_xls.status, "\316\370\350\341\352\340 \347\340\357\350\361\350 \364\340\351\353\340 \362\340\341\353\350\366\373!");
        play_sound_async("error");
        return 0;
    }
    g_xls.dirty = 0; g_xls.close_warn = 0;
    snprintf(g_xls.status, sizeof(g_xls.status), "\321\356\365\360\340\355\345\355\356: %.48s", g_xls.name);
    play_sound_async("ding");
    return 1;
}

static int xls_open_path(const char* full_path, const char* display_name) {
    memset(g_xls.raw, 0, sizeof(g_xls.raw));
    g_xls.inited = 1;
    g_xls.cur_r = 0; g_xls.cur_c = 0; g_xls.scroll_r = 0; g_xls.dirty = 0; g_xls.close_warn = 0;
    snprintf(g_xls.path, sizeof(g_xls.path), "%.256s", full_path);
    utf8_to_cp1251(display_name ? display_name : "Tablica.xlsx", g_xls.name, (int)sizeof(g_xls.name));

    if (has_ext_ci(full_path, ".xlsx") && !g_headless) {
        int pfd[2];
        int loaded = 0;
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_WRONLY | O_CLOEXEC);
                if (dn >= 0) { dup2(dn, 2); close(dn); }
                execlp("python3", "python3", "/usr/local/bin/kos27-office.py", "xlsx-load", full_path, (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) {
                    char ln[256];
                    while (fgets(ln, sizeof(ln), fp)) {
                        size_t l = strlen(ln);
                        while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l] = 0;
                        char* p1 = strchr(ln, '|'); if (!p1) continue; *p1++ = 0;
                        char* p2 = strchr(p1, '|'); if (!p2) continue; *p2++ = 0;
                        int r = atoi(ln), c = atoi(p1);
                        if (r >= 0 && r < XLS_ROWS && c >= 0 && c < XLS_COLS) {
                            utf8_to_cp1251(p2, g_xls.raw[r][c], 48);
                            loaded++;
                        }
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0; waitpid(pid, &st, 0);
            } else { close(pfd[0]); close(pfd[1]); }
        }
        xls_recalc();
        snprintf(g_xls.status, sizeof(g_xls.status), "\316\362\352\360\373\362 Excel: %.36s (\377\367\345\345\352: %d)", g_xls.name, loaded);
        return 1;
    }

    FILE* f = fopen(full_path, "rb");
    if (!f) {
        xls_recalc();
        snprintf(g_xls.status, sizeof(g_xls.status), "\315\356\342\373\351 \364\340\351\353: %.44s", g_xls.name);
        return 0;
    }
    char ln[512];
    int r = 0;
    while (fgets(ln, sizeof(ln), f) && r < XLS_ROWS) {
        size_t l = strlen(ln);
        while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l] = 0;
        char delim = strchr(ln, ';') ? ';' : (strchr(ln, '\t') ? '\t' : ',');
        char* p = ln;
        for (int c = 0; c < XLS_COLS && p; c++) {
            char* sep = strchr(p, delim);
            if (sep) *sep = 0;
            int looks_u8 = 0;
            for (size_t k = 0; p[k] && p[k+1]; k++) {
                unsigned char b0 = (unsigned char)p[k], b1 = (unsigned char)p[k+1];
                if ((b0 == 0xD0 || b0 == 0xD1) && (b1 >= 0x80 && b1 <= 0xBF)) { looks_u8 = 1; break; }
            }
            if (looks_u8) {
                char cp_b[48];
                utf8_to_cp1251(p, cp_b, sizeof(cp_b));
                snprintf(g_xls.raw[r][c], 48, "%.46s", cp_b);
            } else {
                snprintf(g_xls.raw[r][c], 48, "%.46s", p);
            }
            p = sep ? (sep + 1) : NULL;
        }
        r++;
    }
    fclose(f);
    xls_recalc();
    snprintf(g_xls.status, sizeof(g_xls.status), "\316\362\352\360\373\362\340 \362\340\341\353\350\366\340: %.44s", g_xls.name);
    return 1;
}

static void xls_init(void) {
    if (g_xls.inited) return;
    g_xls.inited = 1;
    snprintf(g_xls.path, sizeof(g_xls.path), "%s/Tablica.xlsx", KOS_DRIVE_C);
    strcpy(g_xls.name, "Tablica.xlsx");
    if (access(g_xls.path, R_OK) == 0) {
        xls_open_path(g_xls.path, g_xls.name);
    } else {
        xls_load_demo();
    }
}

static void xls_insert_auto_func(const char* fn_name) {
    int r = g_xls.cur_r, c = g_xls.cur_c;
    if (r <= 0) {
        snprintf(g_xls.raw[r][c], 48, "=%s(%c1:%c5)", fn_name, 'A' + c, 'A' + c);
    } else {
        int r0 = (r > 1 && !g_xls.is_num[0][c]) ? 2 : 1;
        if (r0 > r) r0 = 1;
        snprintf(g_xls.raw[r][c], 48, "=%s(%c%d:%c%d)", fn_name, 'A' + c, r0, 'A' + c, r);
    }
    xls_recalc();
    play_sound_async("click");
}

#endif
