#ifndef KOS27_BOOT7_H
#define KOS27_BOOT7_H

/* Fast 64-entry sine LUT (range -1024..+1024) — zero libm dependency! */
static const int16_t BOOT7_SIN64[64] = {
       0,  100,  200,  297,  392,  483,  569,  650,
     724,  792,  851,  903,  946,  980, 1004, 1019,
    1024, 1019, 1004,  980,  946,  903,  851,  792,
     724,  650,  569,  483,  392,  297,  200,  100,
       0, -100, -200, -297, -392, -483, -569, -650,
    -724, -792, -851, -903, -946, -980,-1004,-1019,
   -1024,-1019,-1004, -980, -946, -903, -851, -792,
    -724, -650, -569, -483, -392, -297, -200, -100
};

static inline int boot7_sin(int deg) {
    int a = deg % 360;
    if (a < 0) a += 360;
    int idx = (a * 64) / 360;
    return BOOT7_SIN64[idx & 63];
}
static inline int boot7_cos(int deg) {
    return boot7_sin(deg + 90);
}

static inline uint32_t boot7_add_rgb(uint32_t base, int ar, int ag, int ab) {
    int r = (int)((base >> 16) & 0xFFu) + ar;
    int g = (int)((base >> 8)  & 0xFFu) + ag;
    int b = (int)(base & 0xFFu) + ab;
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (b < 0) b = 0;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

static inline uint32_t boot7_scale_rgb(uint32_t col, int pct) {
    if (pct <= 0) return 0u;
    if (pct >= 100) return col;
    uint32_t r = (((col >> 16) & 0xFFu) * (uint32_t)pct) / 100u;
    uint32_t g = (((col >> 8)  & 0xFFu) * (uint32_t)pct) / 100u;
    uint32_t b = ((col & 0xFFu) * (uint32_t)pct) / 100u;
    return (r << 16) | (g << 8) | b;
}

/* Additive soft glowing orb (fast tight bounding box, smooth quadratic radial falloff) */
static void boot7_draw_glow_orb(int cx, int cy, int rad, uint32_t col, int intensity_pct) {
    if (rad <= 0 || intensity_pct <= 0) return;
    int cr = (int)((col >> 16) & 0xFFu);
    int cg = (int)((col >> 8)  & 0xFFu);
    int cb = (int)(col & 0xFFu);
    int r2 = rad * rad;
    int x0 = cx - rad, y0 = cy - rad, x1 = cx + rad, y1 = cy + rad;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= g_scr_w) x1 = g_scr_w - 1;
    if (y1 >= g_scr_h) y1 = g_scr_h - 1;

    uint32_t inv_r2   = (256u << 16) / (uint32_t)r2;
    int      int_fp8  = (intensity_pct * 256) / 100;
    int      core_fp8 = (intensity_pct * 256) / 40;
    for (int y = y0; y <= y1; y++) {
        int dy = y - cy;
        int dy2 = dy * dy;
        uint32_t* __restrict__ row = g_backbuf + (size_t)y * (size_t)g_scr_w;
        for (int x = x0; x <= x1; x++) {
            int dx = x - cx;
            int d2 = dx * dx + dy2;
            if (d2 >= r2) continue;
            /* Division-free fixed-point falloff for Broadwell AVX2/ALU throughput */
            int t = 256 - (int)(((uint32_t)d2 * inv_r2) >> 16);
            int fall = (t * t) >> 8;
            int k = (fall * int_fp8) >> 8;
            int core = (t > 192) ? (((t - 192) * core_fp8) >> 8) : 0;
            int ar = ((cr * k) >> 8) + core;
            int ag = ((cg * k) >> 8) + core;
            int ab = ((cb * k) >> 8) + core;
            row[x] = boot7_add_rgb(row[x], ar, ag, ab);
        }
    }
}

/* Iconic Windows 7 gently curved glowing 4-pane flag */
static void boot7_draw_w7_pane(int px, int py, int pw, int ph, int wave_sign, uint32_t col, int alpha_pct, int shimmer_x) {
    if (alpha_pct <= 0 || pw <= 0 || ph <= 0) return;
    int cr = (int)((col >> 16) & 0xFFu);
    int cg = (int)((col >> 8)  & 0xFFu);
    int cb = (int)(col & 0xFFu);
    int a_fp8 = (alpha_pct * 256) / 100;
    int g_lut[64];
    int ph_lim = ph < 64 ? ph : 64;
    for (int iy = 0; iy < ph_lim; iy++) {
        int gloss = 78 + (iy * 34) / ph;
        if (iy < ph / 3) gloss += 24 - (iy * 24) / (ph / 3 + 1);
        g_lut[iy] = (gloss * 256) / 100;
    }

    for (int ix = 0; ix < pw; ix++) {
        int x = px + ix;
        if (x < 0 || x >= g_scr_w) continue;
        int wave = (wave_sign * boot7_sin((ix * 180) / pw)) / 180;
        int dist_sh = abs(ix - shimmer_x);
        int spec = (dist_sh < 14) ? ((14 - dist_sh) * 4) : 0;
        for (int iy = 0; iy < ph_lim; iy++) {
            int y = py + iy + wave;
            if (y < 0 || y >= g_scr_h) continue;
            int gl = g_lut[iy];
            int ar = (((cr * gl) >> 8) + spec) * a_fp8 >> 8;
            int ag = (((cg * gl) >> 8) + spec) * a_fp8 >> 8;
            int ab = (((cb * gl) >> 8) + spec) * a_fp8 >> 8;
            uint32_t* p = &g_backbuf[(size_t)y * (size_t)g_scr_w + x];
            *p = boot7_add_rgb(*p, ar, ag, ab);
        }
    }
}

static void boot7_draw_text_2x(int x, int y, const char* s, uint32_t col) {
    while (*s) {
        uint8_t ch = (uint8_t)*s++;
        for (int r = 0; r < 16; r++) {
            uint16_t bits = FONT_DATA[ch][r];
            if (!bits) continue;
            while (bits) {
                int cbit = __builtin_ctz((unsigned)bits);
                fill_rect(x + cbit * 2, y + r * 2, 2, 2, col);
                bits &= (uint16_t)(bits - 1u);
            }
        }
        x += (int)FONT_W[ch] * 2;
    }
}

/* Renders frame f out of total (e.g. 0..191) into g_backbuf */
static void boot7_clear_box(int bx, int by, int bw, int bh) {
    if (bx < 0) { bw += bx; bx = 0; }
    if (by < 0) { bh += by; by = 0; }
    if (bx + bw > g_scr_w) bw = g_scr_w - bx;
    if (by + bh > g_scr_h) bh = g_scr_h - by;
    if (bw <= 0 || bh <= 0) return;
    size_t rb = (size_t)bw * 4u;
    for (int y = by; y < by + bh; y++) {
        memset(g_backbuf + (size_t)y * (size_t)g_scr_w + bx, 0, rb);
    }
}

static void boot7_render_frame(int f, int total) {
    if (!g_backbuf || g_scr_w < 320 || g_scr_h < 200) return;

    /* Fast dirty-region clear (clears only orb/flag box + copyright strip: 7x less RAM traffic!) */
    if (f == 0) {
        memset(g_backbuf, 0, (size_t)g_scr_w * (size_t)g_scr_h * 4u);
    } else {
        int c0x = g_scr_w / 2, c0y = g_scr_h / 2 - 42;
        boot7_clear_box(c0x - 224, c0y - 194, 448, 368);
        boot7_clear_box(0, g_scr_h - 52, g_scr_w, 48);
    }

    int cx = g_scr_w / 2;
    int cy = g_scr_h / 2 - 42;

    static const uint32_t ORB_COLS[4] = {
        0x00F25022u, /* Top-Left: Glowing Red-Orange */
        0x007FBA00u, /* Top-Right: Glowing Lime Green */
        0x0000A4EFu, /* Bottom-Left: Glowing Sky Blue */
        0x00FFB900u  /* Bottom-Right: Glowing Gold Yellow */
    };

    /* Global fade-out in final 24 frames */
    int master_pct = 100;
    if (f > total - 24) {
        master_pct = ((total - f) * 100) / 24;
        if (master_pct < 0) master_pct = 0;
    }

    int conv_end = 82; /* Frame ~82 (1.35s): orbs meet at center and bloom into flag! */

    if (f < conv_end + 18) {
        int p = (f * 100) / conv_end;
        if (p > 100) p = 100;
        int inv = 100 - p;
        /* Smooth ease-in-out radius from 135px -> 22px */
        int radius = 22 + (115 * inv * inv) / 10000;
        int base_angle = (f * 5);
        int orb_fade = (f <= conv_end) ? ((f < 18) ? (f * 100) / 18 : 100)
                                       : ((conv_end + 18 - f) * 100) / 18;
        orb_fade = (orb_fade * master_pct) / 100;

        for (int k = 0; k < 4; k++) {
            int ang = base_angle + k * 90 + 25;
            /* Luminous trailing comet dots behind each orb */
            for (int tr = 3; tr >= 1; tr--) {
                int tang = ang - tr * 14;
                int trad = radius + tr * 8;
                int tx = cx + (trad * boot7_cos(tang)) / 1024;
                int ty = cy + (trad * boot7_sin(tang)) / 1024;
                boot7_draw_glow_orb(tx, ty, 18 - tr * 3, ORB_COLS[k], (orb_fade * (50 - tr * 12)) / 100);
            }
            int ox = cx + (radius * boot7_cos(ang)) / 1024;
            int oy = cy + (radius * boot7_sin(ang)) / 1024;
            boot7_draw_glow_orb(ox, oy, 28, ORB_COLS[k], orb_fade);
        }
    }

    /* Phase 2: Blooming into the glowing Windows 7 flag with warm pulse! */
    if (f >= conv_end - 8) {
        int bf = f - (conv_end - 8);
        int flag_pct = (bf < 26) ? (bf * 100) / 26 : 100;
        flag_pct = (flag_pct * master_pct) / 100;

        /* Warm center flash right at convergence */
        if (bf < 30) {
            int flash = ((30 - bf) * 90) / 30;
            boot7_draw_glow_orb(cx, cy, 78, 0x00CBE8FFu, (flash * master_pct) / 100);
        }

        /* Gentle ambient breathing halo behind the 4 panes */
        int pulse = 44 + (boot7_sin(bf * 8) * 16) / 1024;
        int halo_pct = (pulse * flag_pct) / 100;
        boot7_draw_glow_orb(cx - 26, cy - 22, 66, ORB_COLS[0], halo_pct);
        boot7_draw_glow_orb(cx + 28, cy - 22, 66, ORB_COLS[1], halo_pct);
        boot7_draw_glow_orb(cx - 26, cy + 24, 66, ORB_COLS[2], halo_pct);
        boot7_draw_glow_orb(cx + 28, cy + 24, 66, ORB_COLS[3], halo_pct);

        /* Draw the 4 gently curved glossy panes */
        int pw = 46, ph = 42, gap = 7;
        int shim = ((bf * 3) % (pw + 48)) - 24;
        boot7_draw_w7_pane(cx - pw - gap/2, cy - ph - gap/2, pw, ph,  1, ORB_COLS[0], flag_pct, shim);
        boot7_draw_w7_pane(cx + gap/2 + 1,  cy - ph - gap/2, pw, ph, -1, ORB_COLS[1], flag_pct, shim - 12);
        boot7_draw_w7_pane(cx - pw - gap/2, cy + gap/2 + 1,  pw, ph,  1, ORB_COLS[2], flag_pct, shim - 6);
        boot7_draw_w7_pane(cx + gap/2 + 1,  cy + gap/2 + 1,  pw, ph, -1, ORB_COLS[3], flag_pct, shim - 18);
    }

    /* "Запуск KOS27..." text fade-in under the glowing flag */
    int txt_pct = (f < 26) ? (f * 100) / 26 : 100;
    txt_pct = (txt_pct * master_pct) / 100;
    if (txt_pct > 4) {
        const char* title = "\307\340\357\363\361\352 KOS27...";
        int tw = text_width(title, 0) * 2;
        uint32_t tcol = boot7_scale_rgb(0x00F2F6FFu, txt_pct);
        boot7_draw_text_2x(cx - tw / 2, cy + 104, title, tcol);

        const char* sub = "\251 KOS27 Operating System v20.5  |  HP ProBook 420 G2";
        int sw = text_width(sub, 0);
        uint32_t scol = boot7_scale_rgb(0x006C829Cu, txt_pct);
        draw_text(cx - sw / 2, g_scr_h - 42, sub, scol, 0);
    }
}

static void boot7_play_splash(void) {
    if (g_headless || (!g_fb_map && !g_x11_mode) || !g_backbuf) return;
    if (g_x11_mode) x11_raise_fullscreen_overlay(1);
    const int TOTAL_FRAMES = 120; /* ~2.0 seconds at 60 FPS (fast boot!) */
    int cx = g_scr_w / 2, cy = g_scr_h / 2 - 42;
    /* Clear full screen black once */
    memset(g_backbuf, 0, (size_t)g_scr_w * (size_t)g_scr_h * 4u);
    g_fb_full_dirty = 1;
    fb_present(0);

    /* Bounding box covering orbs + flag + "Запуск KOS27..." */
    int bx = cx - 220, by = cy - 190, bw = 440, bh = 360;
    if (bx < 0) { bw += bx; bx = 0; }
    if (by < 0) { bh += by; by = 0; }
    if (bx + bw > g_scr_w) bw = g_scr_w - bx;
    if (by + bh > g_scr_h) bh = g_scr_h - by;

    for (int f = 0; f < TOTAL_FRAMES; f++) {
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);

        boot7_render_frame(f, TOTAL_FRAMES);
        /* Fast dirty blit: logo/text box + bottom copyright strip */
        fb_blit_rect(bx, by, bw, bh);
        if (f <= 28 || f >= TOTAL_FRAMES - 26) {
            fb_blit_rect(0, g_scr_h - 52, g_scr_w, 48);
        }
        if (g_x11_mode && g_x11_dpy) XFlush(g_x11_dpy);

        clock_gettime(CLOCK_MONOTONIC, &t1);
        long used_us = (t1.tv_sec - t0.tv_sec) * 1000000L + (t1.tv_nsec - t0.tv_nsec) / 1000L;
        if (used_us < 16600L) usleep((useconds_t)(16600L - used_us));
    }
    g_fb_full_dirty = 1;
    g_drawn_cx = -100;
    g_drawn_cy = -100;
    if (g_x11_mode) x11_raise_fullscreen_overlay(0);
}

#endif
