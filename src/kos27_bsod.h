#ifndef KOS27_BSOD_H
#define KOS27_BSOD_H

#include <sys/reboot.h>

static volatile sig_atomic_t g_in_bsod = 0;

/* Async-signal-safe string/number helpers (zero malloc, zero stdio!) */
static void bsod_append(char* dst, size_t cap, const char* src) {
    size_t i = 0;
    while (i < cap - 1 && dst[i]) i++;
    while (i < cap - 1 && *src) dst[i++] = *src++;
    dst[i] = 0;
}

static void bsod_append_u64_dec(char* dst, size_t cap, uint64_t v) {
    char tmp[24]; int n = 0;
    if (v == 0) tmp[n++] = '0';
    else while (v > 0 && n < 22) { tmp[n++] = (char)('0' + (v % 10u)); v /= 10u; }
    char rev[24]; int j = 0;
    while (n > 0) rev[j++] = tmp[--n];
    rev[j] = 0;
    bsod_append(dst, cap, rev);
}

static void bsod_append_hex64(char* dst, size_t cap, uintptr_t v, int min_digits) {
    static const char HX[17] = "0123456789ABCDEF";
    char tmp[20]; int n = 0;
    while (v > 0 && n < 16) { tmp[n++] = HX[v & 0xFu]; v >>= 4; }
    while (n < min_digits && n < 16) tmp[n++] = '0';
    bsod_append(dst, cap, "0x");
    char rev[20]; int j = 0;
    while (n > 0) rev[j++] = tmp[--n];
    rev[j] = 0;
    bsod_append(dst, cap, rev);
}

static void bsod_draw_scaled_text(int x, int y, const char* s, uint32_t col, int scale) {
    if (scale < 1) scale = 1;
    while (*s) {
        uint8_t ch = (uint8_t)*s++;
        for (int r = 0; r < 16; r++) {
            uint16_t bits = FONT_DATA[ch][r];
            if (!bits) continue;
            while (bits) {
                int cbit = __builtin_ctz((unsigned)bits);
                fill_rect(x + cbit * scale, y + r * scale, scale, scale, col);
                bits &= (uint16_t)(bits - 1u);
            }
        }
        x += (int)FONT_W[ch] * scale;
    }
}

static void bsod_log_raw(const char* stop_code, const char* sig_name, uintptr_t addr) {
    int fd = open("/var/log/kos27-crash.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) return;
    char msg[256]; msg[0] = 0;
    bsod_append(msg, sizeof(msg), "[KOS27 BSOD] STOP=");
    bsod_append(msg, sizeof(msg), stop_code);
    bsod_append(msg, sizeof(msg), " SIG=");
    bsod_append(msg, sizeof(msg), sig_name);
    bsod_append(msg, sizeof(msg), " ADDR=");
    bsod_append_hex64(msg, sizeof(msg), addr, 16);
    bsod_append(msg, sizeof(msg), " RES=");
    bsod_append_u64_dec(msg, sizeof(msg), (uint64_t)g_scr_w);
    bsod_append(msg, sizeof(msg), "x");
    bsod_append_u64_dec(msg, sizeof(msg), (uint64_t)g_scr_h);
    bsod_append(msg, sizeof(msg), "\n");
    size_t len = 0; while (msg[len]) len++;
    ssize_t w = write(fd, msg, len);
    (void)w;
    close(fd);
}

static void bsod_render_screen(const char* stop_hex, const char* stop_name, const char* sig_name, uintptr_t addr, int recoverable) {
    if (!g_backbuf || g_scr_w < 320 || g_scr_h < 200) return;

    const uint32_t BSOD_BG    = 0x000068C8u;
    const uint32_t BSOD_TOP   = 0x00004B96u;
    const uint32_t BSOD_BOX   = 0x000053A6u;
    const uint32_t BSOD_LINE  = 0x0052A8F8u;
    const uint32_t BSOD_MUTED = 0x00CBE4FFu;

    /* Fill classic BSOD blue background */
    fill_rect(0, 0, g_scr_w, g_scr_h, BSOD_BG);
    fill_rect(0, 0, g_scr_w, 34, BSOD_TOP);
    draw_text_bold(24, 9, "KOS27 v19.0  -  CRITICAL SYSTEM ERROR (BSOD)", C_WHITE, 0);

    int mx = g_scr_w >= 1100 ? (g_scr_w - 920) / 2 : 36;
    if (mx < 24) mx = 24;
    int bw = g_scr_w - mx * 2;
    if (bw > 920) bw = 920;
    int y = g_scr_h >= 680 ? 72 : 48;

    /* Giant iconic ":(" sad face (5x scaled bitmap font!) */
    bsod_draw_scaled_text(mx, y, ":(", C_WHITE, g_scr_h >= 680 ? 5 : 3);
    y += (g_scr_h >= 680 ? 96 : 62);

    /* Main BSOD headline (2x scaled) */
    bsod_draw_scaled_text(mx, y, "\315\340 \352\356\354\357\374\376\362\345\360\345 KOS27 \342\356\347\355\350\352\353\340 \357\360\356\341\353\345\354\340", C_WHITE, g_scr_w >= 1000 ? 2 : 1);
    y += (g_scr_w >= 1000 ? 44 : 26);

    draw_text(mx, y, "\316\341\355\340\360\363\346\345\355\340 \352\360\350\362\350\367\345\361\352\340\377 \356\370\350\341\352\340 \342 \361\350\361\362\345\354\355\356\354 \354\356\344\363\353\345 kos27-shell. \320\340\341\356\362\340 \342\360\345\354\345\355\355\356 \356\361\362\340\355\356\342\353\345\355\340 \344\353\377 \347\340\371\350\362\373 \344\340\355\355\373\365.", BSOD_MUTED, 0);
    y += 24;
    draw_text_bold(mx, y, "\321\341\356\360 \361\342\345\344\345\355\350\351 \356\341 \356\370\350\341\352\345 \347\340\342\345\360\370\270\355: 100%   (\346\363\360\355\340\353: /var/log/kos27-crash.log)", C_WHITE, 0);
    y += 30;

    /* Technical diagnostic card */
    int ch = 158;
    fill_rect(mx, y, bw, ch, BSOD_BOX);
    draw_rect_outline(mx, y, bw, ch, BSOD_LINE);

    char l1[128]; l1[0] = 0;
    bsod_append(l1, sizeof(l1), "\312\316\304 \316\321\322\300\315\316\302\312\310:  ");
    bsod_append(l1, sizeof(l1), stop_hex);
    bsod_append(l1, sizeof(l1), "  (");
    bsod_append(l1, sizeof(l1), stop_name);
    bsod_append(l1, sizeof(l1), ")");
    draw_text_bold(mx + 18, y + 16, l1, C_YELLOW, 0);

    char l2[128]; l2[0] = 0;
    bsod_append(l2, sizeof(l2), "\321\310\303\315\300\313 \337\304\320\300:   ");
    bsod_append(l2, sizeof(l2), sig_name);
    bsod_append(l2, sizeof(l2), "   |   \300\304\320\305\321 \321\301\316\337: ");
    bsod_append_hex64(l2, sizeof(l2), addr, 16);
    draw_text(mx + 18, y + 44, l2, C_WHITE, 1);

    char l3[128]; l3[0] = 0;
    bsod_append(l3, sizeof(l3), "\304\310\321\317\313\305\311:       ");
    bsod_append_u64_dec(l3, sizeof(l3), (uint64_t)g_scr_w);
    bsod_append(l3, sizeof(l3), "x");
    bsod_append_u64_dec(l3, sizeof(l3), (uint64_t)g_scr_h);
    bsod_append(l3, sizeof(l3), " (");
    bsod_append_u64_dec(l3, sizeof(l3), (uint64_t)g_fb_bpp);
    bsod_append(l3, sizeof(l3), "-\341\350\362)   |   \314\316\304\323\313\334: /usr/local/bin/kos27-shell");
    draw_text(mx + 18, y + 70, l3, BSOD_MUTED, 0);

    char l4[128]; l4[0] = 0;
    bsod_append(l4, sizeof(l4), "\316\301\316\320\323\304\316\302\300\315\310\305:  ");
    bsod_append(l4, sizeof(l4), g_cpu_brand);
    draw_text(mx + 18, y + 96, l4, BSOD_MUTED, 0);

    char l5[128]; l5[0] = 0;
    bsod_append(l5, sizeof(l5), "\303\320\300\324\310\312\300:       ");
    bsod_append(l5, sizeof(l5), g_gpu_info);
    draw_text(mx + 18, y + 122, l5, BSOD_MUTED, 0);

    y += ch + 28;

    /* Interactive recovery actions */
    draw_text_bold(mx, y, "\302\373\341\345\360\350\362\345 \344\345\351\361\362\342\350\345 \361 \352\353\340\342\350\340\362\363\360\373:", C_WHITE, 0);
    y += 28;
    draw_text_bold(mx + 12, y,      "[ Enter ] / [ R ]  -  \317\345\360\345\347\340\357\363\361\362\350\362\374 \360\340\341\356\367\350\351 \361\362\356\353 KOS27 (\341\373\361\362\360\356\345 \342\356\361\361\362\340\355\356\342\353\345\355\350\345)", C_WHITE, 0);
    draw_text_bold(mx + 12, y + 24, "[ B ]              -  \317\345\360\345\347\340\343\360\363\347\350\362\374 \355\356\363\362\341\363\352 (Reboot)", BSOD_MUTED, 0);
    draw_text_bold(mx + 12, y + 48, "[ P ]              -  \302\373\352\353\376\367\350\362\374 \355\356\363\362\341\363\352 (Power Off)", BSOD_MUTED, 0);
    if (recoverable) {
        draw_text_bold(mx + 12, y + 72, "[ Esc ]            -  \307\340\352\360\373\362\374 \362\345\361\362\356\342\373\351 \361\350\355\350\351 \375\352\360\340\355 \350 \342\345\360\355\363\362\374\361\377 \355\340 \360\340\341\356\367\350\351 \361\362\356\353", C_YELLOW, 0);
    }

    /* Footer */
    fill_rect(0, g_scr_h - 30, g_scr_w, 30, BSOD_TOP);
    draw_text(24, g_scr_h - 22, "KOS27 Crash Guard  |  \307\340\371\350\362\340 \356\362 \361\341\356\345\342 \342 \360\345\340\353\374\355\356\354 \342\360\345\354\345\355\350  |  \322\345\361\362: Ctrl+Alt+B \350\353\350 \352\356\354\340\355\344\340 bsod", BSOD_MUTED, 0);

    g_fb_full_dirty = 1;
    fb_present(0);
}

/* Interactive BSOD loop using pure poll() + raw read() — safe even inside signal handlers! */
static void bsod_show_and_wait(const char* stop_hex, const char* stop_name, const char* sig_name, uintptr_t addr, int recoverable) {
    if (g_in_bsod) _exit(139);
    g_in_bsod = 1;
    if (g_setup_music_pid > 0) { kill(g_setup_music_pid, SIGTERM); g_setup_music_pid = -1; }

    bsod_log_raw(stop_hex, sig_name, addr);
    /* In X11 mode, real signal crashes must exit immediately so desktop restarts cleanly without Xlib deadlock */
    if (g_x11_mode && !recoverable) {
        _exit(139);
    }
    if (g_x11_mode && recoverable) x11_raise_fullscreen_overlay(1);
    bsod_render_screen(stop_hex, stop_name, sig_name, addr, recoverable);

    if (g_headless) {
        g_in_bsod = 0;
        return;
    }
    if (g_x11_mode && g_x11_dpy) {
        if (g_x11_ov_win) {
            XGrabKeyboard(g_x11_dpy, g_x11_ov_win, True, GrabModeAsync, GrabModeAsync, CurrentTime);
        }
        struct timespec t0; clock_gettime(CLOCK_MONOTONIC, &t0);
        XEvent xev;
        for (;;) {
            XNextEvent(g_x11_dpy, &xev);
            if (xev.type == Expose) {
                bsod_render_screen(stop_hex, stop_name, sig_name, addr, recoverable);
            } else if (xev.type == KeyPress) {
                int evc = (int)xev.xkey.keycode - 8;
                if (evc == KEY_ESC && recoverable) {
                    x11_raise_fullscreen_overlay(0);
                    g_in_bsod = 0; g_fb_full_dirty = 1; g_need_redraw = 1;
                    return;
                }
                /* Ignore held Ctrl+Alt+B key-repeat right after entering BSOD demo! */
                struct timespec t1; clock_gettime(CLOCK_MONOTONIC, &t1);
                long elapsed_ms = (t1.tv_sec - t0.tv_sec) * 1000L + (t1.tv_nsec - t0.tv_nsec) / 1000000L;
                if (elapsed_ms < 450L) continue;
                if (evc == KEY_ENTER || evc == KEY_KPENTER || evc == KEY_R) { _exit(1); }
                if (evc == KEY_B || evc == KEY_P) {
                    int pf = open("/tmp/kos27_power_exit", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
                    if (pf >= 0) close(pf);
                    sync();
                    reboot(evc == KEY_B ? RB_AUTOBOOT : RB_POWER_OFF);
                    _exit(42);
                }
            }
        }
    }

    /* Drain stale input events before waiting */
    struct input_event ev;
    int pcnt = g_ev_cnt < 32 ? g_ev_cnt : 32;
    for (int i = 0; i < pcnt; i++) {
        if (g_ev_fds[i] >= 0) {
            while (read(g_ev_fds[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {}
        }
    }

    for (;;) {
        struct pollfd pfds[32];
        int n = 0;
        for (int i = 0; i < pcnt; i++) {
            if (g_ev_fds[i] >= 0) {
                pfds[n].fd = g_ev_fds[i];
                pfds[n].events = POLLIN;
                pfds[n].revents = 0;
                n++;
            }
        }
        if (n > 0) (void)poll(pfds, (nfds_t)n, 150);
        else usleep(150000);

        for (int i = 0; i < n; i++) {
            if (!(pfds[i].revents & POLLIN)) continue;
            while (read(pfds[i].fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                if (ev.type == EV_KEY && ev.value == 1) {
                    if (ev.code == KEY_ESC && recoverable) {
                        g_in_bsod = 0;
                        g_fb_full_dirty = 1;
                        g_need_redraw = 1;
                        return;
                    }
                    if (ev.code == KEY_ENTER || ev.code == KEY_KPENTER || ev.code == KEY_R) {
                        fb_close();
                        _exit(1); /* kos27-init.sh immediately restarts a fresh KOS27 desktop! */
                    }
                    if (ev.code == KEY_B) {
                        sync();
                        fb_close();
                        reboot(RB_AUTOBOOT);
                        _exit(42);
                    }
                    if (ev.code == KEY_P) {
                        sync();
                        fb_close();
                        reboot(RB_POWER_OFF);
                        _exit(42);
                    }
                }
            }
        }
    }
}

static void kos27_crash_handler(int sig, siginfo_t* info, void* uctx) {
    (void)uctx;
    const char* stop_hex  = "0x0000001E";
    const char* stop_name = "KMODE_EXCEPTION_NOT_HANDLED";
    const char* sig_name  = "UNKNOWN";
    if (sig == SIGSEGV)      { stop_hex = "0x00000050"; stop_name = "PAGE_FAULT_IN_NONPAGED_AREA"; sig_name = "SIGSEGV"; }
    else if (sig == SIGBUS)  { stop_hex = "0x0000007A"; stop_name = "KERNEL_DATA_INPAGE_ERROR";    sig_name = "SIGBUS";  }
    else if (sig == SIGFPE)  { stop_hex = "0x0000007F"; stop_name = "UNEXPECTED_KERNEL_MODE_TRAP"; sig_name = "SIGFPE";  }
    else if (sig == SIGILL)  { stop_hex = "0x0000001D"; stop_name = "ILLEGAL_INSTRUCTION";         sig_name = "SIGILL";  }
    else if (sig == SIGABRT) { stop_hex = "0x000000EF"; stop_name = "CRITICAL_PROCESS_DIED";       sig_name = "SIGABRT"; }
    uintptr_t addr = info ? (uintptr_t)info->si_addr : 0;
    bsod_show_and_wait(stop_hex, stop_name, sig_name, addr, 0);
    _exit(128 + sig);
}

static void bsod_install_handlers(void) {
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = kos27_crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGSEGV, &sa, NULL);
    sigaction(SIGBUS,  &sa, NULL);
    sigaction(SIGFPE,  &sa, NULL);
    sigaction(SIGILL,  &sa, NULL);
    sigaction(SIGABRT, &sa, NULL);
}

static void bsod_trigger_demo(void) {
    bsod_show_and_wait("0x000000E2", "MANUALLY_INITIATED_CRASH", "USER_BSOD", (uintptr_t)0x0000DEAD270000E2ULL, 1);
}

#endif
