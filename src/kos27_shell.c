
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <dirent.h>
#include <signal.h>
#include <pthread.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <linux/fb.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <poll.h>
#include <spawn.h>
#include <stdatomic.h>

#include "kos27_assets.h"

#define KOS_DATA_DIR   "/var/lib/kos27"
#define KOS_DRIVE_C    "/var/lib/kos27/drive_c"
#define KOS_TRASH_DIR  "/var/lib/kos27/trash"
#define KOS_CFG_PATH   "/var/lib/kos27/config.ini"
#define KOS_SOUNDS_DIR "/usr/share/kos27/sounds"

#define C_BLACK      0x00101010u
#define C_WHITE      0x00FFFFFFu
#define C_FACE       0x00D4D0C8u
#define C_LIGHT      0x00F4F2EEu
#define C_DARK       0x00808080u
#define C_SHADOW     0x00404040u
#define C_NAVY       0x000A246Au
#define C_SKY        0x006BA0D6u
#define C_INACT_L    0x007E848Eu
#define C_INACT_R    0x00B4BAC4u
#define C_TEAL       0x002B6E75u
#define C_GREEN      0x001E7A38u
#define C_BGREEN     0x0028A84Au
#define C_RED        0x00B82525u
#define C_BRED       0x00E03838u
#define C_BLUE       0x001D5EC4u
#define C_CYAN       0x003AA6C8u
#define C_YELLOW     0x00E8C238u
#define C_BROWN      0x008A5A2Bu
#define C_PURPLE     0x006A429Eu
#define C_INK        0x001C1C1Cu
#define C_MUTED      0x00585858u

static const uint32_t ICON_PAL32[16] = {
    0x00181818u, 0x000A246Au, 0x001E7A38u, 0x002B6E75u,
    0x00A82424u, 0x006A429Eu, 0x009C6828u, 0x00D4D0C8u,
    0x00787878u, 0x00266CD4u, 0x0034B856u, 0x0044BEDCu,
    0x00DF3838u, 0x00B84CD4u, 0x00F0C838u, 0x00FFFFFFu
};

static int       g_fb_fd = -1, g_tty_fd = -1;
static int       g_scr_w = 1366, g_scr_h = 768, g_fb_w = 1366, g_fb_h = 768;
static int       g_fb_bpp = 32, g_fb_pitch = 1366 * 4, g_fb_xoff = 0, g_fb_yoff = 0;
static uint32_t  g_fb_r_off = 16, g_fb_g_off = 8, g_fb_b_off = 0;
static struct fb_var_screeninfo g_fb_vi;
static char      g_fb_drv_name[64] = "";
static uint8_t*  g_fb_map = NULL;
static size_t    g_fb_size = 0, g_backbuf_cap = 0;
static uint32_t* g_backbuf = NULL;
static uint32_t* g_prevbuf = NULL;
static int       g_fb_full_dirty = 1;
static uint32_t* g_wp_cache = NULL;
static uint32_t* g_setup_bg_cache = NULL;
static uint32_t* g_wp3_rgb = NULL;
static int g_wp3_w = 0, g_wp3_h = 0, g_wp3_tried = 0;
static int       g_wp_cache_id = -1, g_wp_cache_w = 0, g_wp_cache_h = 0;
static int       g_drawn_cx = -100, g_drawn_cy = -100;
static int       g_ui_sounds = 1, g_headless = 0, g_in_setup = 0;
static _Atomic int g_need_redraw = 1;
static volatile sig_atomic_t g_stop_req = 0;
static volatile sig_atomic_t g_sigusr1_start = 0;
static volatile sig_atomic_t g_sigusr2_desk = 0;
static _Atomic pid_t g_setup_music_pid = -1;
static int g_wake_pipe[2] = { -1, -1 };

static void wake_pipe_init(void) {
    if (g_wake_pipe[0] >= 0) return;
    if (pipe2(g_wake_pipe, O_NONBLOCK | O_CLOEXEC) != 0) {
        g_wake_pipe[0] = g_wake_pipe[1] = -1;
    }
}

static void kos_request_redraw(void) {
    g_need_redraw = 1;
    if (g_wake_pipe[1] >= 0) {
        char b = 1;
        ssize_t w = write(g_wake_pipe[1], &b, 1);
        (void)w;
    }
}

static char g_bl_dir[128] = ""; static long g_bl_max = 0; static int g_bl_hw_ok = 0, g_brightness = 85, g_night_light = 0;
static int g_tm_sel = 0, g_tm_scroll = 0;
static char g_clipboard[4096] = "";

static long read_sysfs_long(const char* path, long defv) {
    FILE* f = fopen(path, "r"); if (!f) return defv;
    long v = defv; if (fscanf(f, "%ld", &v) != 1) v = defv; fclose(f); return v;
}
static void read_sysfs_str(const char* path, char* out, size_t n) {
    out[0] = 0; FILE* f = fopen(path, "r"); if (!f) return;
    if (fgets(out, (int)n, f)) { size_t l = strlen(out); while (l > 0 && (out[l-1]=='\n'||out[l-1]=='\r')) out[--l]=0; }
    fclose(f);
}
static void backlight_init(void) {
    g_bl_hw_ok = 0; if (g_headless) return;
    DIR* d = opendir("/sys/class/backlight"); if (!d) return;
    struct dirent* e; char best[128] = "";
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        if (strcmp(e->d_name, "intel_backlight") == 0) { snprintf(best, sizeof(best), "/sys/class/backlight/%.80s", e->d_name); break; }
        if (!best[0]) snprintf(best, sizeof(best), "/sys/class/backlight/%.80s", e->d_name);
    }
    closedir(d); if (!best[0]) return;
    char pm[160], pc[160]; snprintf(pm, sizeof(pm), "%s/max_brightness", best); snprintf(pc, sizeof(pc), "%s/brightness", best);
    long mx = read_sysfs_long(pm, 0);
    if (mx > 0) { snprintf(g_bl_dir, sizeof(g_bl_dir), "%s", best); g_bl_max = mx; g_bl_hw_ok = 1; int pct = (int)((read_sysfs_long(pc, mx) * 100L) / mx); g_brightness = pct < 10 ? 10 : (pct > 100 ? 100 : pct); }
}
static void backlight_apply(void) {
    if (g_brightness < 10) g_brightness = 10;
    if (g_brightness > 100) g_brightness = 100;
    if (!g_bl_hw_ok || g_bl_max <= 0) { g_fb_full_dirty = 1; return; }
    char pc[160]; snprintf(pc, sizeof(pc), "%s/brightness", g_bl_dir);
    long v = (g_bl_max * (long)g_brightness) / 100L; if (v < 1) v = 1;
    FILE* f = fopen(pc, "w"); if (f) { fprintf(f, "%ld\n", v); fclose(f); }
}

static void tty_set_graphics(int enable) {
    if (g_headless) return;
    if (enable) {
        if (g_tty_fd < 0) {
            g_tty_fd = open("/dev/tty1", O_RDWR | O_CLOEXEC);
            if (g_tty_fd < 0) g_tty_fd = open("/dev/tty0", O_RDWR | O_CLOEXEC);
        }
        if (g_tty_fd >= 0) {
            (void)ioctl(g_tty_fd, KDSETMODE, KD_GRAPHICS);
        }
    } else {
        if (g_tty_fd >= 0) {
            (void)ioctl(g_tty_fd, KDSETMODE, KD_TEXT);
            close(g_tty_fd);
            g_tty_fd = -1;
        }
    }
}

static void utf8_to_cp1251(const char* in, char* out, int max_out);
#include "kos27_x11.h"

static void fb_close(void) {
    if (g_headless) return;
    if (g_x11_mode) { x11_close_desktop(); return; }
    if (g_fb_map && g_fb_map != MAP_FAILED) { munmap(g_fb_map, g_fb_size); g_fb_map = NULL; }
    if (g_fb_fd >= 0) { close(g_fb_fd); g_fb_fd = -1; }
    tty_set_graphics(0);
}

static void kos27_cleanup_atexit(void) {
    if (g_setup_music_pid > 0) { kill(g_setup_music_pid, SIGTERM); g_setup_music_pid = -1; }
    fb_close();
    free(g_backbuf); g_backbuf = NULL;
    free(g_prevbuf); g_prevbuf = NULL;
    free(g_wp_cache); g_wp_cache = NULL;
    free(g_setup_bg_cache); g_setup_bg_cache = NULL;
    free(g_wp3_rgb); g_wp3_rgb = NULL; g_wp3_w = 0; g_wp3_h = 0;
    if (g_wake_pipe[0] >= 0) { close(g_wake_pipe[0]); g_wake_pipe[0] = -1; }
    if (g_wake_pipe[1] >= 0) { close(g_wake_pipe[1]); g_wake_pipe[1] = -1; }
}

static void kos27_usr_signal(int sig) {
    if (sig == SIGUSR1) g_sigusr1_start = 1;
    else if (sig == SIGUSR2) g_sigusr2_desk = 1;
    if (g_wake_pipe[1] >= 0) { char b = 1; ssize_t w = write(g_wake_pipe[1], &b, 1); (void)w; }
}

static void kos27_term_signal(int sig) {
    (void)sig;
    g_stop_req = 1;
    if (g_setup_music_pid > 0) { kill(g_setup_music_pid, SIGTERM); g_setup_music_pid = -1; }
    if (g_wake_pipe[1] >= 0) { char b = 1; ssize_t w = write(g_wake_pipe[1], &b, 1); (void)w; }
}

static void fb_init(void) {
    if (g_headless) {
        g_scr_w = g_fb_w = 1366; g_scr_h = g_fb_h = 768; g_fb_bpp = 32; g_fb_pitch = g_scr_w * 4;
        size_t need = (size_t)g_scr_w * (size_t)g_scr_h;
        if (need > g_backbuf_cap) { uint32_t* nb = (uint32_t*)calloc(need, 4); uint32_t* np = (uint32_t*)calloc(need, 4); if (!nb || !np) { free(nb); free(np); exit(1); } free(g_backbuf); free(g_prevbuf); g_backbuf = nb; g_prevbuf = np; g_backbuf_cap = need; }
        g_fb_full_dirty = 1;
        return;
    }
    tty_set_graphics(1);
    for (int tries = 0; tries < 20; tries++) {
        g_fb_fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
        if (g_fb_fd >= 0) break;
        usleep(100000);
    }
    if (g_fb_fd < 0) { perror("fb0"); tty_set_graphics(0); exit(1); }
    (void)ioctl(g_fb_fd, FBIOBLANK, FB_BLANK_UNBLANK);
    struct fb_var_screeninfo vi; struct fb_fix_screeninfo fi;
    memset(&vi, 0, sizeof(vi)); memset(&fi, 0, sizeof(fi));
    if (ioctl(g_fb_fd, FBIOGET_VSCREENINFO, &vi) < 0 || ioctl(g_fb_fd, FBIOGET_FSCREENINFO, &fi) < 0) {
        perror("fb ioctl"); fb_close(); exit(1);
    }
    if (vi.xoffset != 0 || vi.yoffset != 0) {
        vi.xoffset = 0; vi.yoffset = 0;
        (void)ioctl(g_fb_fd, FBIOPAN_DISPLAY, &vi);
        (void)ioctl(g_fb_fd, FBIOGET_VSCREENINFO, &vi);
    }
    g_fb_vi = vi;
    g_fb_w = (int)vi.xres; g_fb_h = (int)vi.yres;
    if (g_fb_w < 320 || g_fb_h < 200) {
        fprintf(stderr, "KOS27 FB invalid res %dx%d\n", g_fb_w, g_fb_h);
        fb_close(); exit(1);
    }
    g_fb_bpp = (int)vi.bits_per_pixel;
    if (g_fb_bpp != 32 && g_fb_bpp != 24 && g_fb_bpp != 16) g_fb_bpp = 32;
    g_fb_pitch = (int)fi.line_length;
    if (g_fb_pitch < g_fb_w * (g_fb_bpp / 8)) g_fb_pitch = g_fb_w * (g_fb_bpp / 8);
    g_fb_xoff = (int)vi.xoffset; g_fb_yoff = (int)vi.yoffset;
    g_fb_r_off = vi.red.offset; g_fb_g_off = vi.green.offset; g_fb_b_off = vi.blue.offset;
    size_t min_len = (size_t)g_fb_pitch * (size_t)(g_fb_h + g_fb_yoff);
    g_fb_size = (fi.smem_len > 0) ? (size_t)fi.smem_len : min_len;
    if (g_fb_size < (size_t)g_fb_pitch) {
        fprintf(stderr, "KOS27 FB smem_len too small (%zu)\n", g_fb_size);
        fb_close(); exit(1);
    }
    g_fb_map = (uint8_t*)mmap(0, g_fb_size, PROT_READ | PROT_WRITE, MAP_SHARED, g_fb_fd, 0);
    if (g_fb_map == MAP_FAILED) {
        g_fb_map = NULL;
        perror("mmap"); fb_close(); exit(1);
    }
    g_scr_w = g_fb_w; g_scr_h = g_fb_h;
    size_t need = (size_t)g_scr_w * (size_t)g_scr_h;
    if (need > g_backbuf_cap) {
        uint32_t* nb = (uint32_t*)calloc(need, 4);
        uint32_t* np = (uint32_t*)calloc(need, 4);
        if (!nb || !np) { free(nb); free(np); fb_close(); exit(1); }
        free(g_backbuf);
        free(g_prevbuf);
        g_backbuf = nb;
        g_prevbuf = np;
        g_backbuf_cap = need;
    }
    read_sysfs_str("/sys/class/graphics/fb0/name", g_fb_drv_name, sizeof(g_fb_drv_name));
    g_fb_full_dirty = 1; g_drawn_cx = -100; g_drawn_cy = -100;
    fprintf(stderr, "KOS27 FB ready: %s %dx%d %dbpp pitch=%d smem=%zu rgb=(%u,%u,%u) off=(%d,%d)\n",
            g_fb_drv_name[0] ? g_fb_drv_name : "fb0", g_fb_w, g_fb_h, g_fb_bpp, g_fb_pitch, g_fb_size,
            g_fb_r_off, g_fb_g_off, g_fb_b_off, g_fb_xoff, g_fb_yoff);
}

static int  g_ev_fds[32];
static int  g_ev_num[32];
static int  g_ev_idx_open[32];
static int  g_ev_cnt = 0;
static volatile int g_input_reopened = 0;
static int  g_abs_px[32], g_abs_py[32], g_abs_t[32];
static int  g_abs_ax[32], g_abs_ay[32];
static int  g_abs_span_x[32], g_abs_span_y[32];

static int input_is_useful(int fd) {
    unsigned long evbits = 0;
    if (ioctl(fd, EVIOCGBIT(0, sizeof(evbits)), &evbits) < 0) return 1;
    return (evbits & ((1UL << EV_KEY) | (1UL << EV_REL) | (1UL << EV_ABS))) != 0;
}

static void input_init_slot(int slot, int ev_num, int fd) {
    g_ev_fds[slot] = fd;
    g_ev_num[slot] = ev_num;
    g_ev_idx_open[ev_num] = 1;
    g_abs_px[slot] = -1; g_abs_py[slot] = -1; g_abs_t[slot] = 0;
    g_abs_ax[slot] = 0;  g_abs_ay[slot] = 0;
    g_abs_span_x[slot] = 3200; g_abs_span_y[slot] = 2400;
    struct input_absinfo ai;
    if (ioctl(fd, EVIOCGABS(ABS_X), &ai) == 0 && (ai.maximum - ai.minimum) > 100)
        g_abs_span_x[slot] = ai.maximum - ai.minimum;
    if (ioctl(fd, EVIOCGABS(ABS_Y), &ai) == 0 && (ai.maximum - ai.minimum) > 100)
        g_abs_span_y[slot] = ai.maximum - ai.minimum;
}

static void input_remove_slot(int slot) {
    if (slot < 0 || slot >= g_ev_cnt) return;
    if (g_ev_fds[slot] >= 0) close(g_ev_fds[slot]);
    int evn = g_ev_num[slot];
    if (evn >= 0 && evn < 32) g_ev_idx_open[evn] = 0;
    int last = g_ev_cnt - 1;
    if (slot != last) {
        g_ev_fds[slot] = g_ev_fds[last];
        g_ev_num[slot] = g_ev_num[last];
        g_abs_px[slot] = g_abs_px[last]; g_abs_py[slot] = g_abs_py[last]; g_abs_t[slot] = g_abs_t[last];
        g_abs_ax[slot] = g_abs_ax[last]; g_abs_ay[slot] = g_abs_ay[last];
        g_abs_span_x[slot] = g_abs_span_x[last]; g_abs_span_y[slot] = g_abs_span_y[last];
    }
    g_ev_cnt--;
}

static void input_open_all(void) {
    g_input_reopened = 1;
    g_ev_cnt = 0;
    memset(g_ev_idx_open, 0, sizeof(g_ev_idx_open));
    for (int i = 0; i < 32 && g_ev_cnt < 32; i++) {
        char p[32]; snprintf(p, sizeof(p), "/dev/input/event%d", i);
        int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) {
            if (input_is_useful(fd)) { input_init_slot(g_ev_cnt, i, fd); g_ev_cnt++; }
            else close(fd);
        }
    }
}

static void input_rescan_new(void) {
    if (g_headless || g_ev_cnt >= 32) return;
    for (int i = 0; i < 32 && g_ev_cnt < 32; i++) {
        if (g_ev_idx_open[i]) continue;
        char p[32]; snprintf(p, sizeof(p), "/dev/input/event%d", i);
        int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd >= 0) {
            if (input_is_useful(fd)) { input_init_slot(g_ev_cnt, i, fd); g_ev_cnt++; }
            else close(fd);
        }
    }
}

static void input_close_all(void) {
    for (int i = 0; i < g_ev_cnt; i++) if (g_ev_fds[i] >= 0) close(g_ev_fds[i]);
    g_ev_cnt = 0;
    memset(g_ev_idx_open, 0, sizeof(g_ev_idx_open));
}

static const char* CURSOR_BMP[16] = {
    "K...........","KK..........","KWK.........","KWWK........",
    "KWWWK.......","KWWWWK......","KWWWWWK.....","KWWWWWWK....",
    "KWWWWWWWK...","KWWWWWWWWK..","KWWWWWKKKKK.","KWWKWWK.....",
    "KWK.KWWK....","KK..KWWK....",".....KWWK...","......KK...."
};

static inline void fb_put_hw_px(int x, int y, uint32_t c, uint32_t rm_k, uint32_t gm_k, uint32_t bm_k, int is_bgr_swap, int bpp_bytes) {
    if (x < 0 || y < 0 || x >= g_fb_w || y >= g_fb_h) return;
    size_t off = (size_t)(y + g_fb_yoff) * (size_t)g_fb_pitch + (size_t)(x + g_fb_xoff) * (size_t)bpp_bytes;
    if (off + (size_t)bpp_bytes > g_fb_size) return;
    uint32_t r = (((c >> 16) & 0xFFu) * rm_k) >> 8;
    uint32_t g = (((c >> 8)  & 0xFFu) * gm_k) >> 8;
    uint32_t b = ((c & 0xFFu) * bm_k) >> 8;
    uint8_t* dst = g_fb_map + off;
    if (g_fb_bpp == 32) {
        uint32_t v = is_bgr_swap ? ((b << 16) | (g << 8) | r) : ((r << 16) | (g << 8) | b);
        memcpy(dst, &v, 4);
    } else if (g_fb_bpp == 24) {
        if (is_bgr_swap) { dst[0] = (uint8_t)r; dst[1] = (uint8_t)g; dst[2] = (uint8_t)b; }
        else             { dst[0] = (uint8_t)b; dst[1] = (uint8_t)g; dst[2] = (uint8_t)r; }
    } else if (g_fb_bpp == 16) {
        uint16_t v = is_bgr_swap
            ? (uint16_t)(((b & 0xF8u) << 8) | ((g & 0xFCu) << 3) | ((r & 0xF8u) >> 3))
            : (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | ((b & 0xF8u) >> 3));
        memcpy(dst, &v, 2);
    }
}

static void fb_blit_rect(int rx, int ry, int rw, int rh) {
    if (g_headless || !g_backbuf) return;
    if (g_x11_mode) { x11_blit_rect(rx, ry, rw, rh); return; }
    if (!g_fb_map) return;
    int bpp_bytes = g_fb_bpp / 8;
    if (bpp_bytes < 2) return;
    int cw = g_scr_w < g_fb_w ? g_scr_w : g_fb_w;
    int ch = g_scr_h < g_fb_h ? g_scr_h : g_fb_h;
    int max_w = (g_fb_pitch / bpp_bytes) - g_fb_xoff;
    if (max_w < cw) cw = max_w;
    if (rx < 0) { rw += rx; rx = 0; }
    if (ry < 0) { rh += ry; ry = 0; }
    if (rx + rw > cw) rw = cw - rx;
    if (ry + rh > ch) rh = ch - ry;
    if (rw <= 0 || rh <= 0) return;

    int sw_dim = (!g_bl_hw_ok && g_brightness < 100) ? g_brightness : 100;
    uint32_t rm_k = (uint32_t)((sw_dim * 256) / 100);
    uint32_t gm_k = (uint32_t)(((g_night_light ? (sw_dim * 90) / 100 : sw_dim) * 256) / 100);
    uint32_t bm_k = (uint32_t)(((g_night_light ? (sw_dim * 68) / 100 : sw_dim) * 256) / 100);
    int is_bgr_swap = (g_fb_r_off == 0 && g_fb_b_off == 16);

    for (int y = ry; y < ry + rh; y++) {
        size_t row_off = (size_t)(y + g_fb_yoff) * (size_t)g_fb_pitch + (size_t)(rx + g_fb_xoff) * (size_t)bpp_bytes;
        if (row_off + (size_t)rw * (size_t)bpp_bytes > g_fb_size) break;
        const uint32_t* __restrict__ s = g_backbuf + (size_t)y * (size_t)g_scr_w + rx;
        uint8_t* __restrict__ dst = g_fb_map + row_off;
        if (g_fb_bpp == 32) {
            if (sw_dim == 100 && !g_night_light && !is_bgr_swap) {
                memcpy(dst, s, (size_t)rw * 4u);
            } else if (!is_bgr_swap && (((uintptr_t)dst & 3u) == 0u)) {
                uint32_t* __restrict__ d32 = (uint32_t*)dst;
                for (int x = 0; x < rw; x++) {
                    uint32_t c = s[x];
                    uint32_t r = (((c >> 16) & 0xFFu) * rm_k) >> 8;
                    uint32_t g = (((c >> 8)  & 0xFFu) * gm_k) >> 8;
                    uint32_t b = ((c & 0xFFu) * bm_k) >> 8;
                    d32[x] = (r << 16) | (g << 8) | b;
                }
            } else {
                for (int x = 0; x < rw; x++) {
                    uint32_t c = s[x];
                    uint32_t r = (((c >> 16) & 0xFFu) * rm_k) >> 8;
                    uint32_t g = (((c >> 8)  & 0xFFu) * gm_k) >> 8;
                    uint32_t b = ((c & 0xFFu) * bm_k) >> 8;
                    uint32_t v = is_bgr_swap ? ((b << 16) | (g << 8) | r) : ((r << 16) | (g << 8) | b);
                    memcpy(dst + (size_t)x * 4u, &v, 4);
                }
            }
        } else if (g_fb_bpp == 24) {
            for (int x = 0; x < rw; x++) {
                uint32_t c = s[x];
                uint8_t r = (uint8_t)((((c >> 16) & 0xFFu) * rm_k) >> 8);
                uint8_t g = (uint8_t)((((c >> 8)  & 0xFFu) * gm_k) >> 8);
                uint8_t b = (uint8_t)(((c & 0xFFu) * bm_k) >> 8);
                if (is_bgr_swap) { dst[x*3+0] = r; dst[x*3+1] = g; dst[x*3+2] = b; }
                else             { dst[x*3+0] = b; dst[x*3+1] = g; dst[x*3+2] = r; }
            }
        } else if (g_fb_bpp == 16) {
            for (int x = 0; x < rw; x++) {
                uint32_t c = s[x];
                uint32_t r = (((c >> 16) & 0xFFu) * rm_k) >> 8;
                uint32_t g = (((c >> 8)  & 0xFFu) * gm_k) >> 8;
                uint32_t b = ((c & 0xFFu) * bm_k) >> 8;
                uint16_t v = is_bgr_swap
                    ? (uint16_t)(((b & 0xF8u) << 8) | ((g & 0xFCu) << 3) | ((r & 0xF8u) >> 3))
                    : (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | ((b & 0xF8u) >> 3));
                memcpy(dst + (size_t)x * 2u, &v, 2);
            }
        }
    }
}

static void fb_stamp_cursor_hw(int cx, int cy) {
    if (g_headless || g_x11_mode || !g_fb_map) return;
    int bpp_bytes = g_fb_bpp / 8;
    if (bpp_bytes < 2) return;
    int sw_dim = (!g_bl_hw_ok && g_brightness < 100) ? g_brightness : 100;
    uint32_t rm = (uint32_t)((sw_dim * 256) / 100);
    uint32_t gm = (uint32_t)(((g_night_light ? (sw_dim * 90) / 100 : sw_dim) * 256) / 100);
    uint32_t bm = (uint32_t)(((g_night_light ? (sw_dim * 68) / 100 : sw_dim) * 256) / 100);
    int is_bgr_swap = (g_fb_r_off == 0 && g_fb_b_off == 16);
    for (int r = 0; r < 16; r++) {
        for (int col = 0; col < 12; col++) {
            char ch = CURSOR_BMP[r][col];
            if (ch == 'K') fb_put_hw_px(cx + col, cy + r, C_BLACK, rm, gm, bm, is_bgr_swap, bpp_bytes);
            else if (ch == 'W') fb_put_hw_px(cx + col, cy + r, C_WHITE, rm, gm, bm, is_bgr_swap, bpp_bytes);
        }
    }
    g_drawn_cx = cx;
    g_drawn_cy = cy;
}

static void fb_move_cursor_fast(int new_x, int new_y) {
    if (g_headless || g_x11_mode || !g_fb_map || !g_backbuf) return;
    if (g_drawn_cx == new_x && g_drawn_cy == new_y) return;
    if (g_drawn_cx >= 0 && g_drawn_cy >= 0) {
        fb_blit_rect(g_drawn_cx, g_drawn_cy, 12, 16);
    }
    fb_stamp_cursor_hw(new_x, new_y);
}

static void fb_present(int do_vsync) {
    (void)do_vsync;
    if (g_headless || !g_backbuf) return;
    if (!g_x11_mode && !g_fb_map) return;
    if (g_fb_full_dirty || !g_prevbuf) {
        fb_blit_rect(0, 0, g_scr_w, g_scr_h);
        if (g_prevbuf) memcpy(g_prevbuf, g_backbuf, (size_t)g_scr_w * (size_t)g_scr_h * 4u);
        g_fb_full_dirty = 0;
        if (g_x11_mode && g_x11_dpy) XFlush(g_x11_dpy);
        return;
    }
    if (!g_x11_mode && g_drawn_cx >= 0 && g_drawn_cy >= 0) {
        fb_blit_rect(g_drawn_cx, g_drawn_cy, 12, 16);
    }
    int cw = g_scr_w < g_fb_w ? g_scr_w : g_fb_w;
    int ch = g_scr_h < g_fb_h ? g_scr_h : g_fb_h;
    size_t row_bytes = (size_t)cw * 4u;
    int bx0 = cw, by0 = ch, bx1 = -1, by1 = -1;
    for (int y = 0; y < ch; y++) {
        const uint32_t* cur = g_backbuf + (size_t)y * (size_t)g_scr_w;
        uint32_t* prv       = g_prevbuf + (size_t)y * (size_t)g_scr_w;
        if (memcmp(cur, prv, row_bytes) == 0) continue;
        int x0 = 0;
        while (x0 + 2 <= cw && cur[x0] == prv[x0] && cur[x0 + 1] == prv[x0 + 1]) x0 += 2;
        while (x0 < cw && cur[x0] == prv[x0]) x0++;
        int x1 = cw - 1;
        while (x1 - 2 >= x0 && cur[x1] == prv[x1] && cur[x1 - 1] == prv[x1 - 1]) x1 -= 2;
        while (x1 > x0 && cur[x1] == prv[x1]) x1--;
        int span = x1 - x0 + 1;
        memcpy(prv + x0, cur + x0, (size_t)span * 4u);
        if (g_x11_mode) {
            if (x0 < bx0) bx0 = x0;
            if (x1 > bx1) bx1 = x1;
            if (y  < by0) by0 = y;
            if (y  > by1) by1 = y;
        } else {
            fb_blit_rect(x0, y, span, 1);
        }
    }
    if (g_x11_mode && bx1 >= bx0 && by1 >= by0) {
        x11_blit_rect(bx0, by0, bx1 - bx0 + 1, by1 - by0 + 1);
    }
    if (g_x11_mode && g_x11_dpy) XFlush(g_x11_dpy);
}

/* ---------------- UTF-8 <-> CP1251 ---------------- */
static void utf8_to_cp1251(const char* in, char* out, int max_out) {
    int j = 0; const unsigned char* s = (const unsigned char*)in;
    while (*s && j < max_out - 1) {
        if (*s < 0x80) out[j++] = (char)*s++;
        else if ((s[0] & 0xE0) == 0xC0 && s[1]) {
            uint32_t cp = ((uint32_t)(s[0]&0x1F)<<6)|(uint32_t)(s[1]&0x3F); s += 2;
            if (cp >= 0x0410 && cp <= 0x044F) out[j++] = (char)(cp - 0x0410 + 0xC0);
            else if (cp == 0x0401) out[j++] = (char)0xA8; else if (cp == 0x0451) out[j++] = (char)0xB8;
            else if (cp == 0x00AB) out[j++] = (char)0xAB; else if (cp == 0x00BB) out[j++] = (char)0xBB; else out[j++] = ' ';
        } else if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
            uint32_t cp = ((uint32_t)(s[0]&0x0F)<<12)|((uint32_t)(s[1]&0x3F)<<6)|(uint32_t)(s[2]&0x3F); s += 3;
            if (cp == 0x2013 || cp == 0x2014) out[j++] = '-'; else if (cp == 0x2116) out[j++] = (char)0xB9; else out[j++] = ' ';
        } else s++;
    }
    out[j] = 0;
}
static void cp1251_to_utf8(const char* in, char* out, int max_out) {
    int j = 0; const unsigned char* s = (const unsigned char*)in;
    while (*s && j < max_out - 4) {
        unsigned char c = *s++;
        if (c < 0x80) out[j++] = (char)c;
        else {
            uint32_t cp = '?';
            if (c >= 0xC0) cp = 0x0410u + (uint32_t)(c - 0xC0u);
            else if (c == 0xA8) cp = 0x0401u; else if (c == 0xB8) cp = 0x0451u; else if (c == 0xAB) cp = 0x00ABu; else if (c == 0xBB) cp = 0x00BBu; else if (c == 0xB9) cp = 0x2116u;
            if (cp < 0x80) out[j++] = (char)cp;
            else if (cp < 0x800) { out[j++] = (char)(0xC0|(cp>>6)); out[j++] = (char)(0x80|(cp&0x3F)); }
            else { out[j++] = (char)(0xE0|(cp>>12)); out[j++] = (char)(0x80|((cp>>6)&0x3F)); out[j++] = (char)(0x80|(cp&0x3F)); }
        }
    }
    out[j] = 0;
}

/* ---------------- Non-Blocking ALSA Audio ---------------- */
static int g_volume_pct = 80, g_sound_muted = 0;
#define DETACHED_MAX 64
static pthread_mutex_t g_det_mtx = PTHREAD_MUTEX_INITIALIZER;
static pid_t g_det_pids[DETACHED_MAX];

static void reap_detached_pids(void) {
    pthread_mutex_lock(&g_det_mtx);
    for (int i = 0; i < DETACHED_MAX; i++) {
        if (g_det_pids[i] > 0) {
            int st = 0;
            pid_t r = waitpid(g_det_pids[i], &st, WNOHANG);
            if (r > 0 || (r < 0 && errno == ECHILD)) g_det_pids[i] = 0;
        }
    }
    pthread_mutex_unlock(&g_det_mtx);
}

/* Lock-free posix_spawn(): eliminates multithreaded fork() deadlock on first app open! */
static void spawn_detached(char* const argv[]) {
    if (!argv || !argv[0]) return;
    posix_spawn_file_actions_t fa;
    if (posix_spawn_file_actions_init(&fa) != 0) return;
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDWR, 0);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_RDWR, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_RDWR, 0);
    pid_t pid = 0;
    int rc = posix_spawnp(&pid, argv[0], &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    if (rc == 0 && pid > 0) {
        pthread_mutex_lock(&g_det_mtx);
        int stored = 0;
        for (int i = 0; i < DETACHED_MAX; i++) {
            if (g_det_pids[i] > 0) {
                int st = 0;
                pid_t r = waitpid(g_det_pids[i], &st, WNOHANG);
                if (r > 0 || (r < 0 && errno == ECHILD)) g_det_pids[i] = 0;
            }
            if (!stored && g_det_pids[i] <= 0) { g_det_pids[i] = pid; stored = 1; }
        }
        pthread_mutex_unlock(&g_det_mtx);
    }
}
static void audio_get_card(char* out, size_t n) {
    strcpy(out, "0");
    FILE* f = fopen("/tmp/kos27_audio_card", "r");
    if (f) {
        char b[16] = "";
        if (fgets(b, sizeof(b), f)) {
            int num = atoi(b);
            if (num >= 0 && num < 16) snprintf(out, n, "%d", num);
        }
        fclose(f);
    }
}
static int g_vol_apply_pend = 0;
static long long g_vol_last_ms = 0;
static void audio_apply_volume_now(void) {
    if (g_headless) return;
    char card[16], cmd[360]; audio_get_card(card, sizeof(card));
    if (g_sound_muted || g_volume_pct <= 0) {
        snprintf(cmd, sizeof(cmd), "amixer -c %s -q sset Master mute 2>/dev/null; pactl set-sink-mute @DEFAULT_SINK@ 1 2>/dev/null", card);
    } else {
        snprintf(cmd, sizeof(cmd), "amixer -c %s -q sset Master unmute %d%% 2>/dev/null; amixer -c %s -q sset Speaker unmute 100%% 2>/dev/null; amixer -c %s -q sset Headphone unmute 100%% 2>/dev/null; pactl set-sink-mute @DEFAULT_SINK@ 0 2>/dev/null; pactl set-sink-volume @DEFAULT_SINK@ %d%% 2>/dev/null",
                 card, g_volume_pct, card, card, g_volume_pct);
    }
    char* av[] = {"/bin/sh", "-c", cmd, NULL};
    spawn_detached(av);
}
static void audio_apply_volume(void) {
    if (g_headless) return;
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    long long nms = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
    if (nms - g_vol_last_ms >= 80 || g_sound_muted) { g_vol_last_ms = nms; g_vol_apply_pend = 0; audio_apply_volume_now(); }
    else g_vol_apply_pend = 1;
}
static void play_sound_async_ex(const char* name, int force_ui) {
    if (g_headless || g_sound_muted || g_volume_pct <= 0) return;
    if (!force_ui && !g_ui_sounds) return;
    if (strcmp(name, "click") == 0) {
        static long long last_click_ms = 0;
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        long long now_ms = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
        if (now_ms - last_click_ms < 55) return;
        last_click_ms = now_ms;
    }
    char p[160]; snprintf(p, sizeof(p), "/tmp/kos27_sounds/%s.wav", name);
    if (access(p, R_OK) != 0) snprintf(p, sizeof(p), "%s/%s.wav", KOS_SOUNDS_DIR, name);
    char* av[] = {"aplay","-q",p,NULL}; spawn_detached(av);
}
static void play_sound_async(const char* name) { play_sound_async_ex(name, 0); }
static void play_sound_sync(const char* name) {
    if (g_headless || g_sound_muted || g_volume_pct <= 0) return;
    char p[160]; snprintf(p, sizeof(p), "/tmp/kos27_sounds/%s.wav", name);
    if (access(p, R_OK) != 0) snprintf(p, sizeof(p), "%s/%s.wav", KOS_SOUNDS_DIR, name);
    pid_t pid = fork(); if (pid == 0) { int dn = open("/dev/null", O_RDWR | O_CLOEXEC); if (dn >= 0) { dup2(dn,0); dup2(dn,1); dup2(dn,2); close(dn); } execlp("aplay","aplay","-q",p,(char*)NULL); _exit(127); }
    else if (pid > 0) { int st = 0; waitpid(pid, &st, 0); }
}

/* ---------------- Drawing Primitives ---------------- */
static inline void put_px(int x, int y, uint32_t c) { if ((uint32_t)x < (uint32_t)g_scr_w && (uint32_t)y < (uint32_t)g_scr_h) g_backbuf[y * g_scr_w + x] = c; }
static inline uint32_t rgb_lerp(uint32_t c0, uint32_t c1, int t, int max_t) {
    if (max_t <= 0) return c0;
    int r0=(int)((c0>>16)&0xFF), g0=(int)((c0>>8)&0xFF), b0=(int)(c0&0xFF), r1=(int)((c1>>16)&0xFF), g1=(int)((c1>>8)&0xFF), b1=(int)(c1&0xFF);
    return ((uint32_t)(r0+((r1-r0)*t)/max_t)<<16)|((uint32_t)(g0+((g1-g0)*t)/max_t)<<8)|(uint32_t)(b0+((b1-b0)*t)/max_t);
}
static void fill_rect(int x, int y, int w, int h, uint32_t c) {
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > g_scr_w) w = g_scr_w - x;
    if (y + h > g_scr_h) h = g_scr_h - y;
    if (w <= 0 || h <= 0) return;
    for (int r = y; r < y + h; r++) {
        uint32_t* __restrict__ row = g_backbuf + (size_t)r * (size_t)g_scr_w + x;
        for (int i = 0; i < w; i++) row[i] = c;
    }
}
static void fill_hgrad(int x, int y, int w, int h, uint32_t c0, uint32_t c1) {
    if (w <= 0 || h <= 0) return;
    int x0 = x < 0 ? 0 : x;
    int y0 = y < 0 ? 0 : y;
    int x1 = x + w > g_scr_w ? g_scr_w : x + w;
    int y1 = y + h > g_scr_h ? g_scr_h : y + h;
    int cw = x1 - x0;
    if (cw <= 0 || y1 <= y0) return;
    /* Division-free 16.16 fixed-point horizontal gradient (auto-vectorized for Broadwell AVX2) */
    int32_t r0 = (int32_t)((c0 >> 16) & 0xFFu), g0 = (int32_t)((c0 >> 8) & 0xFFu), b0 = (int32_t)(c0 & 0xFFu);
    int32_t r1 = (int32_t)((c1 >> 16) & 0xFFu), g1 = (int32_t)((c1 >> 8) & 0xFFu), b1 = (int32_t)(c1 & 0xFFu);
    int32_t dr = ((r1 - r0) * 65536) / w;
    int32_t dg = ((g1 - g0) * 65536) / w;
    int32_t db = ((b1 - b0) * 65536) / w;
    int32_t off = x0 - x;
    int32_t rf = (r0 << 16) + dr * off;
    int32_t gf = (g0 << 16) + dg * off;
    int32_t bf = (b0 << 16) + db * off;
    uint32_t* __restrict__ first = g_backbuf + (size_t)y0 * (size_t)g_scr_w + x0;
    for (int i = 0; i < cw; i++) {
        first[i] = ((uint32_t)(rf >> 16) << 16) | ((uint32_t)(gf >> 16) << 8) | (uint32_t)(bf >> 16);
        rf += dr; gf += dg; bf += db;
    }
    size_t rb = (size_t)cw * 4u;
    for (int r = y0 + 1; r < y1; r++) {
        memcpy(g_backbuf + (size_t)r * (size_t)g_scr_w + x0, first, rb);
    }
}
static void darken_rect_fast(int x0, int y0, int x1, int y1) {
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > g_scr_w) x1 = g_scr_w;
    if (y1 > g_scr_h) y1 = g_scr_h;
    int cnt = x1 - x0;
    if (cnt <= 0) return;
    for (int r = y0; r < y1; r++) {
        uint32_t* __restrict__ row = g_backbuf + (size_t)r * (size_t)g_scr_w + x0;
        for (int col = 0; col < cnt; col++) row[col] = (row[col] >> 1) & 0x007F7F7Fu;
    }
}
static void draw_soft_shadow(int x, int y, int w, int h) {
    darken_rect_fast(x + w, y + 6, x + w + 6, y + h + 6);
    darken_rect_fast(x + 6, y + h, x + w,     y + h + 6);
}
static void draw_rect_outline(int x, int y, int w, int h, uint32_t c) { fill_rect(x, y, w, 1, c); fill_rect(x, y+h-1, w, 1, c); fill_rect(x, y, 1, h, c); fill_rect(x+w-1, y, 1, h, c); }
static void draw_bevel_box(int x, int y, int w, int h, uint32_t bg, int pressed) {
    fill_rect(x, y, w, h, bg);
    uint32_t hi1 = pressed ? C_SHADOW : C_WHITE, hi2 = pressed ? C_DARK : C_LIGHT, lo1 = pressed ? C_WHITE : C_SHADOW, lo2 = pressed ? C_LIGHT : C_DARK;
    fill_rect(x, y, w, 1, hi1); fill_rect(x, y, 1, h, hi1); fill_rect(x+1, y+1, w-2, 1, hi2); fill_rect(x+1, y+1, 1, h-2, hi2);
    fill_rect(x, y+h-1, w, 1, lo1); fill_rect(x+w-1, y, 1, h, lo1); fill_rect(x+1, y+h-2, w-2, 1, lo2); fill_rect(x+w-2, y+1, 1, h-2, lo2);
}
static void draw_line(int x0, int y0, int x1, int y1, uint32_t c) {
    int dx = abs(x1 - x0), sx = (x0 < x1) ? 1 : -1, dy = -abs(y1 - y0), sy = (y0 < y1) ? 1 : -1, err = dx + dy;
    for (int g = 0; g < 5000; g++) { put_px(x0, y0, c); if (x0 == x1 && y0 == y1) break; int e2 = err * 2; if (e2 >= dy) { err += dy; x0 += sx; } if (e2 <= dx) { err += dx; y0 += sy; } }
}
static int text_width(const char* s, int mono) { int w = 0; while (*s) { uint8_t ch = (uint8_t)*s++; w += mono ? 8 : FONT_W[ch]; } return w; }
static void draw_text_ex(int x, int y, const char* s, uint32_t col, int mono, int bold) {
    if (y >= g_scr_h || y + 16 <= 0) return;
    while (*s) {
        uint8_t ch = (uint8_t)*s++;
        int adv = mono ? 8 : FONT_W[ch];
        if (x >= g_scr_w) break;
        if (x + 17 > 0) {
            if (x >= 0 && x + 17 <= g_scr_w && y >= 0 && y + 16 <= g_scr_h) {
                for (int r = 0; r < 16; r++) {
                    unsigned bits = (unsigned)FONT_DATA[ch][r];
                    if (!bits) continue;
                    if (bold) bits |= (bits << 1);
                    uint32_t* __restrict__ row = g_backbuf + (size_t)(y + r) * (size_t)g_scr_w + x;
                    while (bits) {
                        int cbit = __builtin_ctz(bits);
                        row[cbit] = col;
                        bits &= (bits - 1u);
                    }
                }
            } else {
                for (int r = 0; r < 16; r++) {
                    unsigned bits = (unsigned)FONT_DATA[ch][r];
                    if (!bits) continue;
                    if (bold) bits |= (bits << 1);
                    while (bits) {
                        int cbit = __builtin_ctz(bits);
                        put_px(x + cbit, y + r, col);
                        bits &= (bits - 1u);
                    }
                }
            }
        }
        x += adv;
    }
}
static inline void draw_text(int x, int y, const char* s, uint32_t col, int mono) { draw_text_ex(x, y, s, col, mono, 0); }
static inline void draw_text_bold(int x, int y, const char* s, uint32_t col, int mono) { draw_text_ex(x, y, s, col, mono, 1); }
static void draw_icon(int x, int y, int icon_id) {
    const uint8_t* __restrict__ d = ICONS[icon_id];
    if (x >= 0 && y >= 0 && x + 32 <= g_scr_w && y + 32 <= g_scr_h) {
        for (int r = 0; r < 32; r++) {
            uint32_t* __restrict__ row = g_backbuf + (size_t)(y + r) * (size_t)g_scr_w + x;
            const uint8_t* __restrict__ sr = d + r * 32;
            for (int col = 0; col < 32; col++) {
                uint8_t p = sr[col];
                if (p != 255) row[col] = ICON_PAL32[p & 15];
            }
        }
    } else {
        for (int r = 0; r < 32; r++)
            for (int col = 0; col < 32; col++) {
                uint8_t p = d[r * 32 + col];
                if (p != 255) put_px(x + col, y + r, ICON_PAL32[p & 15]);
            }
    }
}
static void draw_button(int x, int y, int w, int h, const char* lbl) { draw_bevel_box(x, y, w, h, C_FACE, 0); draw_text(x + (w - text_width(lbl, 0)) / 2, y + (h - 15) / 2, lbl, C_INK, 0); }
static void draw_toggle_btn(int x, int y, int w, int h, const char* lbl, int act) { draw_bevel_box(x, y, w, h, act ? C_NAVY : C_FACE, act); draw_text(x + (w - text_width(lbl, 0)) / 2, y + (h - 15) / 2, lbl, act ? C_WHITE : C_INK, 0); }
static int in_rect(int px, int py, int x, int y, int w, int h) { return (px >= x && px < x + w && py >= y && py < y + h); }

static void draw_window_frame_ex(int x, int y, int w, int h, const char* title, int active, int is_max) {
    if (!is_max) draw_soft_shadow(x, y, w, h);
    draw_bevel_box(x, y, w, h, C_FACE, 0);
    fill_hgrad(x + 4, y + 4, w - 8, 24, active ? C_NAVY : C_INACT_L, active ? C_SKY : C_INACT_R);
    draw_text_bold(x + 12, y + 8, title, active ? C_WHITE : C_LIGHT, 0);
    int by = y + 7;
    int mn = x + w - 65; draw_bevel_box(mn, by, 18, 18, C_FACE, 0); fill_rect(mn + 4, by + 12, 9, 2, C_BLACK);
    int mx = x + w - 45; draw_bevel_box(mx, by, 18, 18, C_FACE, 0);
    if (is_max) {
        draw_rect_outline(mx + 6, by + 4, 8, 7, C_BLACK);
        fill_rect(mx + 4, by + 7, 8, 7, C_FACE);
        draw_rect_outline(mx + 4, by + 7, 8, 7, C_BLACK);
        fill_rect(mx + 4, by + 7, 8, 2, C_BLACK);
    } else {
        draw_rect_outline(mx + 4, by + 4, 10, 10, C_BLACK);
        fill_rect(mx + 4, by + 4, 10, 2, C_BLACK);
    }
    int cx = x + w - 25; draw_bevel_box(cx, by, 18, 18, C_FACE, 0);
    draw_line(cx+5, by+5, cx+12, by+12, C_BLACK); draw_line(cx+6, by+5, cx+12, by+11, C_BLACK);
    draw_line(cx+12, by+5, cx+5, by+12, C_BLACK); draw_line(cx+11, by+5, cx+5, by+11, C_BLACK);
    if (!is_max) {
        int gx = x + w - 15, gy = y + h - 15;
        draw_line(gx + 3,  gy + 11, gx + 11, gy + 3,  C_DARK);
        draw_line(gx + 4,  gy + 11, gx + 11, gy + 4,  C_WHITE);
        draw_line(gx + 7,  gy + 11, gx + 11, gy + 7,  C_DARK);
        draw_line(gx + 8,  gy + 11, gx + 11, gy + 8,  C_WHITE);
        draw_line(gx + 10, gy + 11, gx + 11, gy + 10, C_DARK);
    }
}
static int hit_min_btn  (int mx, int my, int x, int y, int w) { return in_rect(mx, my, x + w - 65, y + 7, 18, 18); }
static int hit_max_btn  (int mx, int my, int x, int y, int w) { return in_rect(mx, my, x + w - 45, y + 7, 18, 18); }
static int hit_close_btn(int mx, int my, int x, int y, int w) { return in_rect(mx, my, x + w - 25, y + 7, 18, 18); }
static int hit_titlebar (int mx, int my, int x, int y, int w) { return in_rect(mx, my, x + 4, y + 4, w - 72, 24); }
/* Returns resize bitmask: 1=Right, 2=Bottom, 4=Left, 8=Top (includes 6px outer halo for easy touchpad grab!) */
static int hit_resize_zone(int mx, int my, int x, int y, int w, int h) {
    if (!in_rect(mx, my, x - 6, y - 6, w + 12, h + 12)) return 0;
    /* Corners first (22x22 grab zone) */
    if (in_rect(mx, my, x + w - 16, y + h - 16, 22, 22)) return (1 | 2);
    if (in_rect(mx, my, x - 6,      y + h - 16, 22, 22)) return (4 | 2);
    if (in_rect(mx, my, x - 6,      y - 6,      18, 18)) return (4 | 8);
    if (in_rect(mx, my, x + w - 12, y - 6,      18, 12)) return (1 | 8);
    int m = 0;
    if (mx >= x + w - 8 && mx < x + w + 6 && my >= y + 26 && my < y + h + 6) m |= 1;
    if (mx >= x - 6     && mx < x + 8     && my >= y + 26 && my < y + h + 6) m |= 4;
    if (my >= y + h - 8 && my < y + h + 6 && mx >= x - 6  && mx < x + w + 6) m |= 2;
    if (my >= y - 6     && my < y + 4     && mx >= x - 6  && mx < x + w + 6) m |= 8;
    return m;
}

/* ---------------- Include Modular Subsystems (VPN, Webcam+Mic, PowerPoint Pro!) ---------------- */
#include "kos27_vpn.h"
static _Atomic int g_need_fm_refresh  = 0;
static _Atomic int g_need_med_refresh = 0;
static int g_paint_drawing = 0;
#include "kos27_media.h"
static int has_ext_ci(const char* name, const char* ext);
#include "kos27_ppt.h"
#include "kos27_bt.h"
#include "kos27_daily.h"
#include "kos27_display.h"
#include "kos27_kosrar.h"
#include "kos27_diag.h"
static void launch_real_browser(const char* url);
#include "kos27_av.h"
#include "kos27_excel.h"
#include "kos27_printer.h"
#include "kos27_store.h"

/* ---------------- Accurate ACPI Battery ---------------- */
typedef struct { int present, on_ac, charging, pct, mins_to_full, mins_to_empty; char name[32]; } BatState;
static BatState g_bat = {0, 1, 0, -1, -1, -1, ""};

static char g_bat_dir_cache[160] = "";
static char g_ac_online_cache[200] = "";
static int  g_bat_probed = 0;

static void battery_poll(void) {
    if (g_headless) { g_bat.present=1; g_bat.on_ac=1; g_bat.charging=1; g_bat.pct=62; g_bat.mins_to_full=38; g_bat.mins_to_empty=-1; strcpy(g_bat.name,"BAT0"); return; }
    if (!g_bat_probed) {
        g_bat_probed = 1;
        DIR* d = opendir("/sys/class/power_supply");
        if (d) {
            struct dirent* e;
            while ((e = readdir(d)) != NULL) {
                if (e->d_name[0] == '.') continue;
                char tp[200], tv[32]; snprintf(tp, sizeof(tp), "/sys/class/power_supply/%.80s/type", e->d_name); read_sysfs_str(tp, tv, sizeof(tv));
                if (strcmp(tv, "Battery") == 0 && !g_bat_dir_cache[0]) {
                    snprintf(g_bat_dir_cache, sizeof(g_bat_dir_cache), "/sys/class/power_supply/%.80s", e->d_name);
                    snprintf(g_bat.name, sizeof(g_bat.name), "%.30s", e->d_name);
                } else if (strcmp(tv, "Mains") == 0 && !g_ac_online_cache[0]) {
                    snprintf(g_ac_online_cache, sizeof(g_ac_online_cache), "/sys/class/power_supply/%.80s/online", e->d_name);
                }
            }
            closedir(d);
        }
    }
    const char* bat_dir = g_bat_dir_cache;
    int mains_online = g_ac_online_cache[0] ? (int)read_sysfs_long(g_ac_online_cache, -1) : -1;
    if (!bat_dir[0]) { g_bat.present=0; g_bat.on_ac=1; g_bat.charging=0; g_bat.pct=-1; g_bat.mins_to_full=-1; g_bat.mins_to_empty=-1; return; }
    char p[200], st[32]; g_bat.present = 1;
    snprintf(p, sizeof(p), "%s/status", bat_dir); read_sysfs_str(p, st, sizeof(st));
    g_bat.charging = (strcmp(st, "Charging") == 0);
    g_bat.on_ac = (mains_online >= 0) ? (mains_online == 1) : (strcmp(st, "Discharging") != 0);
    long now = -1, full = -1, rate = -1;
    snprintf(p, sizeof(p), "%s/energy_now", bat_dir); now = read_sysfs_long(p, -1);
    snprintf(p, sizeof(p), "%s/energy_full", bat_dir); full = read_sysfs_long(p, -1);
    snprintf(p, sizeof(p), "%s/power_now", bat_dir); rate = read_sysfs_long(p, -1);
    if (now < 0 || full <= 0) {
        snprintf(p, sizeof(p), "%s/charge_now", bat_dir); now = read_sysfs_long(p, -1);
        snprintf(p, sizeof(p), "%s/charge_full", bat_dir); full = read_sysfs_long(p, -1);
        snprintf(p, sizeof(p), "%s/current_now", bat_dir); rate = read_sysfs_long(p, -1);
    }
    snprintf(p, sizeof(p), "%s/capacity", bat_dir); long cap = read_sysfs_long(p, -1);
    if (cap >= 0 && cap <= 100) g_bat.pct = (int)cap;
    else if (now >= 0 && full > 0) g_bat.pct = (int)((now * 100LL) / full); else g_bat.pct = -1;
    if (g_bat.pct > 100) g_bat.pct = 100;
    g_bat.mins_to_full = -1; g_bat.mins_to_empty = -1;
    if (rate > 1000 && now >= 0 && full > 0) { if (g_bat.charging && full > now) g_bat.mins_to_full = (int)(((full - now) * 60LL) / rate); else if (!g_bat.on_ac) g_bat.mins_to_empty = (int)((now * 60LL) / rate); }
    if (g_bat.pct >= 0) { if (g_bat.charging && g_bat.pct < 100 && g_bat.mins_to_full < 0) g_bat.mins_to_full = ((100 - g_bat.pct) * 11) / 10 + 1; if (!g_bat.on_ac && g_bat.mins_to_empty < 0) g_bat.mins_to_empty = (g_bat.pct * 22) / 10; }
}
static void fmt_mins_ru(int mins, char* out, size_t n) { if (mins < 0) snprintf(out, n, "\342\373\367\350\361\353\377\345\362\361\377..."); else if (mins >= 60) snprintf(out, n, "%d \367 %d \354\350\355", mins/60, mins%60); else snprintf(out, n, "%d \354\350\355", mins); }

/* ---------------- Real Native Wi-Fi (nmcli) ---------------- */
#define WIFI_MAX 12
typedef struct { char ssid_utf8[64], ssid_cp[40]; int signal, secured, active; } WifiItem;
static pthread_mutex_t g_wifi_mtx = PTHREAD_MUTEX_INITIALIZER;
static WifiItem g_wifi_nets[WIFI_MAX];
static int g_wifi_cnt = 0, g_wifi_sel = 0, g_wifi_busy = 0, g_wifi_connected = 0;
static char g_wifi_cur_ssid[40] = "", g_wifi_pass[48] = "", g_wifi_status[80] = "\315\340\346\354\350\362\345 \253\317\356\350\361\352 \361\345\362\345\351 Wi-Fi\273";
static char g_wifi_hw[64] = "\302\361\362\360\356\345\355\355\373\351 Wi-Fi \340\344\340\357\362\345\360 HP ProBook 420 G2";

static void wifi_detect_hw(void) {
    if (g_headless) return;
    FILE* p = popen("lspci 2>/dev/null | grep -i -E 'network|wireless|wi-fi' | head -n 1 | cut -d: -f3-", "re");
    if (p) {
        char buf[128] = {0};
        if (fgets(buf, sizeof(buf), p)) {
            char* s = buf; while (*s == ' ') s++;
            size_t l = strlen(s); while (l>0&&(s[l-1]=='\n'||s[l-1]=='\r')) s[--l]=0;
            if (l > 2) { pthread_mutex_lock(&g_wifi_mtx); utf8_to_cp1251(s, g_wifi_hw, sizeof(g_wifi_hw)); pthread_mutex_unlock(&g_wifi_mtx); }
        }
        pclose(p);
    }
}
static void wifi_hw_copy(char* out, size_t n) {
    pthread_mutex_lock(&g_wifi_mtx); snprintf(out, n, "%s", g_wifi_hw); pthread_mutex_unlock(&g_wifi_mtx);
}
static char* nmcli_split_col(char* s) {
    for (char* p = s; *p; p++) {
        if (*p == '\\' && p[1]) { p++; continue; }
        if (*p == ':') { *p = 0; return p + 1; }
    }
    return NULL;
}
static void nmcli_unescape_ssid(const char* src, char* dst, size_t n) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 1 < n; i++) {
        if (src[i] == '\\' && src[i + 1] == ':') { dst[j++] = ':'; i++; }
        else dst[j++] = src[i];
    }
    dst[j] = 0;
}
static void* wifi_scan_thread(void* arg) {
    (void)arg;
    if (g_headless) {
        pthread_mutex_lock(&g_wifi_mtx); g_wifi_cnt = 2;
        strcpy(g_wifi_nets[0].ssid_cp,"Home_WiFi_5G"); g_wifi_nets[0].signal=94; g_wifi_nets[0].secured=1; g_wifi_nets[0].active=1;
        strcpy(g_wifi_nets[1].ssid_cp,"Keenetic-420"); g_wifi_nets[1].signal=72; g_wifi_nets[1].secured=1; g_wifi_nets[1].active=0;
        g_wifi_connected=1; strcpy(g_wifi_cur_ssid,"Home_WiFi_5G"); strcpy(g_wifi_status,"\317\356\344\352\353\376\367\345\355\356: Home_WiFi_5G");
        g_wifi_busy=0; pthread_mutex_unlock(&g_wifi_mtx); kos_request_redraw(); return NULL;
    }
    char* unblk[] = {"nmcli","radio","wifi","on",NULL}; spawn_detached(unblk);
    FILE* fp = popen("nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY dev wifi list --rescan yes 2>/dev/null", "re");
    WifiItem tmp[WIFI_MAX]; memset(tmp, 0, sizeof(tmp)); int cnt = 0, conn = 0; char cur_cp[40] = "";
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp) && cnt < WIFI_MAX) {
            size_t l = strlen(line); while (l>0&&(line[l-1]=='\n'||line[l-1]=='\r')) line[--l]=0;
            char* p1 = nmcli_split_col(line); if (!p1) continue; char* p2 = nmcli_split_col(p1); if (!p2) continue; char* p3 = nmcli_split_col(p2); if (!p3) continue;
            char ssid_clean[64]; nmcli_unescape_ssid(p1, ssid_clean, sizeof(ssid_clean));
            if (!ssid_clean[0]) continue;
            int dup=0; for (int i=0;i<cnt;i++) if (strcmp(tmp[i].ssid_utf8,ssid_clean)==0){dup=1;break;} if (dup) continue;
            snprintf(tmp[cnt].ssid_utf8, sizeof(tmp[cnt].ssid_utf8), "%.62s", ssid_clean); utf8_to_cp1251(ssid_clean, tmp[cnt].ssid_cp, 40);
            tmp[cnt].signal = atoi(p2); tmp[cnt].secured = (p3[0] && strcmp(p3,"--")!=0); tmp[cnt].active = (line[0]=='*');
            if (tmp[cnt].active) { conn = 1; snprintf(cur_cp, sizeof(cur_cp), "%.38s", tmp[cnt].ssid_cp); } cnt++;
        }
        pclose(fp);
    }
    pthread_mutex_lock(&g_wifi_mtx); memcpy(g_wifi_nets, tmp, sizeof(tmp)); g_wifi_cnt = cnt; if (g_wifi_sel >= cnt) g_wifi_sel = 0;
    g_wifi_connected = conn; if (conn) snprintf(g_wifi_cur_ssid, sizeof(g_wifi_cur_ssid), "%.38s", cur_cp);
    if (cnt > 0 && conn) snprintf(g_wifi_status, sizeof(g_wifi_status), "\317\356\344\352\353\376\367\345\355\356: %.38s", cur_cp);
    else if (cnt > 0) snprintf(g_wifi_status, sizeof(g_wifi_status), "\315\340\351\344\345\355\356 \361\345\362\345\351: %d. \302\373\341\345\360\350\362\345 \361\345\362\374 \350 \342\342\345\344\350\362\345 \357\340\360\356\353\374.", cnt);
    else strcpy(g_wifi_status, "\321\345\362\350 \355\345 \355\340\351\344\345\355\373. \317\360\356\342\345\360\374\362\345 \352\355\356\357\352\363 Wi-Fi (Fn+F12).");
    g_wifi_busy = 0; pthread_mutex_unlock(&g_wifi_mtx); kos_request_redraw(); return NULL;
}
typedef struct { char ssid[64], pass[64]; } WifiConnArgs;
static void* wifi_connect_thread(void* varg) {
    WifiConnArgs* a = (WifiConnArgs*)varg; pid_t pid = fork(); int ok = 0;
    if (pid == 0) { int dn = open("/dev/null", O_WRONLY | O_CLOEXEC); if (dn>=0){dup2(dn,1);dup2(dn,2);close(dn);} if (a->pass[0]){char* av[]={"nmcli","dev","wifi","connect",a->ssid,"password",a->pass,NULL};execvp("nmcli",av);} else {char* av[]={"nmcli","dev","wifi","connect",a->ssid,NULL};execvp("nmcli",av);} _exit(127); }
    else if (pid > 0) { int st = 0; waitpid(pid, &st, 0); ok = (WIFEXITED(st) && WEXITSTATUS(st) == 0); }
    char sc[40]; utf8_to_cp1251(a->ssid, sc, 40); free(a);
    pthread_mutex_lock(&g_wifi_mtx);
    if (ok) { g_wifi_connected=1; snprintf(g_wifi_cur_ssid,sizeof(g_wifi_cur_ssid),"%.38s",sc); snprintf(g_wifi_status,sizeof(g_wifi_status),"\317\356\344\352\353\376\367\345\355\356 \352 Wi-Fi: %.38s",sc); play_sound_async("connect"); }
    else { strcpy(g_wifi_status,"\316\370\350\341\352\340 \357\356\344\352\353\376\367\345\355\350\377. \317\360\356\342\345\360\374\362\345 \357\340\360\356\353\374."); play_sound_async("error"); }
    g_wifi_busy=0; pthread_mutex_unlock(&g_wifi_mtx); kos_request_redraw(); return NULL;
}
static void wifi_start_scan(void) { pthread_mutex_lock(&g_wifi_mtx); if (g_wifi_busy){pthread_mutex_unlock(&g_wifi_mtx);return;} g_wifi_busy=1; strcpy(g_wifi_status,"\317\356\350\361\352 \361\345\362\345\351 Wi-Fi..."); pthread_mutex_unlock(&g_wifi_mtx); pthread_t th; if (pthread_create(&th,NULL,wifi_scan_thread,NULL)==0) pthread_detach(th); else { pthread_mutex_lock(&g_wifi_mtx); g_wifi_busy=0; pthread_mutex_unlock(&g_wifi_mtx); } }
static void wifi_start_connect(void) { pthread_mutex_lock(&g_wifi_mtx); if (g_wifi_busy||g_wifi_cnt<=0||g_wifi_sel>=g_wifi_cnt){pthread_mutex_unlock(&g_wifi_mtx);return;} g_wifi_busy=1; strcpy(g_wifi_status,"\317\356\344\352\353\376\367\345\355\350\345..."); WifiConnArgs* a=(WifiConnArgs*)calloc(1,sizeof(WifiConnArgs)); if (!a){g_wifi_busy=0;pthread_mutex_unlock(&g_wifi_mtx);return;} snprintf(a->ssid,sizeof(a->ssid),"%.62s",g_wifi_nets[g_wifi_sel].ssid_utf8); cp1251_to_utf8(g_wifi_pass,a->pass,64); pthread_mutex_unlock(&g_wifi_mtx); pthread_t th; if (pthread_create(&th,NULL,wifi_connect_thread,a)==0) pthread_detach(th); else { free(a); pthread_mutex_lock(&g_wifi_mtx); g_wifi_busy=0; pthread_mutex_unlock(&g_wifi_mtx); } }

/* ---------------- Persistent Config & Setup ---------------- */
static int g_setup_step = 0, g_key_ok = 0, g_wallpaper = 0, g_mouse_sens = 1, g_kbd_ru = 1;
static char g_key_buf[24] = "", g_key_msg[64] = "", g_username[24] = "\317\356\353\374\347\356\342\340\362\345\353\374", g_cpu_brand[64] = "Intel Core i5-5200U", g_settings_msg[64] = "";
static char g_gpu_info[88] = "Intel HD Graphics 5500 [3D: OpenGL + Vulkan]";
static pthread_mutex_t g_gpu_mtx = PTHREAD_MUTEX_INITIALIZER;
static int  g_gpu_3d_ok = 0;
static const int MOUSE_SENS_NUM[5] = { 1, 2, 3, 4, 6 };
static const char* MOUSE_SENS_LABELS[5] = { "0.5x","1.0x","1.5x","2.0x","3.0x" };

static int validate_key_div7(const char* s) { int d=0, r=0, nz=0; for (int i=0;s[i];i++) { char c=s[i]; if (c=='-'||c==' ') continue; if (c<'0'||c>'9') return -1; int v=c-'0'; if (v) nz=1; r=(r*10+v)%7; d++; } return (d<1||!nz)?-1:r; }
static void detect_cpu(void) { FILE* f = fopen("/proc/cpuinfo","r"); if (!f) return; char ln[160]; while (fgets(ln,sizeof(ln),f)) if (strncmp(ln,"model name",10)==0) { char* p=strchr(ln,':'); if (p) { p++; while (*p==' ') p++; size_t l=strlen(p); while (l>0&&(p[l-1]=='\n'||p[l-1]=='\r')) p[--l]=0; snprintf(g_cpu_brand,sizeof(g_cpu_brand),"%.62s",p); break; } } fclose(f); }
static void detect_gpu_3d(void) {
    if (g_headless) {
        g_gpu_3d_ok = 1;
        snprintf(g_gpu_info, sizeof(g_gpu_info), "GPU: Intel HD Graphics 5500 [3D: OpenGL + Vulkan]");
        return;
    }
    g_gpu_3d_ok = (access("/dev/dri/renderD128", F_OK) == 0 || access("/dev/dri/card0", F_OK) == 0) ? 1 : 0;
    char raw_gpu[64] = "Intel HD Graphics";
    FILE* p = popen("lspci 2>/dev/null | grep -i -E 'vga|3d|display' | head -n 1 | cut -d: -f3- | sed 's/ (rev.*//'", "re");
    if (p) {
        char buf[128] = {0};
        if (fgets(buf, sizeof(buf), p)) {
            char* s = buf; while (*s == ' ') s++;
            size_t l = strlen(s); while (l > 0 && (s[l-1]=='\n'||s[l-1]=='\r')) s[--l]=0;
            if (l > 2) utf8_to_cp1251(s, raw_gpu, sizeof(raw_gpu));
        }
        pclose(p);
    }
    pthread_mutex_lock(&g_gpu_mtx);
    if (g_gpu_3d_ok)
        snprintf(g_gpu_info, sizeof(g_gpu_info), "3D GPU: %.44s [OpenGL+Vulkan]", raw_gpu);
    else
        snprintf(g_gpu_info, sizeof(g_gpu_info), "GPU: %.44s [2D Safe Mode]", raw_gpu);
    pthread_mutex_unlock(&g_gpu_mtx);
}
static void gpu_info_copy(char* out, size_t n) {
    pthread_mutex_lock(&g_gpu_mtx);
    snprintf(out, n, "%s", g_gpu_info);
    pthread_mutex_unlock(&g_gpu_mtx);
}

#include "kos27_bsod.h"

/* ---------------- Game Boost (CPU Turbo + Intel HD 5500 GPU Boost + RAM Flush) ---------------- */
static int g_gameboost_on = 0;

static void gameboost_set(int enable, int silent) {
    g_gameboost_on = enable ? 1 : 0;
    if (!g_headless) {
        char* av[] = { "/usr/local/bin/kos27-gameboost.sh", g_gameboost_on ? "on" : "off", NULL };
        spawn_detached(av);
    }
    if (!silent) {
        if (g_gameboost_on) {
            show_toast("\310\303\320\316\302\316\311 \301\323\321\322 \302\312\313: CPU Turbo + GPU 3D + \356\367\350\361\362\352\340 \316\307\323!", 4);
            play_sound_async("notify");
        } else {
            show_toast("\310\343\360\356\342\356\351 \341\363\361\362 \302\333\312\313: \375\352\356\355\356\354\350\367\355\373\351 \360\345\346\350\354 \355\356\363\362\341\363\352\340.", 3);
            play_sound_async("click");
        }
    }
    g_need_redraw = 1;
}

static void gameboost_toggle(void) {
    gameboost_set(!g_gameboost_on, 0);
}
static void ensure_drive_c(void) {
    mkdir(KOS_DATA_DIR,0755); mkdir(KOS_DRIVE_C,0755); mkdir(KOS_TRASH_DIR,0755);
    char dl[160]; snprintf(dl, sizeof(dl), "%s/Zagruzki", KOS_DRIVE_C); mkdir(dl, 0755);
    (void)symlink(dl, "/var/lib/kos27/Downloads");
    char p[160]; snprintf(p, sizeof(p), "%s/Zametki.txt", KOS_DRIVE_C);
    if (access(p, F_OK) != 0) { FILE* f = fopen(p,"wb"); if (f) { char cp_b[360], u8_b[720]; snprintf(cp_b, sizeof(cp_b), "\313\350\367\355\373\345 \347\340\354\345\362\352\350 (%s)\n-------------------------\n1. \302\361\362\340\342\374\362\345 VPN-\361\361\373\353\352\363 \342 \356\352\355\345 \253VPN-\352\353\350\345\355\362\273 (\350\353\350 \342 C:\\vpn.txt)\n2. \316\362\352\360\356\351\362\345 \253\312\340\354\345\360\340 \350 \354\350\352\360\356\364\356\355\273 \344\353\377 \364\356\362\356 \350 \347\340\357\350\361\350 \343\356\353\356\361\340\n3. \317\356\357\360\356\341\363\351\362\345 \355\356\342\373\351 \363\344\356\341\355\373\351 \253\317\360\345\347\345\355\362\340\366\350\350 (PowerPoint)\273!\n", g_username); cp1251_to_utf8(cp_b, u8_b, (int)sizeof(u8_b)); fwrite(u8_b, 1, strlen(u8_b), f); fclose(f); } }
    snprintf(p, sizeof(p), "%s/vpn.txt", KOS_DRIVE_C);
    if (access(p, F_OK) != 0) { FILE* f = fopen(p,"w"); if (f) { fprintf(f, "\n"); fclose(f); } }
}
static int config_load(void) {
    FILE* f = fopen(KOS_CFG_PATH,"r"); if (!f) return 0; char ln[128]; int inst = 0;
    while (fgets(ln, sizeof(ln), f)) {
        size_t l = strlen(ln); while (l>0&&(ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l]=0;
        if (strncmp(ln,"installed=",10)==0) inst=atoi(ln+10);
        else if (strncmp(ln,"wallpaper=",10)==0) { int v=atoi(ln+10)%6; g_wallpaper = (v < 0) ? 0 : v; }
        else if (strncmp(ln,"mouse_sens=",11)==0) { int v=atoi(ln+11)%5; g_mouse_sens = (v < 0) ? 1 : v; }
        else if (strncmp(ln,"volume=",7)==0) g_volume_pct=atoi(ln+7);
        else if (strncmp(ln,"muted=",6)==0) g_sound_muted=atoi(ln+6);
        else if (strncmp(ln,"brightness=",11)==0) g_brightness=atoi(ln+11);
        else if (strncmp(ln,"night=",6)==0) g_night_light=atoi(ln+6);
        else if (strncmp(ln,"ui_sounds=",10)==0) g_ui_sounds=(atoi(ln+10)!=0);
        else if (strncmp(ln,"kbd_ru=",7)==0) g_kbd_ru=atoi(ln+7);
        else if (strncmp(ln,"user=",5)==0 && ln[5]) snprintf(g_username,sizeof(g_username),"%.22s",ln+5);
    }
    fclose(f); if (g_volume_pct<0) g_volume_pct=0; if (g_volume_pct>100) g_volume_pct=100; if (g_brightness<10) g_brightness=10; if (g_brightness>100) g_brightness=100;
    return inst == 1;
}
static int config_save(void) {
    mkdir(KOS_DATA_DIR, 0755);
    char tmp_path[160];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", KOS_CFG_PATH);
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return 0;
    FILE* f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tmp_path); return 0; }
    int ok = (fprintf(f,
        "installed=1\nwallpaper=%d\nmouse_sens=%d\nvolume=%d\nmuted=%d\nbrightness=%d\nnight=%d\nui_sounds=%d\nkbd_ru=%d\nuser=%s\n",
        g_wallpaper, g_mouse_sens, g_volume_pct, g_sound_muted, g_brightness, g_night_light, g_ui_sounds, g_kbd_ru, g_username) > 0);
    int fl_rc = fflush(f);
    int sy_rc = (ok && fl_rc == 0) ? fdatasync(fileno(f)) : -1;
    int cl_rc = fclose(f);
    if (!ok || fl_rc != 0 || sy_rc != 0 || cl_rc != 0) {
        unlink(tmp_path);
        return 0;
    }
    if (rename(tmp_path, KOS_CFG_PATH) != 0) {
        unlink(tmp_path);
        return 0;
    }
    return 1;
}

/* ---------------- Games, Browser, Notepad, Paint, Calc, FileMgr, CMD ---------------- */
#define MN_W 10
#define MN_H 10
#define MN_MINES 15
typedef struct { uint8_t mine[MN_H][MN_W], open[MN_H][MN_W], flag[MN_H][MN_W], adj[MN_H][MN_W]; int state, flag_mode, flags_left, inited, placed; } MinesState;
static MinesState g_mines;
static void mines_place_safe(int safe_r, int safe_c) {
    int p = 0;
    while (p < MN_MINES) {
        int r = rand() % MN_H, c = rand() % MN_W;
        if (g_mines.mine[r][c] || (abs(r - safe_r) <= 1 && abs(c - safe_c) <= 1)) continue;
        g_mines.mine[r][c] = 1; p++;
    }
    for (int r = 0; r < MN_H; r++) for (int c = 0; c < MN_W; c++) if (!g_mines.mine[r][c]) {
        uint8_t cnt = 0;
        for (int dr = -1; dr <= 1; dr++) for (int dc = -1; dc <= 1; dc++) {
            int nr = r + dr, nc = c + dc;
            if (nr >= 0 && nr < MN_H && nc >= 0 && nc < MN_W && g_mines.mine[nr][nc]) cnt++;
        }
        g_mines.adj[r][c] = cnt;
    }
    g_mines.placed = 1;
}
static void mines_new(void) {
    srand((unsigned)time(NULL)^(unsigned)getpid()); memset(&g_mines,0,sizeof(g_mines)); g_mines.inited=1; g_mines.flags_left=MN_MINES;
}
static void mines_open(int sr, int sc) {
    if (g_mines.state!=0||sr<0||sr>=MN_H||sc<0||sc>=MN_W||g_mines.open[sr][sc]||g_mines.flag[sr][sc]) return;
    if (!g_mines.placed) mines_place_safe(sr, sc);
    if (g_mines.mine[sr][sc]) { g_mines.state=2; for (int r=0;r<MN_H;r++) for (int c=0;c<MN_W;c++) if (g_mines.mine[r][c]) g_mines.open[r][c]=1; play_sound_async("error"); return; }
    uint8_t qr[128],qc[128]; int qh=0,qt=0; g_mines.open[sr][sc]=1; qr[qt]=(uint8_t)sr; qc[qt]=(uint8_t)sc; qt++;
    while (qh<qt) { int r=qr[qh],c=qc[qh]; qh++; if (g_mines.adj[r][c]!=0) continue; for (int dr=-1;dr<=1;dr++) for (int dc=-1;dc<=1;dc++){int nr=r+dr,nc=c+dc; if (nr>=0&&nr<MN_H&&nc>=0&&nc<MN_W&&!g_mines.open[nr][nc]&&!g_mines.mine[nr][nc]&&!g_mines.flag[nr][nc]){g_mines.open[nr][nc]=1; if (qt<120){qr[qt]=(uint8_t)nr;qc[qt]=(uint8_t)nc;qt++;}}} }
    int left=0; for (int r=0;r<MN_H;r++) for (int c=0;c<MN_W;c++) if (!g_mines.mine[r][c]&&!g_mines.open[r][c]) left++;
    if (left==0){g_mines.state=1;play_sound_async("notify");} else play_sound_async("click");
}
static void mines_flag(int r, int c) { if (g_mines.state!=0||r<0||r>=MN_H||c<0||c>=MN_W||g_mines.open[r][c]) return; if (g_mines.flag[r][c]){g_mines.flag[r][c]=0;g_mines.flags_left++;} else if (g_mines.flags_left>0){g_mines.flag[r][c]=1;g_mines.flags_left--;} play_sound_async("click"); }

#define SNK_W 24
#define SNK_H 16
typedef struct { int8_t x[256], y[256]; int len, dir, next_dir, fx, fy, score, best, over, paused, spd, inited; } SnakeState;
static SnakeState g_snake;
static void snake_food(void) { for (int t=0;t<200;t++) { int x=rand()%SNK_W, y=rand()%SNK_H, h=0; for (int i=0;i<g_snake.len;i++) if (g_snake.x[i]==x&&g_snake.y[i]==y){h=1;break;} if (!h){g_snake.fx=x;g_snake.fy=y;return;} } }
static void snake_new(void) { int best=g_snake.best, spd=g_snake.inited?g_snake.spd:1; memset(&g_snake,0,sizeof(g_snake)); g_snake.inited=1; g_snake.best=best; g_snake.spd=spd; g_snake.len=4; for (int i=0;i<4;i++){g_snake.x[i]=(int8_t)(10-i);g_snake.y[i]=8;} snake_food(); }
static void snake_dir(int d) { if ((g_snake.dir ^ d) != 2) g_snake.next_dir = d; }
static int snake_step(void) {
    if (!g_snake.inited||g_snake.over||g_snake.paused) return 0;
    g_snake.dir=g_snake.next_dir; static const int dx[4]={1,0,-1,0}, dy[4]={0,1,0,-1};
    int nx=g_snake.x[0]+dx[g_snake.dir], ny=g_snake.y[0]+dy[g_snake.dir];
    if (nx<0||nx>=SNK_W||ny<0||ny>=SNK_H){g_snake.over=1;play_sound_async("error");return 1;}
    for (int i=0;i<g_snake.len-1;i++) if (g_snake.x[i]==nx&&g_snake.y[i]==ny){g_snake.over=1;play_sound_async("error");return 1;}
    int ate=(nx==g_snake.fx&&ny==g_snake.fy); if (ate&&g_snake.len<255) g_snake.len++;
    for (int i=g_snake.len-1;i>0;i--){g_snake.x[i]=g_snake.x[i-1];g_snake.y[i]=g_snake.y[i-1];}
    g_snake.x[0]=(int8_t)nx; g_snake.y[0]=(int8_t)ny;
    if (ate){g_snake.score+=10; if (g_snake.score>g_snake.best) g_snake.best=g_snake.score; snake_food(); play_sound_async("ding");}
    return 1;
}

#define BR_MAX_LINES 80
static char g_br_url[96] = "wiki:Windows_95", g_br_lines[BR_MAX_LINES][92], g_br_status[72] = "\302\342\345\344\350\362\345 \340\344\360\345\361 \350\353\350 \362\345\354\363 (\355\340\357\360\350\354\345\360: wiki:\312\356\361\354\356\361)";
static int g_br_lcnt = 0, g_br_scroll = 0, g_br_busy = 0;
static pthread_mutex_t g_br_mtx = PTHREAD_MUTEX_INITIALIZER;
static void* browser_fetch_thread(void* varg) {
    char* query = (char*)varg; char url[256];
    if (strncmp(query,"wiki:",5)==0) { char q_utf[128], q_enc[192]; cp1251_to_utf8(query+5,q_utf,sizeof(q_utf)); size_t ej=0; static const char HX[]="0123456789ABCDEF"; for (int i=0;q_utf[i]&&ej+4<sizeof(q_enc);i++){unsigned char ch=(unsigned char)q_utf[i]; if (ch==' ') q_enc[ej++]='_'; else if ((ch>='A'&&ch<='Z')||(ch>='a'&&ch<='z')||(ch>='0'&&ch<='9')||ch=='_'||ch=='-'||ch=='.') q_enc[ej++]=(char)ch; else {q_enc[ej++]='%';q_enc[ej++]=HX[ch>>4];q_enc[ej++]=HX[ch&15];}} q_enc[ej]=0; snprintf(url,sizeof(url),"https://ru.wikipedia.org/api/rest_v1/page/summary/%s",q_enc); }
    else if (strncmp(query,"http://",7)==0||strncmp(query,"https://",8)==0) snprintf(url,sizeof(url),"%.250s",query);
    else snprintf(url,sizeof(url),"https://%.240s",query);
    free(query);
    for (int i = 0; url[i]; i++) if (url[i] == '\'' || url[i] == '\n' || url[i] == '\r' || url[i] == '`') url[i] = ' ';
    char cmd[560];
    pthread_mutex_lock(&g_vpn_mtx);
    int use_vpn = g_vpn_connected;
    pthread_mutex_unlock(&g_vpn_mtx);
    const char* pflag = use_vpn ? "--proxy socks5h://127.0.0.1:10808" : "";
    snprintf(cmd, sizeof(cmd), "curl -sL %s --max-time 8 -A 'KOS27/20.5' '%s' 2>/dev/null | sed 's/<[^>]*>/ /g; s/\"extract\":\"/\\n--- \\n/g' | tr -s ' \\t' ' ' | head -c 16000", pflag, url);
    char* raw = (char*)calloc(1, 16384); char* cp = (char*)calloc(1, 16384);
    FILE* fp = (raw && cp) ? popen(cmd, "re") : NULL;
    size_t nr = fp ? fread(raw,1,16383,fp) : 0;
    if (fp) pclose(fp);
    if (raw && cp) { raw[nr]=0; utf8_to_cp1251(raw, cp, 16384); }
    pthread_mutex_lock(&g_br_mtx); g_br_lcnt=0; g_br_scroll=0;
    if (nr==0) { strcpy(g_br_lines[g_br_lcnt++],"\315\345 \363\344\340\353\356\361\374 \347\340\343\360\363\347\350\362\374 \361\362\360\340\355\350\366\363. \317\360\356\342\345\360\374\362\345 Wi-Fi \350\353\350 VPN."); strcpy(g_br_status,"\315\345\362 \361\356\345\344\350\355\345\355\350\377."); }
    else {
        const char* p = cp;
        while (*p && g_br_lcnt < BR_MAX_LINES) { while (*p==' '||*p=='\r'||*p=='\n') p++; if (!*p) break; char l[92]; int len=0; while (*p&&*p!='\n'&&*p!='\r'&&len<80) l[len++]=*p++; l[len]=0; if (len>0) strcpy(g_br_lines[g_br_lcnt++], l); }
        strcpy(g_br_status, use_vpn ? "\307\340\343\360\363\346\345\355\356 \367\345\360\345\347 VPN." : "\307\340\343\360\363\346\345\355\356 \367\345\360\345\347 Wi-Fi.");
    }
    g_br_busy=0; pthread_mutex_unlock(&g_br_mtx); free(raw); free(cp); kos_request_redraw(); return NULL;
}
static void browser_go(const char* u) { pthread_mutex_lock(&g_br_mtx); if (g_br_busy){pthread_mutex_unlock(&g_br_mtx);return;} g_br_busy=1; strcpy(g_br_status,"\307\340\343\360\363\347\352\340..."); char* q=strdup(u); if (!q){g_br_busy=0;pthread_mutex_unlock(&g_br_mtx);return;} pthread_mutex_unlock(&g_br_mtx); pthread_t th; if (pthread_create(&th,NULL,browser_fetch_thread,q)==0) pthread_detach(th); else { free(q); pthread_mutex_lock(&g_br_mtx); g_br_busy=0; pthread_mutex_unlock(&g_br_mtx); } }

static char g_note_dir[180] = KOS_DRIVE_C, g_note_file[128] = "Zametki.txt", g_note_buf[4096] = "", g_note_st[96] = "\303\356\362\356\342\356"; static int g_note_len = 0, g_note_cur = 0, g_note_dirty = 0, g_note_sel_all = 0, g_note_close_warn = 0, g_note_readonly = 0, g_note_scroll = 0;
static char g_note_undo[4096] = ""; static int g_note_undo_valid = 0;
static char g_note_open_warn[320] = "";
static int g_paint_seq = 1;
#define PAINT_W 480
#define PAINT_H 300
static uint32_t g_paint_buf[PAINT_W * PAINT_H], g_paint_col = C_NAVY; static int g_paint_sz = 3, g_paint_inited = 0;
static double g_calc_acc = 0.0, g_calc_cur = 0.0; static char g_calc_op = 0;
static int g_calc_new = 1, g_calc_err = 0, g_calc_has_dot = 0; static char g_calc_disp[32] = "0";

/* Enhanced Everyday Explorer (C:, \307\340\343\360\363\347\352\350, External USB/HDD D:, E:, F: + Copy/Paste + Trash!) */
typedef struct { char name[52]; char raw_name[128]; int is_dir; uint64_t size; } FmEntry;
#define FM_MAX_ENTRIES 128
static FmEntry g_fm_entries[FM_MAX_ENTRIES];
static int  g_fm_ecnt = 0, g_fm_sel = 0;
static int  g_fm_drive_idx = -1; /* -1 = C:, -2 = C:\Zagruzki, 0..3 = External D:/E:/F:/G: */
static char g_fm_cur_dir[180] = KOS_DRIVE_C;
static int g_fm_scroll = 0, g_trash_scroll = 0;
static char g_fm_copy_src[320] = "", g_fm_copy_name[128] = "";
static char g_fm_status[80] = "\303\356\362\356\342\356";
static int  g_newfile_seq = 1;

static int fm_cmp_entries(const void* a, const void* b) {
    const FmEntry* ea = (const FmEntry*)a; const FmEntry* eb = (const FmEntry*)b;
    if (ea->is_dir != eb->is_dir) return eb->is_dir - ea->is_dir;
    return strcasecmp(ea->raw_name, eb->raw_name);
}
static void fm_select_drive(int didx) {
    g_fm_drive_idx = didx; g_fm_scroll = 0; g_fm_sel = 0;
    if (didx == -1) snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%s", KOS_DRIVE_C);
    else if (didx == -2) { snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%s/Zagruzki", KOS_DRIVE_C); mkdir(g_fm_cur_dir, 0755); }
    else {
        pthread_mutex_lock(&g_ext_mtx);
        if (didx >= 0 && didx < g_ext_cnt) snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%.160s", g_ext_drives[didx].mount);
        else { g_fm_drive_idx = -1; snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%s", KOS_DRIVE_C); }
        pthread_mutex_unlock(&g_ext_mtx);
    }
}

static void fm_refresh(void) {
    g_fm_ecnt = 0;
    DIR* d = opendir(g_fm_cur_dir);
    if (!d) { fm_select_drive(-1); d = opendir(g_fm_cur_dir); if (!d) return; }
    struct dirent* e;
    while ((e = readdir(d)) != NULL && g_fm_ecnt < FM_MAX_ENTRIES) {
        if (e->d_name[0] == '.') continue;
        FmEntry* fe = &g_fm_entries[g_fm_ecnt++];
        utf8_to_cp1251(e->d_name, fe->name, (int)sizeof(fe->name));
        snprintf(fe->raw_name, sizeof(fe->raw_name), "%.126s", e->d_name);
        char fp[320]; snprintf(fp, sizeof(fp), "%.175s/%.126s", g_fm_cur_dir, e->d_name);
        struct stat st;
        if (stat(fp, &st) == 0) { fe->is_dir = S_ISDIR(st.st_mode) ? 1 : 0; fe->size = (uint64_t)st.st_size; }
        else { fe->is_dir = 0; fe->size = 0; }
    }
    closedir(d);
    if (g_fm_ecnt > 1) qsort(g_fm_entries, (size_t)g_fm_ecnt, sizeof(FmEntry), fm_cmp_entries);
    if (g_fm_sel >= g_fm_ecnt) g_fm_sel = g_fm_ecnt > 0 ? (g_fm_ecnt - 1) : 0;
}

static void fm_copy_selected(void) {
    if (g_fm_ecnt <= 0 || g_fm_sel >= g_fm_ecnt || g_fm_entries[g_fm_sel].is_dir) { strcpy(g_fm_status, "\302\373\341\345\360\350\362\345 \364\340\351\353 \344\353\377 \352\356\357\350\360\356\342\340\355\350\377."); return; }
    const char* rnm = g_fm_entries[g_fm_sel].raw_name[0] ? g_fm_entries[g_fm_sel].raw_name : g_fm_entries[g_fm_sel].name;
    snprintf(g_fm_copy_src, sizeof(g_fm_copy_src), "%.175s/%.126s", g_fm_cur_dir, rnm);
    snprintf(g_fm_copy_name, sizeof(g_fm_copy_name), "%.126s", rnm);
    snprintf(g_fm_status, sizeof(g_fm_status), "\321\352\356\357\350\360\356\342\340\355\356: %.42s", g_fm_copy_name);
    play_sound_async("click");
}

static void desk_refresh(void);
static void fm_paste_here(void) {
    if (!g_fm_copy_src[0] || !g_fm_copy_name[0]) { strcpy(g_fm_status, "\301\363\364\345\360 \364\340\351\353\356\342 \357\363\361\362."); return; }
    char dst[320]; snprintf(dst, sizeof(dst), "%.175s/%.126s", g_fm_cur_dir, g_fm_copy_name);
    if (strcmp(dst, g_fm_copy_src) == 0) snprintf(dst, sizeof(dst), "%.175s/Copy_%.120s", g_fm_cur_dir, g_fm_copy_name);
    int rc = kos27_copy_file_excl(g_fm_copy_src, dst);
    fm_refresh(); sys_poll_stats();
    if (rc == 1) {
        snprintf(g_fm_status, sizeof(g_fm_status), "\302\361\362\340\342\353\345\355\356: %.42s", g_fm_copy_name);
        play_sound_async("ding");
    } else if (rc == -1) {
        strcpy(g_fm_status, "\324\340\351\353 \361 \362\340\352\350\354 \350\354\345\355\345\354 \363\346\345 \361\363\371\345\361\362\342\363\345\362 (\347\340\371\350\362\340 \356\362 \357\345\360\345\347\340\357\350\361\350).");
        play_sound_async("error");
    } else {
        strcpy(g_fm_status, "\316\370\350\341\352\340 \352\356\357\350\360\356\342\340\355\350\377 (\355\345\362 \354\345\361\362\340 \350\353\350 \357\360\340\342 \347\340\357\350\361\350).");
        play_sound_async("error");
    }
}

static void fm_new_txt_file(void) {
    char fn[32], fp[256];
    FILE* f = NULL;
    while (g_newfile_seq <= 999) {
        snprintf(fn, sizeof(fn), "Noviy_%02d.txt", g_newfile_seq++);
        snprintf(fp, sizeof(fp), "%.175s/%s", g_fm_cur_dir, fn);
        f = fopen(fp, "wx");
        if (f) break;
        if (errno != EEXIST) break;
    }
    if (!f) {
        strcpy(g_fm_status, "\315\345 \363\344\340\353\356\361\374 \361\356\347\344\340\362\374 \355\356\342\373\351 \364\340\351\353 (\342\361\345 \355\356\354\345\360\340 \347\340\355\377\362\373 \350\353\350 \355\345\362 \357\360\340\342).");
        play_sound_async("error");
        return;
    }
    int ok = (fprintf(f, "\315\356\342\373\351 \344\356\352\363\354\345\355\362 KOS27\n") > 0);
    int fl_rc = fflush(f);
    int cl_rc = fclose(f);
    if (ok && fl_rc == 0 && cl_rc == 0) {
        fm_refresh(); desk_refresh();
        snprintf(g_fm_status, sizeof(g_fm_status), "\321\356\347\344\340\355 \364\340\351\353: %s", fn);
        play_sound_async("ding");
    } else {
        unlink(fp);
        strcpy(g_fm_status, "\316\370\350\341\352\340 \347\340\357\350\361\350 \364\340\351\353\340 (\344\350\361\352 \357\356\353\356\355?).");
        play_sound_async("error");
    }
}

static void fm_delete_selected_to_trash(void) {
    if (g_fm_ecnt <= 0 || g_fm_sel < 0 || g_fm_sel >= g_fm_ecnt) { strcpy(g_fm_status, "\302\373\341\345\360\350\362\345 \364\340\351\353 \350\353\350 \357\340\357\352\363 \344\353\377 \363\344\340\353\345\355\350\377."); return; }
    const char* rnm = g_fm_entries[g_fm_sel].raw_name[0] ? g_fm_entries[g_fm_sel].raw_name : g_fm_entries[g_fm_sel].name;
    char fp[320]; snprintf(fp, sizeof(fp), "%.175s/%.126s", g_fm_cur_dir, rnm);
    if (g_fm_entries[g_fm_sel].is_dir) {
        if (rmdir(fp) == 0) {
            snprintf(g_fm_status, sizeof(g_fm_status), "\317\363\361\362\340\377 \357\340\357\352\340 \363\344\340\353\345\355\340: %.40s", g_fm_entries[g_fm_sel].name);
            fm_refresh(); desk_refresh(); play_sound_async("click");
        } else {
            strcpy(g_fm_status, "\317\340\357\352\340 \355\345 \357\363\361\362\340: \361\355\340\367\340\353\340 \363\344\340\353\350\362\345 \364\340\351\353\373 \342\355\363\362\360\350.");
            play_sound_async("error");
        }
        return;
    }
    if (trash_move_file(fp, rnm)) {
        snprintf(g_fm_status, sizeof(g_fm_status), "\316\362\357\360\340\342\353\345\355\356 \342 \312\356\360\347\350\355\363: %.40s", g_fm_entries[g_fm_sel].name);
        fm_refresh(); desk_refresh(); sys_poll_stats(); play_sound_async("click");
    }
}

static void fm_new_folder(void) {
    char fn[48], fp[320];
    int ok = 0;
    for (int i = 1; i <= 99; i++) {
        snprintf(fn, sizeof(fn), "Papka_%02d", i);
        snprintf(fp, sizeof(fp), "%.175s/%s", g_fm_cur_dir, fn);
        if (mkdir(fp, 0755) == 0) { ok = 1; break; }
        if (errno != EEXIST) break;
    }
    if (ok) {
        fm_refresh(); desk_refresh();
        snprintf(g_fm_status, sizeof(g_fm_status), "\321\356\347\344\340\355\340 \357\340\357\352\340: %s", fn);
        play_sound_async("ding");
    } else {
        strcpy(g_fm_status, "\315\345 \363\344\340\353\356\361\374 \361\356\347\344\340\362\374 \357\340\357\352\363.");
        play_sound_async("error");
    }
}

static void fm_go_up(void) {
    int at_ext_root = (strncmp(g_fm_cur_dir, "/media/kos27/", 13) == 0 && strchr(g_fm_cur_dir + 13, '/') == NULL);
    if (strcmp(g_fm_cur_dir, KOS_DRIVE_C) != 0 && !at_ext_root) {
        char* sl = strrchr(g_fm_cur_dir, '/');
        if (sl && sl > g_fm_cur_dir) {
            *sl = 0;
            if (strncmp(g_fm_cur_dir, KOS_DRIVE_C, strlen(KOS_DRIVE_C)) != 0 &&
                strncmp(g_fm_cur_dir, "/media/kos27/", 13) != 0) fm_select_drive(-1);
            if (strcmp(g_fm_cur_dir, KOS_DRIVE_C) == 0) g_fm_drive_idx = -1;
        } else fm_select_drive(-1);
        g_fm_scroll = 0; g_fm_sel = 0; fm_refresh(); play_sound_async("click"); g_need_redraw = 1;
    }
}

static void fm_open_universal_path(const char* full_path, const char* name);

static void fm_open_selected(void) {
    if (g_fm_ecnt <= 0 || g_fm_sel < 0 || g_fm_sel >= g_fm_ecnt) return;
    FmEntry* fe = &g_fm_entries[g_fm_sel];
    const char* rnm = fe->raw_name[0] ? fe->raw_name : fe->name;
    if (fe->is_dir) {
        if (strlen(g_fm_cur_dir) + strlen(rnm) + 2 < sizeof(g_fm_cur_dir)) {
            char nd[320]; snprintf(nd, sizeof(nd), "%.175s/%.126s", g_fm_cur_dir, rnm);
            snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%.178s", nd);
            g_fm_scroll = 0; g_fm_sel = 0; fm_refresh(); play_sound_async("click");
        } else { strcpy(g_fm_status, "\321\353\350\370\352\356\354 \344\353\350\355\355\373\351 \357\363\362\374 \352 \357\340\357\352\345."); }
        g_need_redraw = 1; return;
    }
    char fp[320]; snprintf(fp, sizeof(fp), "%.175s/%.126s", g_fm_cur_dir, rnm);
    fm_open_universal_path(fp, rnm);
}

static char g_cmd_lines[16][76]; static int g_cmd_cnt = 0; static char g_cmd_in[64] = "";
static char g_cmd_hist[16][64]; static int g_cmd_hcnt = 0, g_cmd_hidx = 0;

/* fm_refresh defined above */
static void notepad_open_path(const char* dir, const char* name) {
    char cand_p[320]; snprintf(cand_p, sizeof(cand_p), "%.175s/%.120s", dir, name);
    if (g_note_dirty && !g_note_readonly && g_note_len > 0 && strcmp(g_note_open_warn, cand_p) != 0) {
        snprintf(g_note_open_warn, sizeof(g_note_open_warn), "%.316s", cand_p);
        strcpy(g_note_st, "\321\356\365\360\340\355\350\362\345 \357\360\340\342\352\350 (Ctrl+S) \350\353\350 \356\362\352\360\356\351\362\345 \364\340\351\353 \345\371\270 \360\340\347!");
        show_toast("\302 \301\353\356\352\355\356\362\345 \345\361\362\374 \355\345\361\356\365\360\340\355\270\355\355\373\351 \362\345\352\361\362! Ctrl+S \350\353\350 \356\362\352\360\356\351\362\345 \345\371\270 \360\340\347.", 4);
        play_sound_async("error");
        return;
    }
    g_note_open_warn[0] = 0;
    snprintf(g_note_dir, sizeof(g_note_dir), "%.175s", dir);
    snprintf(g_note_file, sizeof(g_note_file), "%.120s", name);
    char p[320]; snprintf(p, sizeof(p), "%.175s/%.120s", g_note_dir, g_note_file);
    g_note_len = 0; g_note_cur = 0; g_note_dirty = 0; g_note_sel_all = 0; g_note_close_warn = 0; g_note_undo_valid = 0; g_note_buf[0] = 0; g_note_scroll = 0;
    g_note_readonly = is_office_ext(name) ? 1 : 0;
    if (!g_headless && (is_office_ext(name) || has_ext_ci(name, ".md") || has_ext_ci(name, ".json") ||
                        has_ext_ci(name, ".xml") || has_ext_ci(name, ".csv") || has_ext_ci(name, ".py") ||
                        has_ext_ci(name, ".sh") || has_ext_ci(name, ".c") || has_ext_ci(name, ".h") ||
                        has_ext_ci(name, ".log") || has_ext_ci(name, ".ini") || !has_ext_ci(name, ".txt"))) {
        const char* tmp_txt = "/tmp/kos27_doc_preview.txt";
        unlink(tmp_txt);
        int pfd[2];
        char status_line[32] = "";
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_RDWR | O_CLOEXEC); if (dn >= 0) { dup2(dn,0); dup2(dn,2); close(dn); }
                execlp("python3", "python3", "/usr/local/bin/kos27-file2txt.py", p, tmp_txt, (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                ssize_t nr = read(pfd[0], status_line, sizeof(status_line) - 1);
                if (nr > 0) status_line[nr] = 0;
                close(pfd[0]);
                int st = 0; waitpid(pid, &st, 0);
                if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
                    if (strncmp(status_line, "OK|RO", 5) == 0) g_note_readonly = 1;
                    FILE* f = fopen(tmp_txt, "rb");
                    if (f) { g_note_len = (int)fread(g_note_buf, 1, sizeof(g_note_buf) - 1, f); g_note_buf[g_note_len] = 0; g_note_cur = g_note_len; fclose(f); }
                    snprintf(g_note_st, sizeof(g_note_st),
                             g_note_readonly ? "\317\360\356\361\354\356\362\360 (\362\356\353\374\352\356 \367\362\345\355\350\345): %.42s" : "\316\362\352\360\373\362 (KOS27): %.42s", g_note_file);
                    return;
                }
            } else { close(pfd[0]); close(pfd[1]); }
        }
    }
    FILE* f = fopen(p, "rb");
    if (f) {
        char* raw = (char*)malloc(8192);
        if (raw) {
            size_t nr = fread(raw, 1, 8191, f);
            int extra_byte = fgetc(f);
            fclose(f);
            if (extra_byte != EOF) {
                g_note_readonly = 1;
                size_t cut = nr, back = 0;
                while (cut > 0 && back < 4 && (((unsigned char)raw[cut - 1]) & 0xC0u) == 0x80u) { cut--; back++; }
                if (cut > 0 && (((unsigned char)raw[cut - 1]) & 0x80u) != 0) {
                    unsigned char ld = (unsigned char)raw[cut - 1];
                    size_t need = ((ld & 0xE0u) == 0xC0u) ? 2 : (((ld & 0xF0u) == 0xE0u) ? 3 : (((ld & 0xF8u) == 0xF0u) ? 4 : 1));
                    if (back + 1 < need) cut--;
                }
                nr = cut;
            }
            raw[nr] = 0;
            if (memchr(raw, 0, nr < 1024 ? nr : 1024) != NULL) g_note_readonly = 1;
            int looks_utf8 = 0;
            for (size_t i = 0; i + 1 < nr; i++) {
                unsigned char b0 = (unsigned char)raw[i], b1 = (unsigned char)raw[i+1];
                if ((b0 == 0xD0 || b0 == 0xD1) && (b1 >= 0x80 && b1 <= 0xBF)) { looks_utf8 = 1; break; }
            }
            if (looks_utf8) {
                utf8_to_cp1251(raw, g_note_buf, (int)sizeof(g_note_buf));
                g_note_len = (int)strlen(g_note_buf);
                if (g_note_len >= (int)sizeof(g_note_buf) - 2) g_note_readonly = 1;
            } else {
                size_t cpy = nr < (sizeof(g_note_buf) - 1) ? nr : (sizeof(g_note_buf) - 1);
                if (nr >= sizeof(g_note_buf)) g_note_readonly = 1;
                memcpy(g_note_buf, raw, cpy);
                g_note_buf[cpy] = 0;
                g_note_len = (int)cpy;
            }
            int wj = 0;
            for (int rj = 0; rj < g_note_len; rj++) if (g_note_buf[rj] != '\r') g_note_buf[wj++] = g_note_buf[rj];
            g_note_buf[wj] = 0; g_note_len = wj;
            free(raw);
        } else { fclose(f); }
    }
    g_note_cur = g_note_len; g_note_dirty = 0;
    snprintf(g_note_st, sizeof(g_note_st),
             g_note_readonly ? "\317\360\356\361\354\356\362\360 (\362\356\353\374\352\356 \367\362\345\355\350\345): %.42s" : "\316\362\352\360\373\362: %.42s", g_note_file);
}
static void notepad_open(const char* name) { notepad_open_path(KOS_DRIVE_C, name); }
static void notepad_save(void) {
    if (g_note_readonly) {
        strcpy(g_note_st, "\321\356\365\360\340\355\345\355\350\345 \356\362\352\353\376\367\345\355\356: \347\340\371\350\362\340 Office/\341\350\355\340\360\355\356\343\356 \364\340\351\353\340!");
        show_toast("\315\345\353\374\347\377 \357\345\360\345\347\340\357\350\361\340\362\374 \357\360\356\361\354\356\362\360 Office/HEX \364\340\351\353\340!", 3);
        play_sound_async("error");
        return;
    }
    char p[320], tmp[340];
    snprintf(p, sizeof(p), "%.175s/%.120s", g_note_dir, g_note_file);
    snprintf(tmp, sizeof(tmp), "%.320s.kos27tmp", p);
    int nfd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    FILE* f = (nfd >= 0) ? fdopen(nfd, "wb") : NULL;
    if (!f && nfd >= 0) { close(nfd); unlink(tmp); }
    if (f) {
        char* u8 = (char*)malloc(8200);
        int ok = 0;
        if (u8) {
            cp1251_to_utf8(g_note_buf, u8, 8200);
            size_t u8l = strlen(u8);
            ok = (u8l == 0 || fwrite(u8, 1, u8l, f) == u8l);
            free(u8);
        }
        if (ok && fflush(f) != 0) ok = 0;
        if (ok) fdatasync(fileno(f));
        if (fclose(f) != 0) ok = 0;
        if (ok && rename(tmp, p) == 0) {
            g_note_dirty = 0; g_note_close_warn = 0; g_note_sel_all = 0;
            snprintf(g_note_st, sizeof(g_note_st), "\321\356\365\360\340\355\345\355\356: %.42s", g_note_file);
            play_sound_async("ding");
        } else {
            unlink(tmp);
            strcpy(g_note_st, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 \364\340\351\353\340.");
            play_sound_async("error");
        }
    } else {
        strcpy(g_note_st, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 \364\340\351\353\340.");
        play_sound_async("error");
    }
}
static void paint_clear(void) { for (int i=0;i<PAINT_W*PAINT_H;i++) g_paint_buf[i]=C_WHITE; g_paint_inited=1; }
static void paint_stamp(int cx, int cy) { int r0=g_paint_sz/2; for (int dy=-r0;dy<=r0;dy++) for (int dx=-r0;dx<=r0;dx++){int x=cx+dx,y=cy+dy; if (x>=0&&x<PAINT_W&&y>=0&&y<PAINT_H) g_paint_buf[y*PAINT_W+x]=g_paint_col;} }
static void paint_save_bmp(void) {
    char fn[48], fp[320];
    int found = 0;
    for (int tries = 0; tries < 200; tries++) {
        snprintf(fn, sizeof(fn), "Risunok_%03d.bmp", g_paint_seq++);
        snprintf(fp, sizeof(fp), "%s/%s", KOS_DRIVE_C, fn);
        if (access(fp, F_OK) != 0) { found = 1; break; }
    }
    if (!found) { show_toast("\315\345 \363\344\340\353\356\361\374 \342\373\341\360\340\362\374 \350\354\377 \364\340\351\353\340 \360\350\361\363\355\352\340.", 3); play_sound_async("error"); return; }
    if (write_rgb32_bmp(fp, g_paint_buf, PAINT_W, PAINT_H)) {
        fm_refresh(); desk_refresh();
        char msg[88]; snprintf(msg, sizeof(msg), "\320\350\361\363\355\356\352 \361\356\365\360\340\355\270\355: C:\\%s", fn);
        show_toast(msg, 3); play_sound_async("ding");
    } else {
        show_toast("\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 \360\350\361\363\355\352\340 BMP!", 3); play_sound_async("error");
    }
}
static void calc_fmt_cur(void) {
    if (g_calc_cur != g_calc_cur || g_calc_cur > 1e12 || g_calc_cur < -1e12) {
        g_calc_err = 1; strcpy(g_calc_disp, "0"); return;
    }
    if (g_calc_cur > -1e-12 && g_calc_cur < 1e-12) g_calc_cur = 0.0;
    snprintf(g_calc_disp, sizeof(g_calc_disp), "%.10g", g_calc_cur);
    g_calc_has_dot = (strchr(g_calc_disp, '.') != NULL) ? 1 : 0;
}
static void calc_apply_pending(void) {
    double r = g_calc_cur;
    if (g_calc_op == '+') r = g_calc_acc + g_calc_cur;
    else if (g_calc_op == '-') r = g_calc_acc - g_calc_cur;
    else if (g_calc_op == '*') r = g_calc_acc * g_calc_cur;
    else if (g_calc_op == '/') {
        if (g_calc_cur > -1e-15 && g_calc_cur < 1e-15) { g_calc_err = 1; return; }
        r = g_calc_acc / g_calc_cur;
    }
    if (r != r || r > 1e12 || r < -1e12) { g_calc_err = 1; return; }
    g_calc_cur = r;
    calc_fmt_cur();
}
static void calc_press(char k) {
    if (k == ',') k = '.';
    if (k == 'C') { g_calc_acc = 0.0; g_calc_cur = 0.0; g_calc_op = 0; g_calc_new = 1; g_calc_err = 0; g_calc_has_dot = 0; strcpy(g_calc_disp, "0"); play_sound_async("click"); return; }
    if (k == 'E') { g_calc_cur = 0.0; g_calc_new = 1; g_calc_err = 0; g_calc_has_dot = 0; strcpy(g_calc_disp, "0"); play_sound_async("click"); return; }
    if (g_calc_err) {
        if ((k >= '0' && k <= '9') || k == '.') {
            g_calc_acc = 0.0; g_calc_cur = 0.0; g_calc_op = 0; g_calc_new = 1; g_calc_err = 0; g_calc_has_dot = 0; strcpy(g_calc_disp, "0");
        } else return;
    }
    if (k >= '0' && k <= '9') {
        if (g_calc_new) { g_calc_disp[0] = k; g_calc_disp[1] = 0; g_calc_new = 0; g_calc_has_dot = 0; }
        else {
            size_t l = strlen(g_calc_disp);
            if (strcmp(g_calc_disp, "0") == 0) { g_calc_disp[0] = k; g_calc_disp[1] = 0; }
            else if (strcmp(g_calc_disp, "-0") == 0) { g_calc_disp[1] = k; g_calc_disp[2] = 0; }
            else if (l < 15) { g_calc_disp[l] = k; g_calc_disp[l + 1] = 0; }
        }
        g_calc_cur = strtod(g_calc_disp, NULL);
        play_sound_async("click");
    } else if (k == '.') {
        if (g_calc_new) { strcpy(g_calc_disp, "0."); g_calc_new = 0; g_calc_has_dot = 1; g_calc_cur = 0.0; }
        else if (!g_calc_has_dot && strlen(g_calc_disp) < 14) { strcat(g_calc_disp, "."); g_calc_has_dot = 1; }
        play_sound_async("click");
    } else if (k == '+' || k == '-' || k == '*' || k == '/') {
        if (g_calc_op && !g_calc_new) calc_apply_pending();
        if (!g_calc_err) { g_calc_acc = g_calc_cur; g_calc_op = k; g_calc_new = 1; }
        play_sound_async("click");
    } else if (k == '=' || k == '\n') {
        if (g_calc_op) calc_apply_pending();
        g_calc_op = 0; g_calc_new = 1; play_sound_async("click");
    } else if (k == 'N') {
        g_calc_cur = -g_calc_cur;
        calc_fmt_cur();
        play_sound_async("click");
    } else if (k == '\b') {
        if (!g_calc_new) {
            size_t l = strlen(g_calc_disp);
            if (l > 1) {
                g_calc_disp[l - 1] = 0;
                if (strcmp(g_calc_disp, "-") == 0) strcpy(g_calc_disp, "0");
            } else strcpy(g_calc_disp, "0");
            g_calc_has_dot = (strchr(g_calc_disp, '.') != NULL) ? 1 : 0;
            g_calc_cur = strtod(g_calc_disp, NULL);
        }
    }
}

static void notepad_ensure_cur_visible(int win_w, int win_h) {
    if (g_note_cur < 0) g_note_cur = 0;
    if (g_note_cur > g_note_len) g_note_cur = g_note_len;
    int max_r = (win_h - 126) / 18; if (max_r < 4) max_r = 4;
    int max_c = (win_w - 46) / 8;   if (max_c < 20) max_c = 20;
    int r = 0, col = 0;
    for (int i = 0; i < g_note_cur; i++) {
        uint8_t ch = (uint8_t)g_note_buf[i];
        if (ch == '\n') { r++; col = 0; }
        else if (ch >= 32 && ++col >= max_c) { r++; col = 0; }
    }
    if (r < g_note_scroll) g_note_scroll = r;
    if (r >= g_note_scroll + max_r) g_note_scroll = r - max_r + 1;
    if (g_note_scroll < 0) g_note_scroll = 0;
}

static void notepad_save_undo(void) {
    memcpy(g_note_undo, g_note_buf, (size_t)g_note_len + 1u);
    g_note_undo_valid = 1;
}
static void notepad_mark_dirty(void) {
    g_note_dirty = 1; g_note_close_warn = 0; g_note_sel_all = 0;
    snprintf(g_note_st, sizeof(g_note_st), "* \310\347\354\345\355\270\355 (Ctrl+S - \361\356\365\360\340\355\350\362\374): %.34s", g_note_file);
}

static void notepad_insert_str(const char* add, int win_w, int win_h) {
    if (g_note_readonly || !add || !add[0]) return;
    if (g_note_cur < 0) g_note_cur = 0;
    if (g_note_cur > g_note_len) g_note_cur = g_note_len;
    int al = (int)strlen(add);
    int base_len = g_note_sel_all ? 0 : g_note_len;
    int room = (int)sizeof(g_note_buf) - 2 - base_len;
    if (al > room) al = room;
    if (al <= 0) return;
    notepad_save_undo();
    if (g_note_sel_all) { g_note_len = 0; g_note_cur = 0; g_note_buf[0] = 0; g_note_sel_all = 0; }
    memmove(g_note_buf + g_note_cur + al, g_note_buf + g_note_cur, (size_t)(g_note_len - g_note_cur) + 1u);
    int w_in = 0;
    for (int k = 0; k < al; k++) if (add[k] != '\r') g_note_buf[g_note_cur + w_in++] = add[k];
    if (w_in < al) memmove(g_note_buf + g_note_cur + w_in, g_note_buf + g_note_cur + al, (size_t)(g_note_len - g_note_cur) + 1u);
    g_note_len += w_in;
    g_note_cur += w_in;
    notepad_mark_dirty();
    notepad_ensure_cur_visible(win_w, win_h);
}

static void notepad_move_vert(int dir, int win_w, int win_h) {
    int max_c = (win_w - 46) / 8; if (max_c < 20) max_c = 20;
    /* Find current visual (row, col) */
    int cur_r = 0, cur_c = 0;
    for (int i = 0; i < g_note_cur; i++) {
        uint8_t ch = (uint8_t)g_note_buf[i];
        if (ch == '\n') { cur_r++; cur_c = 0; }
        else if (ch >= 32 && ++cur_c >= max_c) { cur_r++; cur_c = 0; }
    }
    int tgt_r = cur_r + dir;
    if (tgt_r < 0) { g_note_cur = 0; notepad_ensure_cur_visible(win_w, win_h); return; }
    int r = 0, col = 0, best = g_note_len;
    for (int i = 0; i <= g_note_len; i++) {
        if (r == tgt_r && col >= cur_c) { best = i; break; }
        if (r > tgt_r) { best = i > 0 ? (i - 1) : 0; break; }
        if (i == g_note_len) { best = g_note_len; break; }
        uint8_t ch = (uint8_t)g_note_buf[i];
        if (ch == '\n') {
            if (r == tgt_r) { best = i; break; }
            r++; col = 0;
        } else if (ch >= 32 && ++col >= max_c) { r++; col = 0; }
    }
    g_note_cur = best;
    notepad_ensure_cur_visible(win_w, win_h);
}

/* ---------------- Multi-Window Manager (18 Apps!) ---------------- */
enum AppId {
    APP_MYPC=0, APP_TRASH=1, APP_SETTINGS=2, APP_IE=3, APP_VPN=4,
    APP_CAMERA=5, APP_PPT=6, APP_MINES=7, APP_SNAKE=8, APP_NOTEPAD=9,
    APP_PAINT=10, APP_CALC=11, APP_CALENDAR=12, APP_FILEMGR=13,
    APP_CMD=14, APP_WIFI=15, APP_BATTERY=16, APP_PHOTO=17, APP_BT=18,
    APP_TASKMGR=19, APP_MEDIA=20, APP_INSTALLER=21, APP_DISPLAY=22, APP_KOSRAR=23, APP_DIAG=24, APP_AV=25, APP_EXCEL=26, APP_PRINTER=27, APP_STORE=28, APP_COUNT=29,
    ACT_CHROMIUM=100, ACT_YOUTUBE=101, ACT_SCREENSHOT=102, ACT_STEAM=103, ACT_3DTEST=104, ACT_HAPP=105
};
static const char* APP_TITLES[APP_COUNT] = {
    "\314\356\351 \352\356\354\357\374\376\362\345\360","\312\356\360\347\350\355\340","\315\340\361\362\360\356\351\352\350","\310\355\362\345\360\355\345\362","VPN-\352\353\350\345\355\362",
    "\312\340\354\345\360\340 \350 \354\350\352\360\356\364\356\355","\317\360\345\347\345\355\362\340\366\350\350","\321\340\357\270\360","\307\354\345\351\352\340","\301\353\356\352\355\356\362",
    "\320\350\361\356\342\340\355\350\345","\312\340\353\374\352\363\353\377\362\356\360","\312\340\353\345\355\344\340\360\374","\317\360\356\342\356\344\355\350\352","\312\356\354\340\355\344\355\340\377 \361\362\360\356\352\340",
    "\321\345\362\374 \350 Wi-Fi","\301\340\362\340\360\345\377","\317\360\356\361\354\356\362\360 \364\356\362\356","Bluetooth",
    "\304\350\361\357\345\362\367\345\360 \347\340\344\340\367","\314\345\344\350\340\357\353\345\345\360","\323\361\362\340\355\356\342\352\340 \355\340 \344\350\361\352","\335\352\360\340\355 (HDMI / VGA)","KOSRAR (\300\360\365\350\342\373)","\317\360\356\342\345\360\352\340 \361\350\361\362\345\354\373","\300\355\362\350\342\350\360\363\361 (VirusTotal)","\322\340\341\353\350\366\373 (Excel)","\317\360\350\355\362\345\360 (KX-MB1500)","\314\340\343\340\347\350\355 \350 \356\341\355\356\342\353\345\355\350\377"
};
static const char* DESK_LABELS[3] = { "\314\356\351 \352\356\354\357\374\376\362\345\360", "\312\356\360\347\350\355\340", "\315\340\361\362\360\356\351\352\350" };
/* Compact Windows-style Start Menu (8 rows + 5 cascading category submenus!) */
typedef struct { const char* label; uint32_t col; int app_id; } SmSubItem;
typedef struct { const char* label; uint32_t col; int app_id, sep, sub_idx; } SmItem;

#define SM_SUB_CATS 5
#define SM_SUB_MAX  9

static const SmSubItem SM_SUB_GAMES[4] = {
    { "Steam (\310\343\360\373 3D)",        C_NAVY,   ACT_STEAM  },
    { "\321\340\357\270\360 (\310\343\360\340)",           C_BRED,   APP_MINES  },
    { "\307\354\345\351\352\340 (\310\343\360\340)",          C_BGREEN, APP_SNAKE  },
    { "\322\345\361\362 3D (OpenGL)",       C_BLUE,   ACT_3DTEST }
};
static const SmSubItem SM_SUB_OFFICE[5] = {
    { "\322\340\341\353\350\366\373 (Excel)",        0x001D6F42u, APP_EXCEL    },
    { "\317\360\345\347\345\355\362\340\366\350\350 (PowerPoint)", C_RED,     APP_PPT      },
    { "\301\353\356\352\355\356\362",                C_TEAL,      APP_NOTEPAD  },
    { "\312\340\353\374\352\363\353\377\362\356\360",            C_NAVY,      APP_CALC     },
    { "\312\340\353\345\355\344\340\360\374 \350 \367\340\361\373",       C_BLUE,      APP_CALENDAR }
};
static const SmSubItem SM_SUB_MEDIA[5] = {
    { "YouTube",                     C_BRED,   ACT_YOUTUBE    },
    { "\314\345\344\350\340\357\353\345\345\360 (MP3/MP4)",   C_PURPLE, APP_MEDIA      },
    { "\312\340\354\345\360\340 \350 \354\350\352\360\356\364\356\355",      C_PURPLE, APP_CAMERA     },
    { "\320\350\361\356\342\340\355\350\345 (Paint)",      C_YELLOW, APP_PAINT      },
    { "\321\352\360\350\355\370\356\362 \375\352\360\340\355\340 (PrtSc)",C_TEAL,   ACT_SCREENSHOT }
};
static const SmSubItem SM_SUB_NET[4] = {
    { "VPN-\352\353\350\345\355\362 (sing-box)",  C_BGREEN, APP_VPN  },
    { "\321\345\362\374 \350 Wi-Fi",           C_BLUE,   APP_WIFI },
    { "Bluetooth",                   C_BLUE,   APP_BT   },
    { "KOS Explorer (\314\350\355\350)",    C_SKY,    APP_IE   }
};
static const SmSubItem SM_SUB_SYS[9] = {
    { "\314\340\343\340\347\350\355 \350 \356\341\355\356\342\353\345\355\350\377",    C_BLUE,   APP_STORE    },
    { "\315\340\361\362\360\356\351\352\350 \361\350\361\362\345\354\373",      C_NAVY,   APP_SETTINGS },
    { "\335\352\360\340\355 (HDMI / VGA)",     C_TEAL,   APP_DISPLAY  },
    { "\317\360\350\355\362\345\360 (KX-MB1500)",   C_BLUE,   APP_PRINTER  },
    { "\300\355\362\350\342\350\360\363\361 (VirusTotal)", C_GREEN,  APP_AV       },
    { "\317\360\356\342\345\360\352\340 \361\350\361\362\345\354\373 (Diag)",C_BGREEN, APP_DIAG     },
    { "KOSRAR (\300\360\365\350\342\373)",        C_PURPLE, APP_KOSRAR   },
    { "\304\350\361\357\345\362\367\345\360 \347\340\344\340\367",        C_GREEN,  APP_TASKMGR  },
    { "\312\356\354\340\355\344\355\340\377 \361\362\360\356\352\340 (CMD)", C_BLACK,  APP_CMD      }
};

typedef struct { const SmSubItem* items; int cnt; } SmSubMenu;
static const SmSubMenu SM_SUBS[SM_SUB_CATS] = {
    { SM_SUB_GAMES,  4 },
    { SM_SUB_OFFICE, 5 },
    { SM_SUB_MEDIA,  5 },
    { SM_SUB_NET,    4 },
    { SM_SUB_SYS,    9 }
};

#define SM_CNT 8
static const SmItem SM_ITEMS[SM_CNT] = {
    { "\301\360\340\363\347\345\360 (Chromium)",     C_CYAN,      ACT_CHROMIUM, 0, -1 },
    { "Happ VPN (Xray / XHTTP)",     C_PURPLE,    ACT_HAPP,     0, -1 },
    { "\317\360\356\342\356\344\355\350\352 (C: / D:)",    C_YELLOW,    APP_FILEMGR,  0, -1 },
    { "\310\343\360\373 \350 3D",              C_BRED,      -1,           1,  0 },
    { "\316\364\350\361 \350 \344\356\352\363\354\345\355\362\373",       0x001D6F42u, -1,           0,  1 },
    { "\314\345\344\350\340 \350 \343\360\340\364\350\352\340",        C_PURPLE,    -1,           0,  2 },
    { "\310\355\362\345\360\355\345\362 \350 \361\345\362\374",        C_BLUE,      -1,           0,  3 },
    { "\321\350\361\362\345\354\340 \350 \347\340\371\350\362\340",       C_GREEN,     -1,           0,  4 }
};

typedef struct { int open, minimized, maximized, x, y, w, h, rx, ry, rw, rh, min_w, min_h; } KosWin;
static KosWin g_wins[APP_COUNT];
static int g_zorder[APP_COUNT], g_zcnt = 0, g_drag_app = -1, g_drag_ox = 0, g_drag_oy = 0, g_drag_sx = 0, g_drag_sy = 0, g_drag_moved = 0;
static int g_tb_page = 0;
static uint32_t g_sd_int_mask = 0;
static int g_resize_app = -1, g_resize_mask = 0, g_resize_sx = 0, g_resize_sy = 0, g_resize_ox = 0, g_resize_oy = 0, g_resize_sw = 0, g_resize_sh = 0;
static int g_desk_sel = 0, g_start_open = 0, g_start_sel = -1, g_start_cat = -1, g_start_sub_sel = -1, g_vol_open = 0, g_brt_open = 0, g_in_sleep = 0;
static int g_cur_x = 680, g_cur_y = 380;

static void wm_init_defaults(void) {
    static const int dims[APP_COUNT][2] = {
        {580,410}, {500,360}, {580,480}, {680,480}, {600,370},
        {640,420}, {780,520}, {344,426}, {516,426}, {560,400},
        {580,406}, {300,366}, {460,340}, {620,420}, {560,350},
        {590,450}, {460,310}, {610,430}, {560,410},
        {520,440}, {560,400}, {580,370}, {620,446}, {640,440}, {660,470}, {660,470}, {780,500}, {650,450}, {680,470}
    };
    memset(g_wins, 0, sizeof(g_wins)); g_zcnt = 0;
    for (int i = 0; i < APP_COUNT; i++) {
        int dw = dims[i][0] > g_scr_w - 24 ? g_scr_w - 24 : dims[i][0];
        int dh = dims[i][1] > g_scr_h - 48 ? g_scr_h - 48 : dims[i][1];
        g_wins[i].w = dw; g_wins[i].h = dh;
        static const int min_ws[APP_COUNT] = {
            500, 480, 576, 440, 600, 560, 780, 344, 516, 420,
            500, 300, 420, 560, 420, 590, 420, 530, 460,
            460, 470, 500, 620, 640, 660, 660, 600, 650, 660
        };
        g_wins[i].min_w = min_ws[i];
        static const int min_hs[APP_COUNT] = {
            370, 300, 470, 300, 370, 416, 420, 386, 386, 300,
            366, 326, 340, 320, 300, 410, 300, 390, 360,
            360, 300, 330, 436, 320, 320, 320, 320, 320, 320
        };
        g_wins[i].min_h = min_hs[i];
        if (g_wins[i].min_w > dw) g_wins[i].min_w = dw;
        if (g_wins[i].min_h > dh) g_wins[i].min_h = dh;
        g_wins[i].x = 120 + (i % 5) * 40; g_wins[i].y = 26 + (i % 4) * 30;
        if (g_wins[i].x + g_wins[i].w > g_scr_w - 16) g_wins[i].x = g_scr_w - g_wins[i].w - 16;
        if (g_wins[i].y + g_wins[i].h > g_scr_h - 44) g_wins[i].y = 20;
        g_wins[i].rx = g_wins[i].x; g_wins[i].ry = g_wins[i].y; g_wins[i].rw = g_wins[i].w; g_wins[i].rh = g_wins[i].h;
    }
}
static void wm_clamp_to_screen(void) {
    if (g_cur_x >= g_scr_w - 12) g_cur_x = g_scr_w / 2;
    if (g_cur_y >= g_scr_h - 16) g_cur_y = g_scr_h / 2;
    if (g_cur_x < 0) g_cur_x = 0;
    if (g_cur_y < 0) g_cur_y = 0;
    for (int i = 0; i < APP_COUNT; i++) {
        if (g_wins[i].maximized) {
            g_wins[i].x = 0; g_wins[i].y = 0; g_wins[i].w = g_scr_w; g_wins[i].h = g_scr_h - 32;
            continue;
        }
        if (g_wins[i].w > g_scr_w - 16) g_wins[i].w = g_scr_w - 16;
        if (g_wins[i].h > g_scr_h - 40) g_wins[i].h = g_scr_h - 40;
        if (g_wins[i].x + g_wins[i].w > g_scr_w - 4) g_wins[i].x = g_scr_w - g_wins[i].w - 4;
        if (g_wins[i].y + g_wins[i].h > g_scr_h - 36) g_wins[i].y = g_scr_h - g_wins[i].h - 36;
        if (g_wins[i].x < 0) g_wins[i].x = 0;
        if (g_wins[i].y < 0) g_wins[i].y = 0;
    }
}
static void wm_maximize_toggle(int app) {
    if (app < 0 || app >= APP_COUNT || !g_wins[app].open) return;
    KosWin* wn = &g_wins[app];
    if (!wn->maximized) {
        wn->rx = wn->x; wn->ry = wn->y; wn->rw = wn->w; wn->rh = wn->h;
        wn->x = 0; wn->y = 0; wn->w = g_scr_w; wn->h = g_scr_h - 32;
        wn->maximized = 1;
        if (g_x11_mode && !g_headless) x11_iconify_overlapping(wn->x, wn->y, wn->w, wn->h);
    } else {
        wn->x = wn->rx; wn->y = wn->ry; wn->w = wn->rw; wn->h = wn->rh;
        wn->maximized = 0;
        wm_clamp_to_screen();
    }
    g_drag_app = -1; g_resize_app = -1;
    play_sound_async("click");
    g_need_redraw = 1;
}
static void wm_apply_resize(int mx, int my) {
    if (g_resize_app < 0 || g_resize_app >= APP_COUNT) return;
    KosWin* wn = &g_wins[g_resize_app];
    int dx = mx - g_resize_sx, dy = my - g_resize_sy;
    if (g_resize_mask & 1) {
        int nw = g_resize_sw + dx;
        int max_w = g_scr_w - wn->x;
        if (nw < wn->min_w) nw = wn->min_w;
        if (nw > max_w) nw = max_w;
        wn->w = nw;
    }
    if (g_resize_mask & 4) {
        int right = g_resize_ox + g_resize_sw;
        int nx = g_resize_ox + dx;
        if (nx < 0) nx = 0;
        if (right - nx < wn->min_w) nx = right - wn->min_w;
        wn->x = nx;
        wn->w = right - nx;
    }
    if (g_resize_mask & 2) {
        int nh = g_resize_sh + dy;
        int max_h = (g_scr_h - 32) - wn->y;
        if (nh < wn->min_h) nh = wn->min_h;
        if (nh > max_h) nh = max_h;
        wn->h = nh;
    }
    if (g_resize_mask & 8) {
        int bottom = g_resize_oy + g_resize_sh;
        int ny = g_resize_oy + dy;
        if (ny < 0) ny = 0;
        if (bottom - ny < wn->min_h) ny = bottom - wn->min_h;
        wn->y = ny;
        wn->h = bottom - ny;
    }
    g_need_redraw = 1;
}
static void wm_apply_drag(int mx, int my) {
    if (g_drag_app < 0 || g_drag_app >= APP_COUNT) return;
    KosWin* wn = &g_wins[g_drag_app];
    if (!g_drag_moved && (abs(mx - g_drag_sx) > 6 || abs(my - g_drag_sy) > 6)) {
        g_drag_moved = 1;
        if (wn->maximized) {
            int old_w = wn->w > 0 ? wn->w : 1;
            int prev_drag = g_drag_app;
            wm_maximize_toggle(prev_drag);
            g_drag_app = prev_drag;
            int nx = mx - (mx * wn->w) / old_w;
            if (nx < 0) nx = 0;
            if (nx + wn->w > g_scr_w) nx = g_scr_w - wn->w;
            wn->x = nx; wn->y = 0;
            g_drag_ox = mx - wn->x;
            g_drag_oy = my - wn->y;
        }
    }
    if (!g_drag_moved && wn->maximized) return;
    int nx = mx - g_drag_ox, ny = my - g_drag_oy;
    if (nx < -(wn->w - 90)) nx = -(wn->w - 90);
    if (nx > g_scr_w - 90) nx = g_scr_w - 90;
    if (ny < 0) ny = 0;
    if (ny > g_scr_h - 60) ny = g_scr_h - 60;
    wn->x = nx; wn->y = ny;
    g_need_redraw = 1;
}
static int wm_top_visible(void) { for (int i = g_zcnt - 1; i >= 0; i--) { int a = g_zorder[i]; if (g_wins[a].open && !g_wins[a].minimized) return a; } return -1; }
static void wm_focus(int app) {
    if (app < 0 || app >= APP_COUNT) return;
    g_wins[app].minimized = 0;
    if (g_x11_mode && !g_headless) x11_iconify_overlapping(g_wins[app].x, g_wins[app].y, g_wins[app].w, g_wins[app].h);
    if (app == APP_CAMERA) g_cam_visible = 1;
    int pos = -1; for (int i = 0; i < g_zcnt; i++) if (g_zorder[i] == app) { pos = i; break; }
    if (pos >= 0) { for (int i = pos; i < g_zcnt - 1; i++) g_zorder[i] = g_zorder[i + 1]; g_zorder[g_zcnt - 1] = app; }
    else if (g_zcnt < APP_COUNT) g_zorder[g_zcnt++] = app;
    /* Ensure newly focused tab is visible on current taskbar page when overflowed */
    int open_cnt = 0, my_idx = -1;
    for (int a = 0; a < APP_COUNT; a++) {
        if (!g_wins[a].open) continue;
        if (a == app) my_idx = open_cnt;
        open_cnt++;
    }
    int total_tabs = open_cnt + g_xwin_cnt;
    int tr_x = g_scr_w - 468 - 14;
    int avail = tr_x - 102;
    int max_fit = avail / 58; if (max_fit < 1) max_fit = 1;
    if (my_idx >= 0 && total_tabs > max_fit) {
        int per_page = (avail - 30) / 62; if (per_page < 1) per_page = 1;
        g_tb_page = my_idx / per_page;
    }
}
static void wm_close(int app) {
    if (app < 0 || app >= APP_COUNT) return;
    if (app == APP_NOTEPAD && g_note_dirty && !g_note_readonly && !g_note_close_warn) {
        g_note_close_warn = 1;
        strcpy(g_note_st, "\305\361\362\374 \355\345\361\356\365\360\340\355\270\355\355\373\345 \357\360\340\342\352\350! Ctrl+S \350\353\350 \307\340\352\360\373\362\374 \345\371\270 \360\340\347.");
        show_toast("\304\356\352\363\354\345\355\362 \355\345 \361\356\365\360\340\355\270\355! Ctrl+S - \361\356\365\360\340\355\350\362\374, \307\340\352\360\373\362\374 \345\371\270 \360\340\347 - \342\373\351\362\350.", 4);
        play_sound_async("error");
        g_need_redraw = 1;
        return;
    }
    if (app == APP_NOTEPAD) { g_note_close_warn = 0; g_note_dirty = 0; g_note_sel_all = 0; }
    if (app == APP_EXCEL && g_xls.dirty && !g_xls.close_warn) {
        g_xls.close_warn = 1;
        strcpy(g_xls.status, "\322\340\341\353\350\366\340 \355\345 \361\356\365\360\340\355\345\355\340! Ctrl+S \350\353\350 \307\340\352\360\373\362\374 \345\371\270 \360\340\347.");
        show_toast("\322\340\341\353\350\366\340 Excel \355\345 \361\356\365\360\340\355\345\355\340! Ctrl+S - \361\356\365\360\340\355\350\362\374, \307\340\352\360\373\362\374 \345\371\270 \360\340\347 - \342\373\351\362\350.", 4);
        play_sound_async("error"); g_need_redraw = 1; return;
    }
    if (app == APP_EXCEL) { g_xls.close_warn = 0; g_xls.dirty = 0; }
    if (app == APP_PPT && g_ppt.dirty && !g_ppt.close_warn) {
        g_ppt.close_warn = 1;
        strcpy(g_ppt.status, "\317\360\345\347\345\355\362\340\366\350\377 \355\345 \361\356\365\360\340\355\345\355\340! Ctrl+S \350\353\350 \307\340\352\360\373\362\374 \345\371\270 \360\340\347.");
        show_toast("\317\360\345\347\345\355\362\340\366\350\377 \355\345 \361\356\365\360\340\355\345\355\340! Ctrl+S - \361\356\365\360\340\355\350\362\374, \307\340\352\360\373\362\374 \345\371\270 \360\340\347 - \342\373\351\362\350.", 4);
        play_sound_async("error"); g_need_redraw = 1; return;
    }
    if (app == APP_PPT) { g_ppt.close_warn = 0; g_ppt.dirty = 0; }
    if (app == APP_PAINT) g_paint_drawing = 0;
    if (app == APP_CAMERA) { g_cam_visible = 0; cam_stop(); mic_rec_stop(); mic_monitor_stop(); }
    if (app == APP_MEDIA) media_stop();
    g_wins[app].open = 0; g_wins[app].minimized = 0; g_wins[app].maximized = 0;
    int pos = -1; for (int i = 0; i < g_zcnt; i++) if (g_zorder[i] == app) { pos = i; break; }
    if (pos >= 0) { for (int i = pos; i < g_zcnt - 1; i++) g_zorder[i] = g_zorder[i + 1]; g_zcnt--; }
    if (g_drag_app == app) g_drag_app = -1;
    if (g_resize_app == app) g_resize_app = -1;
    play_sound_async("click"); g_need_redraw = 1;
}
static void wm_snap_half(int app, int right_side) {
    if (app < 0 || app >= APP_COUNT || !g_wins[app].open) return;
    KosWin* wn = &g_wins[app];
    if (!wn->maximized) { wn->rx = wn->x; wn->ry = wn->y; wn->rw = wn->w; wn->rh = wn->h; }
    wn->maximized = 0;
    int hw = g_scr_w / 2;
    if (hw < wn->min_w) hw = wn->min_w;
    if (hw > g_scr_w) hw = g_scr_w;
    int hh = g_scr_h - 32;
    if (hh < wn->min_h) hh = wn->min_h;
    if (hh > g_scr_h - 32) hh = g_scr_h - 32;
    wn->x = right_side ? (g_scr_w - hw) : 0;
    wn->y = 0;
    wn->w = hw;
    wn->h = hh;
    if (g_x11_mode && !g_headless) x11_iconify_overlapping(wn->x, wn->y, wn->w, wn->h);
    play_sound_async("click");
    g_need_redraw = 1;
}

static void wm_minimize(int app) { if (app < 0 || app >= APP_COUNT || !g_wins[app].open) return; g_wins[app].minimized = 1; if (app == APP_CAMERA) g_cam_visible = 0; if (g_drag_app == app) g_drag_app = -1; if (g_resize_app == app) g_resize_app = -1; play_sound_async("click"); g_need_redraw = 1; }

static void render_all(void);
static void launch_steam_app(void);
static void launch_3d_test(void);
static void launch_happ_app(void);
static void launch_wine_app(const char* full_path);
static void launch_java_app(const char* full_path);
static void sm_close(void);
static void open_app(int app) {
    if (app == ACT_CHROMIUM)   { launch_real_browser("https://ya.ru"); return; }
    if (app == ACT_YOUTUBE)    { launch_real_browser("https://www.youtube.com"); return; }
    if (app == ACT_STEAM)      { launch_steam_app(); return; }
    if (app == ACT_3DTEST)     { launch_3d_test(); return; }
    if (app == ACT_HAPP)       { launch_happ_app(); return; }
    if (app == ACT_SCREENSHOT) { sm_close(); g_vol_open = 0; g_brt_open = 0; render_all(); take_screenshot_bmp(); return; }
    if (app < 0 || app >= APP_COUNT) return;
    sm_close(); g_vol_open = 0; g_brt_open = 0; g_settings_msg[0] = 0;
    int was_open = g_wins[app].open; g_wins[app].open = 1; wm_focus(app);
    if (app == APP_WIFI) wifi_start_scan();
    else if (app == APP_BT) bt_start_scan();
    else if (app == APP_MYPC) { sys_poll_stats(); ext_drives_scan(); }
    else if (app == APP_TRASH) trash_refresh();
    else if (app == APP_TASKMGR) { sys_poll_stats(); if (g_x11_mode && !g_headless) x11_refresh_clients(); }
    else if (app == APP_MEDIA) { ext_drives_scan(); media_refresh(); }
    else if (app == APP_INSTALLER) inst_scan_disks();
    else if (app == APP_DISPLAY) { disp_load_cfg(); disp_scan_ports(); }
    else if (app == APP_DIAG && !g_diag_has_run) { diag_start(0); }
    else if (app == APP_AV) { av_load_vt_key(); ext_drives_scan(); }
    else if (app == APP_VPN) { if (!g_vpn_link[0]) vpn_load_saved_link(); }
    else if (app == APP_CAMERA) { cam_start(); mic_monitor_start(); }
    else if (app == APP_PPT && !g_ppt.inited) ppt_init(g_username);
    else if (app == APP_EXCEL && !g_xls.inited) xls_init();
    else if (app == APP_PRINTER) prn_refresh();
    else if (app == APP_STORE) store_refresh();
    else if (app == APP_BATTERY) battery_poll();
    else if (app == APP_MINES && !g_mines.inited) mines_new();
    else if (app == APP_SNAKE && !g_snake.inited) snake_new();
    else if (app == APP_PAINT && !g_paint_inited) paint_clear();
    else if (app == APP_FILEMGR) { ext_drives_scan(); fm_refresh(); }
    else if (app == APP_NOTEPAD && g_note_len == 0) notepad_open("Zametki.txt");
    else if (app == APP_IE && g_br_lcnt == 0) { strcpy(g_br_lines[0],"KOS Explorer - \304\356\354\340\370\355\350\351 \341\360\340\363\347\345\360"); strcpy(g_br_lines[1],"\317\356\344\352\353\376\367\350\362\345 Wi-Fi \350\353\350 VPN \350 \356\362\352\360\356\351\362\345 \353\376\341\356\351 \361\340\351\362 \350\353\350 \302\350\352\350\357\345\344\350\376."); g_br_lcnt=2; }
    if (!was_open) play_sound_async("ding");
    g_need_redraw = 1;
}

static void show_power_screen(const char* msg) { for (int y=0;y<g_scr_h;y++) fill_rect(0,y,g_scr_w,1,rgb_lerp(0x00133466u,0x00071224u,y,g_scr_h)); draw_text_bold((g_scr_w-text_width(msg,0))/2, g_scr_h/2-12, msg, C_WHITE, 0); fb_present(1); }

/* Windowed X11 launcher (in --x11 mode: opens floating window over LIVE KOS27!) + /dev/fb0 fallback */
static void launch_x11_windowed_or_fb(const char* xkind, const char* fb_script, const char* arg, const char* screen_msg, int auto_boost) {
    sm_close(); g_vol_open = 0; g_brt_open = 0;
    if (g_headless) { show_toast(screen_msg, 3); return; }

    /* IN X11 DESKTOP MODE: Spawn directly in a floating resizable window while KOS27 keeps running! */
    if (g_x11_mode) {
        if (auto_boost && !g_gameboost_on) gameboost_set(1, 1);
        if (arg && arg[0]) {
            char* av[] = { "/usr/local/bin/kos27-xapp.sh", (char*)xkind, (char*)arg, NULL };
            spawn_detached(av);
        } else {
            char* av[] = { "/usr/local/bin/kos27-xapp.sh", (char*)xkind, NULL };
            spawn_detached(av);
        }
        show_toast(screen_msg, 3);
        play_sound_async("ding");
        g_need_redraw = 1;
        return;
    }

    /* Fallback /dev/fb0 mode: run dedicated xinit session and restore KOS27 */
    cam_stop();
    mic_monitor_stop();
    int temp_boost = (auto_boost && !g_gameboost_on);
    if (temp_boost) gameboost_set(1, 1);
    show_power_screen(screen_msg);
    input_close_all();
    fb_close();

    pid_t pid = fork();
    if (pid == 0) {
        if (arg && arg[0]) execl(fb_script, fb_script, arg, (char*)NULL);
        else               execl(fb_script, fb_script, (char*)NULL);
        _exit(127);
    } else if (pid > 0) {
        int st = 0; waitpid(pid, &st, 0);
    }

    if (temp_boost) gameboost_set(0, 1);
    fb_init();
    input_open_all();
    battery_poll();
    g_need_redraw = 1;
}

static void launch_real_browser(const char* url) {
    if (!url || !url[0]) url = "https://www.youtube.com";
    launch_x11_windowed_or_fb("browser", "/usr/local/bin/kos27-browser.sh", url, "\307\340\357\363\361\352 \341\360\340\363\347\345\360\340 Chromium \342 \356\352\355\345...", 0);
}

static void launch_fullscreen_video(const char* full_path) {
    if (!full_path || !full_path[0]) return;
    launch_x11_windowed_or_fb("video", "/usr/local/bin/kos27-video.sh", full_path, "\307\340\357\363\361\352 \342\350\344\345\356\357\353\345\345\360\340 mpv \342 \356\352\355\345...", 0);
}

static void launch_steam_app(void) {
    launch_x11_windowed_or_fb("steam", "/usr/local/bin/kos27-steam.sh", NULL, "\307\340\357\363\361\352 Steam (3D Intel HD 5500)...", 1);
}

static void launch_3d_test(void) {
    launch_x11_windowed_or_fb("3dtest", "/usr/local/bin/kos27-3dtest.sh", NULL, "\307\340\357\363\361\352 3D-\362\345\361\362\340 OpenGL \342 \356\352\355\345...", 1);
}

static void launch_happ_app(void) {
    launch_x11_windowed_or_fb("happ", "/usr/local/bin/kos27-happ.sh", NULL, "\307\340\357\363\361\352 Happ VPN (\342 \356\352\355\345)...", 0);
}

static void launch_wine_app(const char* full_path) {
    if (!full_path || !full_path[0]) return;
    launch_x11_windowed_or_fb("wine", "/usr/local/bin/kos27-wine.sh", full_path, "\307\340\357\363\361\352 Windows-\357\360\356\343\360\340\354\354\373 (Wine 3D)...", 1);
}

static void launch_java_app(const char* full_path) {
    if (!full_path || !full_path[0]) return;
    launch_x11_windowed_or_fb("java", "/usr/local/bin/kos27-java.sh", full_path, "\307\340\357\363\361\352 Java-\357\360\350\353\356\346\345\355\350\377 (TLauncher / 3D)...", 1);
}

/* Universal File Opener — handles Archives, ALL Images, Video, Audio, PDF/HTML, Office Docs, EXE, JAR, Text & Binary! */
static void fm_open_universal_path(const char* full_path, const char* name) {
    if (!full_path || !full_path[0] || !name || !name[0]) return;
    if (has_ext_ci(name, ".deb")) {
        open_app(APP_STORE);
        store_install_deb_path(full_path);
        return;
    }
    if (has_ext_ci(name, ".klnk") || has_ext_ci(name, ".lnk")) {
        FILE* lf = fopen(full_path, "r");
        if (lf) {
            char ln[256]; int app_id = -1; char tpath[180] = "";
            while (fgets(ln, sizeof(ln), lf)) {
                size_t l = strlen(ln);
                while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l] = 0;
                if (strncmp(ln, "APP=", 4) == 0) app_id = atoi(ln + 4);
                else if (strncmp(ln, "PATH=", 5) == 0) snprintf(tpath, sizeof(tpath), "%.176s", ln + 5);
            }
            fclose(lf);
            if (app_id >= 0) { open_app(app_id); return; }
            if (tpath[0]) { const char* bn = strrchr(tpath, '/'); bn = bn ? (bn + 1) : tpath; fm_open_universal_path(tpath, bn); return; }
        }
    }
    if (is_archive_ext(name)) {
        kosrar_open_archive(full_path, name);
        open_app(APP_KOSRAR);
        return;
    }
    if (is_image_ext(name)) {
        if (imgv_load_any_path(full_path, name)) open_app(APP_PHOTO);
        else { show_toast("\315\345 \363\344\340\353\356\361\374 \344\345\352\356\344\350\360\356\342\340\362\374 \350\347\356\341\360\340\346\345\355\350\345.", 3); play_sound_async("error"); }
        return;
    }
    if (has_ext_ci(name, ".exe") || has_ext_ci(name, ".msi")) {
        launch_wine_app(full_path);
        return;
    }
    if (has_ext_ci(name, ".jar")) {
        launch_java_app(full_path);
        return;
    }
    if (is_video_ext(name)) {
        launch_fullscreen_video(full_path);
        return;
    }
    if (is_audio_ext(name)) {
        open_app(APP_MEDIA);
        media_play_direct(full_path, name);
        return;
    }
    if (is_web_pdf_ext(name)) {
        launch_real_browser(full_path);
        return;
    }
    if (has_ext_ci(name, ".xlsx") || has_ext_ci(name, ".csv")) {
        xls_open_path(full_path, name);
        open_app(APP_EXCEL);
        return;
    }
    if (has_ext_ci(name, ".pptx") || has_ext_ci(name, ".kpt")) {
        ppt_open_path(full_path, name);
        open_app(APP_PPT);
        return;
    }
    /* Office docs (.docx/.xlsx/.pptx/.odt/.rtf), code, UTF-8 text, or binary hex preview -> Notepad! */
    char dir_buf[200];
    const char* sl = strrchr(full_path, '/');
    if (sl && sl > full_path) {
        size_t dl = (size_t)(sl - full_path);
        if (dl >= sizeof(dir_buf)) dl = sizeof(dir_buf) - 1;
        memcpy(dir_buf, full_path, dl);
        dir_buf[dl] = 0;
    } else {
        strcpy(dir_buf, KOS_DRIVE_C);
    }
    notepad_open_path(dir_buf, name);
    open_app(APP_NOTEPAD);
}

static void append_str_capped(char* dst, size_t maxn, const char* add);
#include "kos27_desktop.h"

static void show_desktop_toggle(void) {
    sm_close(); g_vol_open = 0; g_brt_open = 0; g_ctx_open = 0; g_ctx_sub = 0; g_tb_ctx_open = 0;
    if (g_x11_mode && !g_headless) x11_refresh_clients();
    int any_vis = 0;
    for (int a = 0; a < APP_COUNT; a++) if (g_wins[a].open && !g_wins[a].minimized) any_vis = 1;
    for (int xi = 0; xi < g_xwin_cnt; xi++) if (!g_xwins[xi].hidden) any_vis = 1;
    if (any_vis) {
        g_sd_int_mask = 0;
        for (int a = 0; a < APP_COUNT; a++) {
            if (g_wins[a].open && !g_wins[a].minimized) {
                g_sd_int_mask |= (1u << a);
                g_wins[a].minimized = 1;
            }
        }
        if (g_x11_mode && !g_headless) x11_iconify_all();
    } else {
        for (int a = 0; a < APP_COUNT; a++) {
            if (g_wins[a].open && (g_sd_int_mask == 0 || (g_sd_int_mask & (1u << a))))
                g_wins[a].minimized = 0;
        }
        g_sd_int_mask = 0;
        if (g_x11_mode && !g_headless) x11_restore_saved_desktop();
    }
    play_sound_async("click");
    g_need_redraw = 1;
}




static long long kos27_suspend_gap_sec(void) {
    struct timespec tb, tm;
    if (clock_gettime(CLOCK_BOOTTIME, &tb) != 0 || clock_gettime(CLOCK_MONOTONIC, &tm) != 0) return 0;
    return (long long)tb.tv_sec - (long long)tm.tv_sec;
}

static void kos27_handle_resume(void) {
    if (g_headless) return;
    g_in_sleep = 0;
    if (g_x11_mode) {
        x11_raise_fullscreen_overlay(0);
        x11_check_screen_resize();
        g_wp_cache_id = -1;
        g_fb_full_dirty = 1;
        wm_clamp_to_screen();
        backlight_init();
        backlight_apply();
        battery_poll();
        play_sound_async("connect");
        render_all();
        g_need_redraw = 0;
        return;
    }
    /* Re-acquire /dev/fb0 because Intel i915 wipes VRAM on S3 wake! */
    fb_close();
    usleep(120000);
    fb_init();
    g_wp_cache_id = -1;
    g_fb_full_dirty = 1;
    g_drawn_cx = -100;
    g_drawn_cy = -100;
    wm_clamp_to_screen();
    input_close_all();
    input_open_all();
    backlight_init();
    backlight_apply();
    battery_poll();
    play_sound_async("connect");
    render_all();
    g_need_redraw = 0;
}

static void do_sleep(void) {
    sm_close(); g_vol_open=0; g_brt_open=0; g_in_sleep=1;
    if (g_x11_mode) x11_raise_fullscreen_overlay(1);
    fill_rect(0,0,g_scr_w,g_scr_h,0x00050810u);
    const char* s="\321\357\377\371\350\351 \360\345\346\350\354 KOS27";
    draw_text_bold((g_scr_w-text_width(s,0))/2,g_scr_h/2-12,s,0x0088A8CCu,0);
    g_fb_full_dirty = 1;
    fb_present(1);
    if (!g_headless) {
        long long gap0 = kos27_suspend_gap_sec();
        sync();
        (void)system("systemctl suspend >/dev/null 2>&1 || echo mem > /sys/power/state 2>/dev/null");
        for (int w = 0; w < 40; w++) {
            if (kos27_suspend_gap_sec() - gap0 >= 2) break;
            usleep(100000);
        }
        kos27_handle_resume();
    }
}

static void kos27_stop_bg_media(void) {
    if (g_setup_music_pid > 0) { kill(g_setup_music_pid, SIGTERM); g_setup_music_pid = -1; }
    av_cancel_scan(); cam_stop(); mic_rec_stop(); mic_monitor_stop(); media_stop();
    vpn_disconnect_ex(1);
}

static void kos27_exec_power_action(int is_reboot, const char* msg) {
    if (!g_headless && !g_in_setup) (void)config_save();
    kos27_stop_bg_media();
    if (g_x11_mode) x11_raise_fullscreen_overlay(1);
    g_fb_full_dirty = 1;
    show_power_screen(msg);
    play_sound_sync("shutdown");
    if (g_headless) _exit(42);
    /* Mark intentional poweroff so kos27-init.sh NEVER restarts shell or drops to CLI! */
    int pf = open("/tmp/kos27_power_exit", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (pf >= 0) close(pf);
    (void)system("umount -l /media/kos27/* >/dev/null 2>&1 || true");
    sync();
    if (is_reboot) (void)system("systemctl --no-block reboot >/dev/null 2>&1 || true");
    else           (void)system("systemctl --no-block poweroff >/dev/null 2>&1 || true");
    for (int k = 0; k < 35; k++) usleep(100000);
    sync();
    reboot(is_reboot ? RB_AUTOBOOT : RB_POWER_OFF);
    _exit(42);
}
static void do_reboot(void)   { kos27_exec_power_action(1, "\317\345\360\345\347\340\343\360\363\347\352\340 KOS27..."); }
static void do_poweroff(void) { kos27_exec_power_action(0, "\307\340\342\345\360\370\345\355\350\345 \360\340\341\356\362\373 KOS27..."); }

/* ---------------- Wallpapers, Tray Icons & Popups ---------------- */
static const char* WALLPAPER_NAMES[6] = { "\301\350\360\376\347\356\342\340\377 \352\353\340\361\361\350\352\340","\302\345\367\345\360\355\345\345 \355\345\341\356","\312\350\360\357\350\367\355\340\377 \361\362\345\355\340","\315\345\341\356 \350 \324\353\340\343","\312\353\340\361\361\350\367\345\361\352\340\377 \361\345\362\352\340","\315\356\367\355\356\345 \355\345\341\356" };
static uint32_t wp_px(int wp, int x, int y) {
    if (wp == 0) return rgb_lerp(0x00246E75u, 0x00124248u, y, g_scr_h);
    if (wp == 1) return rgb_lerp(0x001D3D70u, 0x005B86B8u, y, g_scr_h);
    if (wp == 2) {
        /* Classic Windows 95/98 realistic terracotta brick wall wallpaper! */
        const int bw = 36, bh = 16;
        int row = y / bh, ry = y % bh;
        int sx  = x + ((row & 1) ? (bw / 2) : 0);
        int col = sx / bw, rx = sx % bw;
        /* Mortar joints (2px) */
        if (ry < 2 || rx < 2) return (ry == 1 || rx == 1) ? 0x009C968Cu : 0x007E7870u;
        /* Per-brick color variation + subtle clay grain */
        uint32_t bh_hash = ((uint32_t)col * 374761393u) ^ ((uint32_t)row * 668265263u);
        bh_hash = (bh_hash ^ (bh_hash >> 13)) * 1274126177u;
        int v = (int)((bh_hash >> 16) & 31u) - 16;
        uint32_t px_hash = ((uint32_t)x * 1597334677u) ^ ((uint32_t)y * 3812015801u);
        int grain = (int)((px_hash >> 24) & 7u) - 3;
        int r = 154 + v + grain;
        int g = 62  + (v / 2) + (grain / 2);
        int b = 46  + (v / 3) + (grain / 2);
        /* 3D bevel highlight on top/left of brick, shadow on bottom/right */
        if (ry == 2 || rx == 2) { r += 22; g += 14; b += 10; }
        else if (ry == bh - 1 || rx == bw - 1) { r -= 28; g -= 16; b -= 12; }
        if (r < 0) r = 0; else if (r > 255) r = 255;
        if (g < 0) g = 0; else if (g > 255) g = 255;
        if (b < 0) b = 0; else if (b > 255) b = 255;
        return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    }
    if (wp == 3) return rgb_lerp(0x000D56A8u, 0x0088C8F2u, y, g_scr_h);
    if (wp == 4) return ((x & 15) == 0 || (y & 15) == 0) ? 0x00345668u : 0x00274454u;
    uint32_t h = ((uint32_t)x*374761393u)^((uint32_t)y*668265263u); h=(h^(h>>13))*1274126177u;
    return ((h&1023u)==0) ? C_WHITE : rgb_lerp(0x000B1226u, 0x0018294Du, y, g_scr_h);
}

static void wp3_ensure_loaded(void) {
    if (g_wp3_tried) return;
    g_wp3_tried = 1;
    const char* cands[2] = { "/usr/share/kos27/wallpapers/wp_sky_flag.bmp", "/tmp/kos27_wp_sky_flag_test.bmp" };
    FILE* f = NULL;
    for (int ci = 0; ci < 2 && !f; ci++) {
        if (ci == 1 && !g_headless) break;
        f = fopen(cands[ci], "rbe");
    }
    if (!f) return;
    uint8_t hdr[54];
    if (fread(hdr, 1, 54, f) != 54 || hdr[0] != 'B' || hdr[1] != 'M') { fclose(f); return; }
    uint32_t data_off = 0; int32_t bw = 0, bh = 0; uint16_t bpp = 0;
    memcpy(&data_off, hdr + 10, 4); memcpy(&bw, hdr + 18, 4); memcpy(&bh, hdr + 22, 4); memcpy(&bpp, hdr + 28, 2);
    int top_down = (bh < 0);
    if (bh < 0) bh = -bh;
    if (bpp != 24 || bw < 64 || bw > 4096 || bh < 64 || bh > 4096 || data_off < 54) { fclose(f); return; }
    size_t stride = (((size_t)bw * 3u) + 3u) & ~3u;
    uint8_t* rowbuf = (uint8_t*)malloc(stride);
    uint32_t* pix = (uint32_t*)malloc((size_t)bw * (size_t)bh * 4u);
    if (!rowbuf || !pix) { free(rowbuf); free(pix); fclose(f); return; }
    if (fseek(f, (long)data_off, SEEK_SET) != 0) { free(rowbuf); free(pix); fclose(f); return; }
    int ok = 1;
    for (int r = 0; r < bh; r++) {
        if (fread(rowbuf, 1, stride, f) != stride) { ok = 0; break; }
        int dy = top_down ? r : (bh - 1 - r);
        uint32_t* __restrict__ d = pix + (size_t)dy * (size_t)bw;
        for (int col = 0; col < bw; col++)
            d[col] = ((uint32_t)rowbuf[col*3+2] << 16) | ((uint32_t)rowbuf[col*3+1] << 8) | (uint32_t)rowbuf[col*3+0];
    }
    free(rowbuf);
    fclose(f);
    if (!ok) { free(pix); return; }
    g_wp3_rgb = pix; g_wp3_w = bw; g_wp3_h = bh;
}

static void wp3_blit_scaled(uint32_t* dst_buf, int dst_stride, int dx, int dy, int dw, int dh) {
    if (!g_wp3_rgb || g_wp3_w < 2 || g_wp3_h < 2 || dw <= 0 || dh <= 0) return;
    uint32_t sx_step = ((uint32_t)(g_wp3_w - 1) << 16) / (uint32_t)(dw > 1 ? dw - 1 : 1);
    uint32_t sy_step = ((uint32_t)(g_wp3_h - 1) << 16) / (uint32_t)(dh > 1 ? dh - 1 : 1);
    uint32_t fy = 0;
    for (int r = 0; r < dh; r++, fy += sy_step) {
        int ty = dy + r;
        if ((uint32_t)ty >= (uint32_t)g_scr_h) continue;
        int y0 = (int)(fy >> 16);
        int y1 = (y0 + 1 < g_wp3_h) ? (y0 + 1) : y0;
        uint32_t wy = (fy >> 8) & 0xFFu, iwy = 256u - wy;
        const uint32_t* __restrict__ s0 = g_wp3_rgb + (size_t)y0 * (size_t)g_wp3_w;
        const uint32_t* __restrict__ s1 = g_wp3_rgb + (size_t)y1 * (size_t)g_wp3_w;
        uint32_t* __restrict__ out_row = dst_buf + (size_t)ty * (size_t)dst_stride;
        uint32_t fx = 0;
        for (int col = 0; col < dw; col++, fx += sx_step) {
            int tx = dx + col;
            if ((uint32_t)tx >= (uint32_t)g_scr_w) continue;
            int x0 = (int)(fx >> 16);
            int x1 = (x0 + 1 < g_wp3_w) ? (x0 + 1) : x0;
            uint32_t wx = (fx >> 8) & 0xFFu, iwx = 256u - wx;
            uint32_t c00 = s0[x0], c10 = s0[x1], c01 = s1[x0], c11 = s1[x1];
            uint32_t r0 = (((c00 >> 16) & 0xFFu) * iwx + ((c10 >> 16) & 0xFFu) * wx) >> 8;
            uint32_t g0 = (((c00 >> 8)  & 0xFFu) * iwx + ((c10 >> 8)  & 0xFFu) * wx) >> 8;
            uint32_t b0 = ((c00 & 0xFFu) * iwx + (c10 & 0xFFu) * wx) >> 8;
            uint32_t r1 = (((c01 >> 16) & 0xFFu) * iwx + ((c11 >> 16) & 0xFFu) * wx) >> 8;
            uint32_t g1 = (((c01 >> 8)  & 0xFFu) * iwx + ((c11 >> 8)  & 0xFFu) * wx) >> 8;
            uint32_t b1 = ((c01 & 0xFFu) * iwx + (c11 & 0xFFu) * wx) >> 8;
            out_row[tx] = (((r0 * iwy + r1 * wy) >> 8) << 16) | (((g0 * iwy + g1 * wy) >> 8) << 8) | ((b0 * iwy + b1 * wy) >> 8);
        }
    }
}

static void draw_wp_rect(int x, int y, int w, int h, int wp) {
    if (wp == 3) wp3_ensure_loaded();
    if (x == 0 && y == 0 && w == g_scr_w && h > 0 && h <= g_scr_h) {
        if (!g_wp_cache || g_wp_cache_w != w || g_wp_cache_h != h || g_wp_cache_id != wp) {
            free(g_wp_cache);
            g_wp_cache = (uint32_t*)malloc((size_t)w * (size_t)h * 4u);
            if (g_wp_cache) {
                if (wp == 3 && g_wp3_rgb) {
                    wp3_blit_scaled(g_wp_cache, w, 0, 0, w, h);
                } else {
                    for (int r = 0; r < h; r++) {
                        uint32_t* row = g_wp_cache + (size_t)r * (size_t)w;
                        if (wp <= 1 || wp == 3) { uint32_t col = wp_px(wp, 0, r); for (int i = 0; i < w; i++) row[i] = col; }
                        else { for (int i = 0; i < w; i++) row[i] = wp_px(wp, i, r); }
                    }
                }
                g_wp_cache_w = w; g_wp_cache_h = h; g_wp_cache_id = wp;
            }
        }
        if (g_wp_cache) {
            memcpy(g_backbuf, g_wp_cache, (size_t)w * (size_t)h * 4u);
            return;
        }
    }
    if (wp == 3 && g_wp3_rgb) { wp3_blit_scaled(g_backbuf, g_scr_w, x, y, w, h); return; }
    for (int r=y;r<y+h;r++) { if ((uint32_t)r>=(uint32_t)g_scr_h) continue; uint32_t* row=g_backbuf+r*g_scr_w+x; if (wp<=1||wp==3){uint32_t col=wp_px(wp,0,r); for (int i=0;i<w;i++) if ((uint32_t)(x+i)<(uint32_t)g_scr_w) row[i]=col;} else { for (int i=0;i<w;i++) if ((uint32_t)(x+i)<(uint32_t)g_scr_w) row[i]=wp_px(wp,x+i,r);} }
}
static void draw_tray_wifi(int x, int y) { uint32_t c = g_wifi_connected ? C_BLUE : C_MUTED; fill_rect(x+2,y+11,2,3,c); fill_rect(x+6,y+9,2,5,c); fill_rect(x+10,y+6,2,8,g_wifi_connected?c:C_DARK); fill_rect(x+14,y+3,2,11,g_wifi_connected?c:C_DARK); }
static void draw_tray_battery(int x, int y) { draw_rect_outline(x,y+3,20,11,C_BLACK); fill_rect(x+20,y+6,2,5,C_BLACK); fill_rect(x+1,y+4,18,9,C_WHITE); int pct=g_bat.pct>=0?g_bat.pct:100; int fw=(16*pct)/100; if (fw<2&&pct>0) fw=2; fill_rect(x+2,y+5,fw,7,pct<=15?C_RED:(pct<=35?C_YELLOW:C_BGREEN)); if (g_bat.charging||g_bat.on_ac){fill_rect(x+9,y+5,2,3,C_BLACK);fill_rect(x+8,y+8,4,1,C_BLACK);fill_rect(x+9,y+9,2,3,C_BLACK);} }
static void draw_tray_sun(int x, int y) { fill_rect(x+5,y+5,6,6,C_YELLOW); draw_rect_outline(x+5,y+5,6,6,C_BROWN); fill_rect(x+7,y+2,2,2,C_BROWN); fill_rect(x+7,y+12,2,2,C_BROWN); fill_rect(x+2,y+7,2,2,C_BROWN); fill_rect(x+12,y+7,2,2,C_BROWN); }
static void draw_tray_speaker(int x, int y) { fill_rect(x+2,y+6,3,5,C_INK); fill_rect(x+5,y+5,2,7,C_INK); fill_rect(x+7,y+3,2,11,C_INK); if (g_sound_muted||g_volume_pct<=0){draw_line(x+11,y+5,x+16,y+11,C_RED);draw_line(x+16,y+5,x+11,y+11,C_RED);} else { if (g_volume_pct>=20) fill_rect(x+11,y+6,1,5,C_BLUE); if (g_volume_pct>=50) fill_rect(x+13,y+4,1,9,C_BLUE); if (g_volume_pct>=80) fill_rect(x+15,y+3,1,11,C_BLUE); } }

static void brt_popup_rect(int* ox, int* oy, int* ow, int* oh) { *ow = 194; *oh = 140; *ox = g_scr_w - *ow - 40; *oy = g_scr_h - 34 - *oh; }
static void draw_brt_popup(void) { int x,y,w,h; brt_popup_rect(&x,&y,&w,&h); draw_soft_shadow(x,y,w,h); draw_bevel_box(x,y,w,h,C_FACE,0); fill_hgrad(x+3,y+3,w-6,22,C_NAVY,C_SKY); char hd[32]; snprintf(hd,sizeof(hd),"\337\360\352\356\361\362\374: %d%%",g_brightness); draw_text_bold(x+10,y+7,hd,C_WHITE,0); int sx=x+14,sw=w-28; draw_bevel_box(sx,y+38,sw,18,C_WHITE,1); int fw=((sw-4)*g_brightness)/100; if (fw>0) fill_hgrad(sx+2,y+40,fw,14,C_BROWN,C_YELLOW); draw_button(x+14,y+68,50,24,"-10%"); draw_button(x+70,y+68,54,24,"80%"); draw_button(x+130,y+68,50,24,"+10%");
    draw_toggle_btn(x+14,y+100,w-28,26, g_night_light ? "\315\356\367\355\356\351 \361\342\345\362: \302\312\313" : "\315\356\367\355\356\351 \361\342\345\362: \302\333\312\313", g_night_light); }
static void vol_popup_rect(int* ox, int* oy, int* ow, int* oh) { *ow = 194; *oh = 140; *ox = g_scr_w - *ow - 6; *oy = g_scr_h - 34 - *oh; }
static void draw_vol_popup(void) { int x,y,w,h; vol_popup_rect(&x,&y,&w,&h); draw_soft_shadow(x,y,w,h); draw_bevel_box(x,y,w,h,C_FACE,0); fill_hgrad(x+3,y+3,w-6,22,C_NAVY,C_SKY); char hd[32]; snprintf(hd,sizeof(hd),"\303\360\356\354\352\356\361\362\374: %d%%",g_sound_muted?0:g_volume_pct); draw_text_bold(x+10,y+7,hd,C_WHITE,0); int sx=x+14,sw=w-28; draw_bevel_box(sx,y+38,sw,18,C_WHITE,1); int fw=((sw-4)*(g_sound_muted?0:g_volume_pct))/100; if (fw>0) fill_hgrad(sx+2,y+40,fw,14,C_GREEN,C_CYAN); draw_button(x+14,y+66,46,24,"-10"); draw_button(x+66,y+66,62,24,"\322\345\361\362"); draw_button(x+134,y+66,46,24,"+10"); draw_toggle_btn(x+14,y+100,w-28,26,g_sound_muted?"\302\352\353\376\367\350\362\374 \347\342\363\352":"\302\373\352\353\376\367\350\362\374 \347\342\363\352",g_sound_muted); }

#define SM_X     4
#define SM_W     252
#define SM_SUB_W 236
#define SM_ROW_H 25
#define SM_SUB_RH 24
#define SM_PWR_H 40

static int sm_h(void) {
    int seps = 0;
    for (int i = 0; i < SM_CNT; i++) if (SM_ITEMS[i].sep) seps++;
    return 18 + SM_CNT * SM_ROW_H + seps * 7 + SM_PWR_H;
}
static int sm_y(void) {
    int y = g_scr_h - 34 - sm_h();
    return (y < 4) ? 4 : y;
}
static int sm_item_y(int i) {
    int y = sm_y() + 8;
    for (int k = 0; k < i; k++) {
        y += SM_ROW_H;
        if (SM_ITEMS[k + 1].sep) y += 7;
    }
    return y;
}
static void sm_sub_rect(int cat_row, int* ox, int* oy, int* ow, int* oh) {
    int sub_i = (cat_row >= 0 && cat_row < SM_CNT) ? SM_ITEMS[cat_row].sub_idx : -1;
    int cnt = (sub_i >= 0 && sub_i < SM_SUB_CATS) ? SM_SUBS[sub_i].cnt : 0;
    *ow = SM_SUB_W;
    *oh = 10 + cnt * SM_SUB_RH;
    *ox = SM_X + SM_W - 2;
    if (*ox + *ow > g_scr_w - 4) *ox = g_scr_w - 4 - *ow;
    if (*ox < 4) *ox = 4;
    *oy = sm_item_y(cat_row) - 4;
    if (*oy + *oh > g_scr_h - 34) *oy = g_scr_h - 34 - *oh;
    if (*oy < 4) *oy = 4;
}

static void sm_close(void) {
    g_start_open = 0;
    g_start_sel = -1;
    g_start_cat = -1;
    g_start_sub_sel = -1;
}

static void sm_update_hover(int mx, int my) {
    if (!g_start_open) return;
    int old_sel = g_start_sel, old_cat = g_start_cat, old_sub = g_start_sub_sel;
    int y = sm_y(), h = sm_h();
    /* Check open submenu first */
    if (g_start_cat >= 0 && g_start_cat < SM_CNT && SM_ITEMS[g_start_cat].sub_idx >= 0) {
        int sx, sy, sw, sh;
        sm_sub_rect(g_start_cat, &sx, &sy, &sw, &sh);
        if (in_rect(mx, my, sx, sy, sw, sh)) {
            int sub_i = SM_ITEMS[g_start_cat].sub_idx;
            int k = (my - (sy + 5)) / SM_SUB_RH;
            g_start_sub_sel = (k >= 0 && k < SM_SUBS[sub_i].cnt) ? k : -1;
            if (g_start_sub_sel != old_sub) g_need_redraw = 1;
            return;
        }
        g_start_sub_sel = -1;
    }
    if (in_rect(mx, my, SM_X + 28, y + 4, SM_W - 32, h - SM_PWR_H - 4)) {
        int hit = -1;
        for (int i = 0; i < SM_CNT; i++) {
            int iy = sm_item_y(i);
            if (my >= iy && my < iy + SM_ROW_H) { hit = i; break; }
        }
        g_start_sel = hit;
        if (hit >= 0) {
            if (SM_ITEMS[hit].sub_idx >= 0) {
                if (g_start_cat != hit) { g_start_cat = hit; g_start_sub_sel = -1; }
            } else {
                g_start_cat = -1; g_start_sub_sel = -1;
            }
        }
    } else {
        g_start_sel = (g_start_cat >= 0) ? g_start_cat : -1;
    }
    if (g_start_sel != old_sel || g_start_cat != old_cat || g_start_sub_sel != old_sub) g_need_redraw = 1;
}

static void draw_start_menu(void) {
    int y = sm_y(), h = sm_h();
    draw_soft_shadow(SM_X, y, SM_W, h);
    draw_bevel_box(SM_X, y, SM_W, h, C_FACE, 0);
    for (int r = 0; r < h - 6; r++) fill_rect(SM_X + 3, y + 3 + r, 24, 1, rgb_lerp(C_NAVY, C_BLUE, r, h));
    static const char* side = "KOS27";
    int sy_base = y + h - 140;
    if (sy_base < y + 12) sy_base = y + 12;
    for (int i = 0; side[i]; i++) { char ch[2] = { side[i], 0 }; draw_text_bold(SM_X + 10, sy_base + i * 22, ch, C_WHITE, 0); }

    for (int i = 0; i < SM_CNT; i++) {
        int iy = sm_item_y(i);
        if (SM_ITEMS[i].sep) {
            fill_rect(SM_X + 32, iy - 4, SM_W - 38, 1, C_DARK);
            fill_rect(SM_X + 32, iy - 3, SM_W - 38, 1, C_WHITE);
        }
        int sel = (i == g_start_sel || i == g_start_cat);
        if (sel) fill_rect(SM_X + 30, iy, SM_W - 34, SM_ROW_H - 1, C_NAVY);
        fill_rect(SM_X + 36, iy + 6, 13, 13, SM_ITEMS[i].col);
        draw_rect_outline(SM_X + 36, iy + 6, 13, 13, sel ? C_WHITE : C_BLACK);
        if (SM_ITEMS[i].sub_idx >= 0) {
            /* Mini folder tab accent on category icon + right '>' chevron */
            fill_rect(SM_X + 37, iy + 7, 6, 2, C_WHITE);
            draw_text_bold(SM_X + 56, iy + 5, SM_ITEMS[i].label, sel ? C_WHITE : C_INK, 0);
            draw_text_bold(SM_X + SM_W - 18, iy + 5, ">", sel ? C_YELLOW : C_MUTED, 0);
        } else {
            draw_text(SM_X + 56, iy + 5, SM_ITEMS[i].label, sel ? C_WHITE : C_INK, 0);
        }
    }

    int py = y + h - SM_PWR_H;
    fill_rect(SM_X + 30, py, SM_W - 34, 1, C_DARK);
    fill_rect(SM_X + 30, py + 1, SM_W - 34, 1, C_WHITE);
    draw_button(SM_X + 32,  py + 7, 52, 26, "\321\356\355");
    draw_button(SM_X + 88,  py + 7, 86, 26, "\317\345\360\345\347\340\343\360.");
    draw_button(SM_X + 178, py + 7, 68, 26, "\302\373\352\353.");

    /* Cascading Category Submenu */
    if (g_start_cat >= 0 && g_start_cat < SM_CNT && SM_ITEMS[g_start_cat].sub_idx >= 0) {
        int sub_i = SM_ITEMS[g_start_cat].sub_idx;
        int sx, sy, sw, sh;
        sm_sub_rect(g_start_cat, &sx, &sy, &sw, &sh);
        draw_soft_shadow(sx, sy, sw, sh);
        draw_bevel_box(sx, sy, sw, sh, C_FACE, 0);
        for (int k = 0; k < SM_SUBS[sub_i].cnt; k++) {
            const SmSubItem* it = &SM_SUBS[sub_i].items[k];
            int ky = sy + 5 + k * SM_SUB_RH;
            int sel = (k == g_start_sub_sel);
            if (sel) fill_rect(sx + 4, ky, sw - 8, SM_SUB_RH - 1, C_NAVY);
            fill_rect(sx + 10, ky + 6, 12, 12, it->col);
            draw_rect_outline(sx + 10, ky + 6, 12, 12, sel ? C_WHITE : C_BLACK);
            draw_text(sx + 28, ky + 4, it->label, sel ? C_WHITE : C_INK, 0);
        }
    }
}

/* ---------------- Per-Window Renderer ---------------- */
static void draw_single_window(int app, int active) {
    KosWin* wn = &g_wins[app]; int wx = wn->x, wy = wn->y, ww = wn->w, wh = wn->h;
    draw_window_frame_ex(wx, wy, ww, wh, APP_TITLES[app], active, wn->maximized);

    if (app == APP_VPN) {
        pthread_mutex_lock(&g_vpn_mtx);
        /* Status banner */
        fill_rect(wx+16, wy+36, ww-32, 48, g_vpn_connected ? C_GREEN : (g_vpn_busy ? C_BLUE : C_NAVY));
        draw_text_bold(wx+28, wy+44, g_vpn_connected ? "VPN \307\300\331\310\322\300 \302\312\313\336\327\305\315\300" : (g_vpn_busy ? "\317\316\304\312\313\336\327\305\315\310\305 VPN..." : "VPN \316\322\312\313\336\327\250\315"), C_WHITE, 0);
        char sub[160];
        if (g_vpn_connected && g_vpn_ip[0]) snprintf(sub, sizeof(sub), "%.60s  |  \302\355\345\370\355\350\351 IP: %s", g_vpn_info, g_vpn_ip);
        else snprintf(sub, sizeof(sub), "%.96s", g_vpn_info);
        draw_text(wx+28, wy+64, sub, C_LIGHT, 0);

        draw_text_bold(wx+16, wy+98, "\302\361\362\340\342\374\362\345 \361\361\373\353\352\363 VPN (vless://, vmess://, trojan://, ss://, hy2:// \350\353\350 https://):", C_NAVY, 0);
        draw_bevel_box(wx+16, wy+120, ww-32, 54, C_WHITE, 1);
        /* Show up to 2 lines of the pasted VPN link cleanly */
        char l1[68] = "", l2[68] = "";
        int ll = (int)strlen(g_vpn_link);
        if (ll <= 64) { snprintf(l1, sizeof(l1), "%.64s_", g_vpn_link); }
        else if (ll <= 128) { snprintf(l1, sizeof(l1), "%.64s", g_vpn_link); snprintf(l2, sizeof(l2), "%.64s_", g_vpn_link + 64); }
        else { const char* tail = g_vpn_link + (ll - 122); snprintf(l1, sizeof(l1), "...%.61s", tail); snprintf(l2, sizeof(l2), "%.61s_", tail + 61); }
        draw_text(wx+24, wy+128, l1, C_INK, 1);
        if (l2[0]) draw_text(wx+24, wy+148, l2, C_INK, 1);

        draw_button(wx+16,  wy+186, 152, 30, "\317\356\344\352\353\376\367\350\362\374 VPN");
        draw_button(wx+176, wy+186, 118, 30, "\316\362\352\353\376\367\350\362\374");
        draw_button(wx+302, wy+186, 150, 30, "\310\347 C:\\vpn.txt");
        draw_button(wx+460, wy+186, 124, 30, "\316\367\350\361\362\350\362\374");

        draw_bevel_box(wx+16, wy+228, ww-32, 92, C_WHITE, 1);
        draw_text_bold(wx+26, wy+238, "\321\356\361\362\356\377\355\350\345:", C_NAVY, 0);
        draw_text(wx+26, wy+260, g_vpn_status, g_vpn_connected ? C_GREEN : C_INK, 0);
        draw_text(wx+26, wy+286, "\321\356\342\345\362: \342\361\362\340\342\374\362\345 \361\361\373\353\352\363 \352\353\340\342\350\370\340\354\350 Ctrl+V \350\353\350 \361\356\365\360\340\355\350\362\345 \345\270 \342 C:\\vpn.txt.", C_MUTED, 0);
        pthread_mutex_unlock(&g_vpn_mtx);

        draw_button(wx+16, wy+wh-38, 204, 26, "\316\362\352\360\373\362\374 YouTube (\301\360\340\363\347\345\360)");
        draw_button(wx+228, wy+wh-38, 152, 26, "Happ VPN (\316\352\355\356)");
        draw_button(wx+ww-104, wy+wh-38, 88, 26, "\307\340\352\360\373\362\374");
    } else if (app == APP_CAMERA) {
        /* Left: Live V4L2 Webcam Preview (320x240) */
        int vx = wx + 18, vy = wy + 38;
        draw_bevel_box(vx - 2, vy - 2, CAM_W + 4, CAM_H + 4, C_BLACK, 1);
        pthread_mutex_lock(&g_cam_mtx);
        if (g_cam_ok) {
            for (int r = 0; r < CAM_H; r++) if ((uint32_t)(vy+r) < (uint32_t)g_scr_h)
                for (int c = 0; c < CAM_W; c++) if ((uint32_t)(vx+c) < (uint32_t)g_scr_w)
                    g_backbuf[(vy+r)*g_scr_w + vx+c] = g_cam_rgb[r*CAM_W + c];
        } else {
            fill_rect(vx, vy, CAM_W, CAM_H, 0x00161A22u);
            draw_text_bold(vx + 74, vy + 108, "\312\340\354\345\360\340 \342\373\352\353\376\367\345\355\340", C_LIGHT, 0);
        }
        draw_text_bold(wx + 18, wy + 290, g_cam_name, C_NAVY, 0);
        draw_text(wx + 18, wy + 310, g_cam_status, C_INK, 0);
        pthread_mutex_unlock(&g_cam_mtx);

        draw_button(wx + 18,  wy + 338, 126, 28, g_cam_running ? "\302\373\352\353. \352\340\354\345\360\363" : "\302\352\353. \352\340\354\345\360\363");
        draw_button(wx + 152, wy + 338, 140, 28, "\321\344\345\353\340\362\374 \364\356\362\356");

        /* Right: Live Microphone Level Meter & Voice Recorder */
        int rx = wx + 356, rw = ww - 374;
        draw_bevel_box(rx, wy + 38, rw, 290, C_WHITE, 1);
        draw_text_bold(rx + 12, wy + 48, "\314\350\352\360\356\364\356\355 \350 \344\350\352\362\356\364\356\355", C_NAVY, 0);
        draw_text(rx + 12, wy + 72, "\323\360\356\342\345\355\374 \361\350\343\355\340\353\340 \354\350\352\360\356\364\356\355\340:", C_INK, 0);
        draw_bevel_box(rx + 12, wy + 94, rw - 24, 24, C_BLACK, 1);
        int ml = g_mic_level; int mfw = ((rw - 28) * ml) / 100;
        if (mfw > 0) fill_hgrad(rx + 14, wy + 96, mfw, 20, C_BGREEN, (ml > 75) ? C_BRED : C_YELLOW);
        char ml_s[36]; snprintf(ml_s, sizeof(ml_s), "\303\360\356\354\352\356\361\362\374 \342\365\356\344\340: %d%%", ml);
        draw_text(rx + 12, wy + 126, ml_s, C_MUTED, 0);

        draw_toggle_btn(rx + 12, wy + 156, rw - 24, 32, g_mic_rec_active ? "\316\361\362\340\355\356\342\350\362\374 \347\340\357\350\361\374" : "\307\340\357\350\361\340\362\374 \343\356\353\356\361 (.wav)", g_mic_rec_active);
        draw_button(rx + 12, wy + 196, rw - 24, 30, "\317\360\356\361\353\363\370\340\362\374 \347\340\357\350\361\374");
        draw_text(rx + 12, wy + 238, g_mic_status, g_mic_rec_active ? C_RED : C_GREEN, 0);

        draw_button(wx + ww - 104, wy + wh - 38, 88, 26, "\307\340\352\360\373\362\374");
    } else if (app == APP_PPT) {
        /* Top PowerPoint Toolbar */
        draw_button(wx+12,  wy+34, 96, 26, "F5 \317\356\352\340\347");
        draw_button(wx+112, wy+34, 78, 26, "+ \321\353\340\351\344");
        draw_button(wx+194, wy+34, 78, 26, "\304\363\341\353\350\360.");
        draw_button(wx+276, wy+34, 72, 26, "\323\344\340\353\350\362\374");
        draw_button(wx+352, wy+34, 28, 26, "^");
        draw_button(wx+384, wy+34, 28, 26, "v");
        char thb[28]; snprintf(thb, sizeof(thb), "\322\345\354\340: %s", PPT_THEMES[g_ppt.slides[g_ppt.cur].theme % 6]);
        draw_button(wx+418, wy+34, 118, 26, thb);
        char lyb[28]; snprintf(lyb, sizeof(lyb), "\314\340\352\345\362: %s", PPT_LAYOUTS[g_ppt.slides[g_ppt.cur].layout % 3]);
        draw_button(wx+540, wy+34, 128, 26, lyb);
        draw_button(wx+672, wy+34, 96, 26, "\321\356\365\360\340\355\350\362\374");

        /* Left Thumbnail Sidebar (Mini previews of slides!) */
        draw_bevel_box(wx+12, wy+68, 124, wh-104, C_LIGHT, 1);
        int start_i = (g_ppt.cur >= 6) ? (g_ppt.cur - 5) : 0;
        for (int k = 0; k < 6 && (start_i + k) < g_ppt.cnt; k++) {
            int si = start_i + k, ty = wy + 74 + k * 66;
            uint32_t bg0, bg1, bar, tc, bc, acc;
            ppt_theme_colors(g_ppt.slides[si].theme, &bg0, &bg1, &bar, &tc, &bc, &acc);
            int sel = (si == g_ppt.cur);
            if (sel) fill_rect(wx+15, ty-2, 118, 60, C_NAVY);
            fill_rect(wx+20, ty+2, 108, 52, bg0);
            fill_rect(wx+20, ty+2, 108, 12, bar);
            fill_rect(wx+20, ty+14, 108, 2, acc);
            char sn[32]; snprintf(sn, sizeof(sn), "%d. %.10s", si + 1, g_ppt.slides[si].f[0]);
            draw_text(wx+24, ty+20, sn, bc, 0);
            draw_rect_outline(wx+20, ty+2, 108, 52, sel ? C_YELLOW : C_BLACK);
        }

        /* Center-Right Large Interactive WYSIWYG Slide Canvas (Click right on text to edit!) */
        int sx = wx + 146, sy = wy + 68, sw = ww - 160, sh = wh - 150;
        ppt_draw_slide(sx, sy, sw, sh, &g_ppt.slides[g_ppt.cur], 0, g_ppt.edit_f);

        /* Active Field Quick Input Bar below Slide */
        static const char* fnms[5] = {"\307\340\343\356\353\356\342\356\352:","\317\363\355\352\362 1:","\317\363\355\352\362 2:","\317\363\355\352\362 3:","\317\363\355\352\362 4:"};
        draw_text_bold(sx, wy + wh - 72, fnms[g_ppt.edit_f % 5], C_NAVY, 0);
        draw_bevel_box(sx + 84, wy + wh - 76, sw - 84, 24, C_WHITE, 1);
        char ed[82]; snprintf(ed, sizeof(ed), "%s_", g_ppt.slides[g_ppt.cur].f[g_ppt.edit_f % 5]);
        draw_text(sx + 90, wy + wh - 71, ed, C_INK, 0);

        int st_max = (ww - 150) / 7; if (st_max < 16) st_max = 16; if (st_max > 96) st_max = 96;
        char st[128]; snprintf(st, sizeof(st), "\321\353\340\351\344 %d/%d  |  %s", g_ppt.cur + 1, g_ppt.cnt, g_ppt.status);
        char st_c[104]; snprintf(st_c, sizeof(st_c), "%.*s", st_max, st);
        draw_text(wx+14, wy+wh-28, st_c, C_NAVY, 0);
        draw_button(wx+ww-122, wy+wh-34, 108, 24, "\321\356\365\360. \352\340\352...");
    } else if (app == APP_PHOTO) {
        int vx = wx + 24, vy = wy + 38;
        draw_bevel_box(vx - 2, vy - 2, IMGV_W + 4, IMGV_H + 4, C_BLACK, 1);
        if (g_imgv_loaded) {
            for (int r = 0; r < IMGV_H; r++) if ((uint32_t)(vy+r) < (uint32_t)g_scr_h)
                for (int c = 0; c < IMGV_W; c++) if ((uint32_t)(vx+c) < (uint32_t)g_scr_w)
                    g_backbuf[(vy+r)*g_scr_w + vx+c] = g_imgv_buf[r*IMGV_W + c];
        }
        char il[80]; snprintf(il, sizeof(il), "%s  (%dx%d)", g_imgv_name, g_imgv_orig_w, g_imgv_orig_h);
        draw_text_bold(wx + 24, wy + wh - 34, il, C_NAVY, 0);
        draw_button(wx + ww - 104, wy + wh - 40, 86, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_BT) {
        pthread_mutex_lock(&g_bt_mtx);
        fill_rect(wx+16, wy+36, ww-32, 46, g_bt_connected ? C_BLUE : C_NAVY);
        draw_text_bold(wx+28, wy+43, g_bt_connected ? "BLUETOOTH \317\316\304\312\313\336\327\250\315" : (g_bt_busy ? "\317\316\310\321\312 / \317\316\304\312\313\336\327\305\315\310\305 BLUETOOTH..." : "BLUETOOTH \303\316\322\316\302"), C_WHITE, 0);
        draw_text(wx+28, wy+62, g_bt_connected ? g_bt_cur_name : "\315\340\363\370\355\350\352\350, \352\356\353\356\355\352\350, \354\373\370\350 \350 \352\353\340\342\350\340\362\363\360\373 HP ProBook 420 G2", C_LIGHT, 0);
        draw_button(wx+ww-170, wy+44, 146, 28, "\317\356\350\361\352 \363\361\362\360\356\351\361\362\342");
        draw_bevel_box(wx+16, wy+94, ww-32, 210, C_WHITE, 1);
        if (g_bt_cnt == 0) draw_text(wx+28, wy+118, g_bt_busy ? "\310\344\270\362 \357\356\350\361\352 \363\361\362\360\356\351\361\362\342 Bluetooth (6 \361\345\352)..." : "\323\361\362\360\356\351\361\362\342\340 \355\345 \355\340\351\344\345\355\373. \315\340\346\354\350\362\345 \253\317\356\350\361\352 \363\361\362\360\356\351\361\362\342\273.", C_MUTED, 0);
        else for (int i = 0; i < g_bt_cnt && i < 8; i++) {
            int ry = wy+102+i*24, sel = (i == g_bt_sel);
            if (sel) fill_rect(wx+19, ry-2, ww-38, 22, C_NAVY);
            char ln[128]; snprintf(ln, sizeof(ln), "%.40s  [%.20s]%s", g_bt_devs[i].name, g_bt_devs[i].mac, g_bt_devs[i].connected ? "  *\317\356\344\352\353\376\367\345\355\356*" : "");
            draw_text(wx+28, ry, ln, sel ? C_WHITE : (g_bt_devs[i].connected ? C_GREEN : C_INK), 0);
        }
        draw_text_bold(wx+16, wy+316, g_bt_status, g_bt_connected ? C_GREEN : C_NAVY, 0);
        pthread_mutex_unlock(&g_bt_mtx);
        draw_button(wx+16,  wy+wh-40, 126, 28, "\317\356\344\352\353\376\367\350\362\374");
        draw_button(wx+148, wy+wh-40, 114, 28, "\316\362\352\353\376\367\350\362\374");
        draw_button(wx+268, wy+wh-40, 100, 28, "\323\344\340\353\350\362\374");
        draw_button(wx+ww-104, wy+wh-40, 88, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_WIFI) {
        draw_icon(wx+16, wy+36, ICON_WIFI); draw_text_bold(wx+58, wy+38, g_wifi_hw, C_NAVY, 0);
        pthread_mutex_lock(&g_wifi_mtx);
        draw_text(wx+58, wy+58, g_wifi_connected ? "\302\361\362\360\356\345\355\355\373\351 Wi-Fi \357\356\344\352\353\376\367\270\355" : "\302\373\341\345\360\350\362\345 \361\345\362\374 Wi-Fi", g_wifi_connected ? C_GREEN : C_MUTED, 0);
        draw_button(wx+ww-166, wy+42, 148, 26, "\317\356\350\361\352 \361\345\362\345\351 Wi-Fi");
        draw_bevel_box(wx+16, wy+84, ww-32, 224, C_WHITE, 1);
        if (g_wifi_cnt == 0) draw_text(wx+28, wy+110, g_wifi_busy ? "\317\356\350\361\352 \361\345\362\345\351..." : "\315\340\346\354\350\362\345 \253\317\356\350\361\352 \361\345\362\345\351 Wi-Fi\273.", C_MUTED, 0);
        else for (int i = 0; i < g_wifi_cnt && i < 8; i++) {
            int ry = wy+92+i*24, sel = (i == g_wifi_sel); if (sel) fill_rect(wx+19, ry-2, ww-38, 22, C_NAVY);
            char ln[64]; snprintf(ln, sizeof(ln), "%s%s%s", g_wifi_nets[i].ssid_cp, g_wifi_nets[i].secured?" [WPA2]":" [\316\362\352\360.]", g_wifi_nets[i].active?" *\302 \361\345\362\350*":"");
            draw_text(wx+28, ry, ln, sel ? C_WHITE : C_INK, 0);
            int bx = wx+ww-108, sig = g_wifi_nets[i].signal;
            for (int b=0;b<4;b++) fill_rect(bx+b*6, ry+12-b*3, 4, 3+b*3, (sig>=(b+1)*22)?(sel?C_YELLOW:C_BGREEN):C_DARK);
            char sp[16]; snprintf(sp, sizeof(sp), "%d%%", sig); draw_text(bx+30, ry, sp, sel ? C_WHITE : C_MUTED, 0);
        }
        draw_text(wx+16, wy+326, "\317\340\360\356\353\374 Wi-Fi:", C_INK, 0); draw_bevel_box(wx+116, wy+320, 294, 28, C_WHITE, 1);
        char pd[52]; snprintf(pd, sizeof(pd), "%s_", g_wifi_pass); draw_text(wx+124, wy+326, pd, C_INK, 0);
        draw_button(wx+418, wy+320, 156, 28, "\317\356\344\352\353\376\367\350\362\374\361\377"); draw_text_bold(wx+16, wy+364, g_wifi_status, g_wifi_connected ? C_GREEN : C_NAVY, 0);
        pthread_mutex_unlock(&g_wifi_mtx);
        draw_button(wx+16, wy+wh-40, 148, 28, "\316\362\352\360\373\362\374 VPN"); draw_button(wx+ww-104, wy+wh-40, 88, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_BATTERY) {
        int bx = wx+22, by = wy+46, bw = 128, bh = 58; draw_bevel_box(bx,by,bw,bh,C_WHITE,1); fill_rect(bx+bw,by+18,8,22,C_SHADOW);
        int pct = g_bat.pct>=0?g_bat.pct:100; fill_rect(bx+5,by+5,((bw-10)*pct)/100,bh-10,pct<=15?C_RED:(pct<=35?C_YELLOW:C_BGREEN));
        char pt[16]; if (g_bat.pct>=0) snprintf(pt,sizeof(pt),"%d%%",g_bat.pct); else strcpy(pt,"\321\305\322\334"); draw_text_bold(bx+44,by+22,pt,C_BLACK,0);
        draw_text_bold(wx+172, wy+46, g_bat.on_ac ? "\317\350\362\340\355\350\345: \316\362 \361\345\362\350 (\300\344\340\357\362\345\360)" : "\317\350\362\340\355\350\345: \316\362 \340\352\352\363\354\363\353\377\362\356\360\340", C_NAVY, 0);
        char tl[64], tm[28];
        if (!g_bat.present) draw_text_bold(wx+172, wy+70, "\300\352\352\363\354\363\353\377\362\356\360 \355\345 \363\361\362\340\355\356\342\353\345\355", C_MUTED, 0);
        else if (g_bat.charging && g_bat.pct < 100) { fmt_mins_ru(g_bat.mins_to_full, tm, sizeof(tm)); snprintf(tl, sizeof(tl), "\304\356 \357\356\353\355\356\351 \347\340\360\377\344\352\350: %s", tm); draw_text_bold(wx+172, wy+70, tl, C_GREEN, 0); }
        else if (!g_bat.on_ac) { fmt_mins_ru(g_bat.mins_to_empty, tm, sizeof(tm)); snprintf(tl, sizeof(tl), "\316\361\362\340\353\356\361\374 \360\340\341\356\362\373: %s", tm); draw_text_bold(wx+172, wy+70, tl, C_BROWN, 0); }
        else draw_text_bold(wx+172, wy+70, "\301\340\362\340\360\345\377 \347\340\360\377\346\345\355\340 (100%)", C_GREEN, 0);
        draw_bevel_box(wx+22, wy+122, ww-44, 118, C_WHITE, 1);
        char ds[96]; snprintf(ds, sizeof(ds), "\304\340\362\367\350\352 ACPI: %s", g_bat.present ? g_bat.name : "\355\345\362 \300\312\301"); draw_text(wx+34, wy+138, ds, C_INK, 0);
        snprintf(ds, sizeof(ds), "\337\360\352\356\361\362\374 \375\352\360\340\355\340: %d%%", g_brightness); draw_text(wx+34, wy+164, ds, C_NAVY, 0);
        draw_button(wx+22, wy+wh-40, 120, 28, "\316\341\355\356\342\350\362\374"); draw_button(wx+150, wy+wh-40, 130, 28, "\321\357\377\371\350\351 \360\345\346\350\354"); draw_button(wx+ww-106, wy+wh-40, 84, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_SETTINGS) {
        draw_text_bold(wx+20, wy+36, "\316\341\356\350 \360\340\341\356\367\345\343\356 \361\362\356\353\340:", C_NAVY, 0);
        for (int i=0;i<6;i++) { int bx=wx+20+(i%3)*182, by=wy+56+(i/3)*50; draw_bevel_box(bx,by,174,44,C_FACE,g_wallpaper==i); draw_wp_rect(bx+5,by+5,164,16,i); draw_rect_outline(bx+5,by+5,164,16,C_BLACK); draw_text(bx+6,by+25,WALLPAPER_NAMES[i],g_wallpaper==i?C_NAVY:C_INK,0); }
        draw_text_bold(wx+20, wy+164, "\327\363\342\361\362\342\350\362\345\353\374\355\356\361\362\374 \354\373\370\350 \350 \362\340\367\357\340\344\340:", C_NAVY, 0);
        for (int i=0;i<5;i++) draw_toggle_btn(wx+20+i*110, wy+184, 100, 26, MOUSE_SENS_LABELS[i], g_mouse_sens==i);
        draw_text_bold(wx+20, wy+220, "\337\360\352\356\361\362\374 \375\352\360\340\355\340:", C_NAVY, 0);
        static const int bp[5]={20,40,60,80,100}; static const char* bl[5]={"20%","40%","60%","80%","100%"};
        for (int i=0;i<5;i++) draw_toggle_btn(wx+20+i*110, wy+240, 100, 26, bl[i], abs(g_brightness-bp[i])<=10);
        draw_toggle_btn(wx+20, wy+282, 260, 28, g_ui_sounds?"\307\342\363\352\350 \350\355\362\345\360\364\345\351\361\340: \302\312\313":"\307\342\363\352\350 \350\355\362\345\360\364\345\351\361\340: \302\333\312\313", g_ui_sounds);
        draw_button(wx+292, wy+282, 122, 28, "\322\345\361\362 \347\342\363\352\340"); draw_button(wx+420, wy+282, 140, 28, "\335\352\360\340\355 / \320\340\347\360\345\370.");
        draw_bevel_box(wx+20, wy+322, ww-40, 92, C_WHITE, 1);
        char ln[88]; snprintf(ln, sizeof(ln), "\335\352\360\340\355: %dx%d | \337\360\352\356\361\362\374: %d%% | \303\360\356\354\352\356\361\362\374: %d%%", g_scr_w, g_scr_h, g_brightness, g_volume_pct); draw_text(wx+30, wy+334, ln, C_INK, 0);
        draw_text(wx+30, wy+356, g_cpu_brand, C_MUTED, 0);
        { char gi[88]; gpu_info_copy(gi, sizeof(gi)); draw_text(wx+30, wy+376, gi, g_gpu_3d_ok ? C_GREEN : C_BROWN, 0); }
        if (g_settings_msg[0]) draw_text_bold(wx+30, wy+394, g_settings_msg, C_GREEN, 0);
        draw_button(wx+20, wy+wh-42, 174, 28, "\321\356\365\360\340\355\350\362\374 \355\340 \344\350\361\352"); draw_button(wx+202, wy+wh-42, 166, 28, "\317\360\356\342\345\360\352\340 \361\350\361\362\345\354\373"); draw_button(wx+ww-104, wy+wh-42, 84, 28, "\303\356\362\356\342\356");
    } else if (app == APP_MYPC) {
        draw_icon(wx+20, wy+40, ICON_MYPC); draw_text_bold(wx+68, wy+42, "\314\356\351 \352\356\354\357\374\376\362\345\360", C_NAVY, 0);
        char ul[72]; snprintf(ul,sizeof(ul),"\317\356\353\374\347\356\342\340\362\345\353\374: %.22s  |  \316\307\323: %d \314\301", g_username, g_sys.ram_total_mb); draw_text(wx+68, wy+62, ul, C_MUTED, 0);
        /* Drive C: Capacity Card (shows exact free/total up to 500 GB / 2 TB!) */
        draw_bevel_box(wx+20, wy+92, ww-40, 68, C_WHITE, 1);
        char f1[24], f2[24], cl[88]; fmt_mb_ru(g_sys.c_free_mb, f1, sizeof(f1)); fmt_mb_ru(g_sys.c_total_mb, f2, sizeof(f2));
        snprintf(cl, sizeof(cl), "\313\356\352\340\353\374\355\373\351 \344\350\361\352 (C:) - \361\342\356\341\356\344\355\356 %s \350\347 %s", f1, f2);
        draw_text_bold(wx+30, wy+100, cl, C_NAVY, 0);
        int dp = g_sys.c_total_mb > 0 ? (int)((g_sys.c_used_mb * 100ULL) / g_sys.c_total_mb) : 0;
        draw_bevel_box(wx+30, wy+122, ww-180, 18, C_LIGHT, 1);
        fill_hgrad(wx+32, wy+124, ((ww-184)*dp)/100, 14, C_BLUE, C_SKY);
        draw_button(wx+ww-142, wy+116, 114, 28, "\316\362\352\360\373\362\374 C:");

        /* External USB / Secondary HDD Drives (D:, E:) */
        draw_bevel_box(wx+20, wy+170, ww-40, 110, C_WHITE, 1);
        draw_text_bold(wx+30, wy+178, "\302\355\345\370\355\350\345 \344\350\361\352\350 \350 \364\353\345\370\352\350 (NTFS / exFAT / FAT32):", C_NAVY, 0);
        pthread_mutex_lock(&g_ext_mtx);
        if (g_ext_cnt == 0) draw_text(wx+30, wy+204, "\302\361\362\340\342\374\362\345 USB-\364\353\345\370\352\363 \350\353\350 \342\355\345\370\355\350\351 \344\350\361\352 \350 \355\340\346\354\350\362\345 \253\316\341\355\356\342\350\362\374 \344\350\361\352\350\273.", C_MUTED, 0);
        else for (int i = 0; i < g_ext_cnt && i < 3; i++) {
            char sz[24], dl[84]; fmt_mb_ru(g_ext_drives[i].size_mb, sz, sizeof(sz));
            snprintf(dl, sizeof(dl), "\304\350\361\352 (%c:)  %.22s  (%s)", g_ext_drives[i].letter, g_ext_drives[i].label, sz);
            draw_text(wx+30, wy+204+i*24, dl, C_INK, 0);
        }
        pthread_mutex_unlock(&g_ext_mtx);
        draw_text(wx+20, wy+288, g_cpu_brand, C_MUTED, 0);
        { char gi[88]; gpu_info_copy(gi, sizeof(gi)); draw_text(wx+20, wy+308, gi, g_gpu_3d_ok ? C_GREEN : C_BROWN, 0); }
        { char wfh[64]; wifi_hw_copy(wfh, sizeof(wfh)); draw_text(wx+20, wy+328, wfh, C_BLUE, 0); }

        draw_button(wx+20,  wy+wh-42, 178, 28, "\317\360\356\342\345\360\352\340 \361\350\361\362\345\354\373");
        draw_button(wx+204, wy+wh-42, 130, 28, "\316\341\355\356\342\350\362\374 \344\350\361\352\350");
        draw_button(wx+340, wy+wh-42, 128, 28, "\304\350\361\357\345\362\367\345\360 \347\340\344\340\367");
        draw_button(wx+ww-104, wy+wh-42, 84, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_MINES) {
        char ml[24]; snprintf(ml,sizeof(ml),"\314\350\355\373: %d",g_mines.flags_left); draw_text_bold(wx+20, wy+44, ml, C_RED, 0);
        draw_toggle_btn(wx+110, wy+38, 102, 26, g_mines.flag_mode?"\320\345\346\350\354: \324\353\340\343":"\320\345\346\350\354: \325\356\344", g_mines.flag_mode); draw_button(wx+220, wy+38, 104, 26, "\315\356\342\340\377 \350\343\360\340");
        int gx=wx+32, gy=wy+78; draw_bevel_box(gx-3,gy-3,MN_W*28+6,MN_H*28+6,C_DARK,1);
        static const uint32_t NC[9]={C_INK,C_BLUE,C_GREEN,C_RED,C_NAVY,C_BROWN,C_TEAL,C_BLACK,C_MUTED};
        for (int r=0;r<MN_H;r++) for (int c=0;c<MN_W;c++) { int cx=gx+c*28,cy=gy+r*28; if (g_mines.open[r][c]){fill_rect(cx,cy,28,28,g_mines.mine[r][c]?C_BRED:0x00EAE6DEu);draw_rect_outline(cx,cy,28,28,C_DARK);if (g_mines.mine[r][c]) fill_rect(cx+8,cy+8,12,12,C_BLACK); else if (g_mines.adj[r][c]>0){char ds[2]={(char)('0'+g_mines.adj[r][c]),0};draw_text_bold(cx+10,cy+6,ds,NC[g_mines.adj[r][c]],0);}} else {draw_bevel_box(cx,cy,28,28,C_FACE,0);if (g_mines.flag[r][c]){fill_rect(cx+12,cy+6,2,16,C_BLACK);fill_rect(cx+14,cy+6,8,7,C_RED);}} }
        draw_text_bold(wx+18, wy+wh-32, g_mines.state==1?"\317\356\341\345\344\340!":(g_mines.state==2?"\302\347\360\373\342!":"\313\312\314 - \365\356\344, \317\312\314 - \364\353\340\343"), g_mines.state==1?C_GREEN:(g_mines.state==2?C_RED:C_NAVY), 0);
    } else if (app == APP_SNAKE) {
        char sc[48]; snprintf(sc,sizeof(sc),"\321\367\270\362: %d   \320\345\352\356\360\344: %d",g_snake.score,g_snake.best); draw_text_bold(wx+18, wy+42, sc, C_NAVY, 0);
        static const char* sl[3]={"\314\345\344\353\345\355\355\356","\316\341\373\367\355\356","\301\373\361\362\360\356"}; draw_button(wx+236,wy+36,86,26,sl[g_snake.spd%3]); draw_toggle_btn(wx+328,wy+36,78,26,g_snake.paused?"\304\340\353\374\370\345":"\317\340\363\347\340",g_snake.paused); draw_button(wx+412,wy+36,86,26,"\307\340\355\356\342\356");
        int gx=wx+18, gy=wy+70; fill_rect(gx,gy,SNK_W*20,SNK_H*20,0x00102418u); draw_rect_outline(gx-1,gy-1,SNK_W*20+2,SNK_H*20+2,C_BLACK);
        fill_rect(gx+g_snake.fx*20+3, gy+g_snake.fy*20+3, 14, 14, C_BRED);
        for (int i=g_snake.len-1;i>=0;i--) { fill_rect(gx+g_snake.x[i]*20+2, gy+g_snake.y[i]*20+2, 16, 16, i==0?C_YELLOW:C_BGREEN); draw_rect_outline(gx+g_snake.x[i]*20+2, gy+g_snake.y[i]*20+2, 16, 16, C_BLACK); }
        if (g_snake.over) { draw_bevel_box(gx+110,gy+115,260,76,C_FACE,0); draw_text_bold(gx+182,gy+132,"\310\303\320\300 \316\312\316\315\327\305\315\300",C_RED,0); }
    } else if (app == APP_IE) {
        draw_button(wx+12, wy+36, 128, 26, "\302\350\352\350: Windows 95"); draw_button(wx+146, wy+36, 118, 26, "\302\350\352\350: \312\356\361\354\356\361"); draw_button(wx+270, wy+36, 120, 26, "VPN-\352\353\350\345\355\362");
        draw_bevel_box(wx+12, wy+70, ww-100, 26, C_WHITE, 1); char ad[104]; snprintf(ad,sizeof(ad),"%s_",g_br_url); draw_text(wx+18, wy+76, ad, C_INK, 0); draw_button(wx+ww-82, wy+70, 70, 26, "\317\345\360\345\351\362\350");
        draw_bevel_box(wx+12, wy+104, ww-24, wh-138, C_WHITE, 1); pthread_mutex_lock(&g_br_mtx);
        int vis=(wh-150)/20; for (int r=0;r<vis;r++) { int li=g_br_scroll+r; if (li>=g_br_lcnt) break; draw_text(wx+22, wy+114+r*20, g_br_lines[li], C_INK, 0); }
        draw_text(wx+14, wy+wh-26, g_br_status, C_NAVY, 0); pthread_mutex_unlock(&g_br_mtx);
    } else if (app == APP_NOTEPAD) {
        draw_bevel_box(wx+14, wy+36, ww-28, wh-112, C_WHITE, 1);
        int max_r=(wh-126)/18; if (max_r<4) max_r=4;
        int max_c=(ww-46)/8; if (max_c<20) max_c=20;
        if (g_note_scroll < 0) g_note_scroll = 0;
        if (g_note_cur < 0) g_note_cur = 0;
        if (g_note_cur > g_note_len) g_note_cur = g_note_len;
        int col=0, row=0, cur_drawn=0;
        for (int i=0; i<=g_note_len && row < g_note_scroll + max_r; i++) {
            if (i == g_note_cur && !g_note_readonly && row >= g_note_scroll) {
                fill_rect(wx+21+col*8, wy+43+(row-g_note_scroll)*18, 2, 15, C_NAVY);
                cur_drawn = 1;
            }
            if (i == g_note_len) break;
            uint8_t ch=(uint8_t)g_note_buf[i];
            if (ch=='\n') { row++; col=0; continue; }
            if (ch>=32) {
                if (row >= g_note_scroll) {
                    int gx = wx + 22 + col * 8, gy = wy + 44 + (row - g_note_scroll) * 18;
                    if (g_note_sel_all) fill_rect(gx, gy - 1, 8, 17, C_NAVY);
                    char t[2] = { (char)ch, 0 };
                    draw_text(gx, gy, t, g_note_sel_all ? C_WHITE : C_INK, 1);
                }
                if (++col>=max_c) { col=0; row++; }
            }
        }
        (void)cur_drawn;
        draw_text(wx+14, wy+wh-68, g_note_st, C_NAVY, 0);
        draw_button(wx+14,  wy+wh-40, 94,  28, "\321\356\365\360\340\355\350\362\374");
        draw_button(wx+112, wy+wh-40, 106, 28, "\321\356\365\360. \352\340\352...");
        draw_button(wx+222, wy+wh-40, 84,  28, "\317\345\367\340\362\374");
        draw_button(wx+ww-100, wy+wh-40, 86, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_PAINT) {
        for (int i=0;i<16;i++) draw_bevel_box(wx+14+(i%2)*28, wy+38+(i/2)*28, 24, 24, ICON_PAL32[i], g_paint_col==ICON_PAL32[i]);
        int cx=wx+80, cy=wy+38; draw_rect_outline(cx-1, cy-1, PAINT_W+2, PAINT_H+2, C_BLACK);
        for (int r=0;r<PAINT_H;r++) if ((uint32_t)(cy+r)<(uint32_t)g_scr_h) for (int c=0;c<PAINT_W;c++) if ((uint32_t)(cx+c)<(uint32_t)g_scr_w) g_backbuf[(cy+r)*g_scr_w+cx+c]=g_paint_buf[r*PAINT_W+c];
        draw_button(wx+14, wy+wh-40, 60, 28, "2 \357\352\361"); draw_button(wx+80, wy+wh-40, 60, 28, "5 \357\352\361"); draw_button(wx+148, wy+wh-40, 96, 28, "\316\367\350\361\362\350\362\374"); draw_button(wx+250, wy+wh-40, 108, 28, "\321\356\365\360\340\355\350\362\374"); draw_button(wx+ww-100, wy+wh-40, 86, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_CALC) {
        draw_bevel_box(wx+18, wy+38, ww-36, 40, C_WHITE, 1); char d[32]; if (g_calc_err) strcpy(d,"\316\370\350\341\352\340"); else snprintf(d,sizeof(d),"%.20s",g_calc_disp); draw_text_bold(wx+ww-28-text_width(d,1), wy+50, d, C_INK, 1);
        static const char* L[5][4]={{"C","CE","+/-","/"},{"7","8","9","*"},{"4","5","6","-"},{"1","2","3","+"},{"0",".","=","="}};
        for (int r=0;r<5;r++) for (int c=0;c<4;c++) draw_button(wx+18+c*67, wy+92+r*48, 60, 40, L[r][c]);
    } else if (app == APP_CALENDAR) {
        time_t now=time(NULL); struct tm tmb; struct tm* tm=localtime_r(&now, &tmb);
        int yr = tm->tm_year + 1900, mon = tm->tm_mon;
        static const int mdays[12] = {31,28,31,30,31,30,31,31,30,31,30,31};
        int dim = mdays[mon % 12];
        if (mon == 1 && ((yr % 4 == 0 && yr % 100 != 0) || (yr % 400 == 0))) dim = 29;
        struct tm f1 = *tm; f1.tm_mday = 1; f1.tm_hour = 12; mktime(&f1);
        int start_wd = (f1.tm_wday + 6) % 7;
        char dt[96]; snprintf(dt,sizeof(dt),"\302\360\345\354\377: %02d:%02d:%02d  \304\340\362\340: %02d.%02d.%04d",tm->tm_hour,tm->tm_min,tm->tm_sec,tm->tm_mday,mon+1,yr);
        draw_text_bold(wx+24, wy+46, dt, C_NAVY, 0); draw_bevel_box(wx+24, wy+76, ww-48, 212, C_WHITE, 1);
        static const char* D[7]={"\317\355","\302\362","\321\360","\327\362","\317\362","\321\341","\302\361"};
        for (int i=0;i<7;i++) draw_text_bold(wx+38+i*56, wy+84, D[i], i>=5?C_RED:C_NAVY, 0);
        for (int day=1; day<=dim; day++) {
            int slot = start_wd + (day - 1);
            int rr = slot / 7, cc = slot % 7;
            int bx = wx + 32 + cc * 56, by = wy + 108 + rr * 28;
            int td = (day == tm->tm_mday);
            if (td) fill_rect(bx, by, 44, 23, C_NAVY);
            char ds[16]; snprintf(ds, sizeof(ds), "%2d", day);
            draw_text_bold(bx+12, by+4, ds, td ? C_WHITE : (cc >= 5 ? C_RED : C_INK), 1);
        }
        draw_button(wx+ww-104, wy+wh-40, 84, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_FILEMGR) {
        /* Top Drive Selector Bar: [C:] [\307\340\343\360\363\347\352\350] [D:] [E:] [\316\341\355\356\342\350\362\374] */
        draw_toggle_btn(wx+16,  wy+34, 66, 26, "\304\350\361\352 C:", g_fm_drive_idx == -1);
        draw_toggle_btn(wx+86,  wy+34, 88, 26, "\307\340\343\360\363\347\352\350", g_fm_drive_idx == -2);
        pthread_mutex_lock(&g_ext_mtx);
        for (int d = 0; d < g_ext_cnt && d < 3; d++) {
            char dl[16]; snprintf(dl, sizeof(dl), "\304\350\361\352 %c:", g_ext_drives[d].letter);
            draw_toggle_btn(wx+178+d*74, wy+34, 70, 26, dl, g_fm_drive_idx == d);
        }
        int can_eject = (g_fm_drive_idx >= 0 && g_fm_drive_idx < g_ext_cnt);
        pthread_mutex_unlock(&g_ext_mtx);
        if (can_eject) draw_button(wx+ww-106, wy+34, 90, 26, "\310\347\342\353\345\367\374");
        else draw_button(wx+ww-106, wy+34, 90, 26, "\316\341\355\356\342\350\362\374");

        /* Current Path Address Bar */
        draw_bevel_box(wx+16, wy+64, ww-32, 22, 0x00F6F8FCu, 1);
        char p_cp[120], p_disp[140];
        if (strncmp(g_fm_cur_dir, KOS_DRIVE_C, strlen(KOS_DRIVE_C)) == 0) {
            char sub[96]; utf8_to_cp1251(g_fm_cur_dir + strlen(KOS_DRIVE_C), sub, (int)sizeof(sub));
            for (int k = 0; sub[k]; k++) if (sub[k] == '/') sub[k] = '\\';
            snprintf(p_cp, sizeof(p_cp), "C:%s", sub[0] ? sub : "\\");
        } else if (strncmp(g_fm_cur_dir, "/media/kos27/", 13) == 0 && g_fm_cur_dir[13]) {
            char drv = g_fm_cur_dir[13];
            char sub[96]; utf8_to_cp1251(g_fm_cur_dir + 14, sub, (int)sizeof(sub));
            for (int k = 0; sub[k]; k++) if (sub[k] == '/') sub[k] = '\\';
            snprintf(p_cp, sizeof(p_cp), "%c:%s", drv, sub[0] ? sub : "\\");
        } else {
            utf8_to_cp1251(g_fm_cur_dir, p_cp, (int)sizeof(p_cp));
        }
        int p_max = (ww - 84) / 7; if (p_max < 20) p_max = 20; if (p_max > 96) p_max = 96;
        snprintf(p_disp, sizeof(p_disp), "\317\363\362\374: %.*s", p_max, p_cp);
        draw_text(wx+22, wy+68, p_disp, C_NAVY, 0);

        draw_bevel_box(wx+16, wy+90, ww-32, wh-176, C_WHITE, 1);
        int fm_vis = (wh - 188) / 22; if (fm_vis < 4) fm_vis = 4;
        if (g_fm_scroll > g_fm_ecnt - fm_vis) g_fm_scroll = g_fm_ecnt - fm_vis;
        if (g_fm_scroll < 0) g_fm_scroll = 0;
        for (int r = 0; r < fm_vis && (g_fm_scroll + r) < g_fm_ecnt; r++) {
            int i = g_fm_scroll + r;
            int ry = wy + 98 + r * 22, sel = (i == g_fm_sel);
            if (sel) fill_rect(wx+19, ry-2, ww-38, 20, C_NAVY);
            char sz[24]; if (g_fm_entries[i].is_dir) strcpy(sz, "<\317\340\357\352\340>"); else fmt_bytes_ru(g_fm_entries[i].size, sz, sizeof(sz));
            draw_text(wx+28, ry, g_fm_entries[i].name, sel ? C_WHITE : (g_fm_entries[i].is_dir ? C_NAVY : C_INK), 0);
            draw_text(wx+ww-112, ry, sz, sel ? C_YELLOW : C_MUTED, 0);
        }
        draw_text(wx+16, wy+wh-76, g_fm_status, C_NAVY, 0);
        draw_button(wx+16,  wy+wh-42, 60, 28, "\316\362\352\360.");
        draw_button(wx+80,  wy+wh-42, 36, 28, "..");
        draw_button(wx+120, wy+wh-42, 62, 28, "+\324\340\351\353");
        draw_button(wx+186, wy+wh-42, 68, 28, "+\317\340\357\352\340");
        draw_button(wx+258, wy+wh-42, 58, 28, "\302 ZIP");
        draw_button(wx+320, wy+wh-42, 64, 28, "\312\356\357\350\360.");
        draw_button(wx+388, wy+wh-42, 64, 28, "\302\361\362\340\342.");
        draw_button(wx+456, wy+wh-42, 60, 28, "\323\344\340\353.");
        draw_button(wx+ww-54, wy+wh-42, 38, 28, "X");
    } else if (app == APP_CMD) {
        fill_rect(wx+8, wy+32, ww-16, wh-40, C_BLACK);
        int max_l = (wh - 62) / 19; if (max_l < 4) max_l = 4;
        int start_l = (g_cmd_cnt > max_l) ? (g_cmd_cnt - max_l) : 0;
        int r_i = 0;
        for (int i = start_l; i < g_cmd_cnt; i++, r_i++) draw_text(wx+16, wy+40+r_i*19, g_cmd_lines[i], C_FACE, 1);
        char pr[80]; snprintf(pr,sizeof(pr),"C:\\>%s_",g_cmd_in); draw_text(wx+16, wy+40+r_i*19, pr, C_WHITE, 1);
    } else if (app == APP_TRASH) {
        draw_icon(wx+18, wy+38, g_trash_cnt > 0 ? ICON_TRASH_FULL : ICON_TRASH_EMPTY);
        char th[48]; snprintf(th, sizeof(th), "\324\340\351\353\356\342 \342 \352\356\360\347\350\355\345: %d", g_trash_cnt);
        draw_text_bold(wx+60, wy+48, th, C_NAVY, 0);
        draw_bevel_box(wx+18, wy+80, ww-36, wh-164, C_WHITE, 1);
        if (g_trash_cnt == 0) draw_text(wx+32, wy+112, "\312\356\360\347\350\355\340 \357\363\361\362\340.", C_MUTED, 0);
        else { int tr_vis = (wh - 176) / 22; if (tr_vis < 4) tr_vis = 4;
            if (g_trash_scroll > g_trash_cnt - tr_vis) g_trash_scroll = g_trash_cnt - tr_vis;
            if (g_trash_scroll < 0) g_trash_scroll = 0;
            for (int r = 0; r < tr_vis && (g_trash_scroll + r) < g_trash_cnt; r++) {
                int i = g_trash_scroll + r;
                int ry = wy + 88 + r * 22, sel = (i == g_trash_sel);
                if (sel) fill_rect(wx+21, ry-2, ww-42, 20, C_NAVY);
                draw_text(wx+28, ry, g_trash_disp[i], sel ? C_WHITE : C_INK, 0);
        } }
        draw_text(wx+18, wy+wh-74, g_trash_status, C_NAVY, 0);
        draw_button(wx+18,  wy+wh-42, 114, 28, "\302\356\361\361\362\340\355\356\342\350\362\374");
        draw_button(wx+138, wy+wh-42, 128, 28, "\316\367\350\361\362\350\362\374 \342\361\270");
        draw_button(wx+272, wy+wh-42, 92,  28, "\323\344\340\353\350\362\374");
        draw_button(wx+ww-102, wy+wh-42, 84, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_TASKMGR) {
        draw_text_bold(wx+18, wy+36, "\317\360\356\350\347\342\356\344\350\362\345\353\374\355\356\361\362\374 \361\350\361\362\345\354\373 (HP ProBook 420 G2)", C_NAVY, 0);
        char s1[80], s2[80], s3[96], u1[24], u2[24];
        snprintf(s1, sizeof(s1), "\317\360\356\366\345\361\361\356\360 (CPU): %d%%", g_sys.cpu_pct);
        if (g_sys.cpu_temp_c > 0) snprintf(s1, sizeof(s1), "\317\360\356\366\345\361\361\356\360 (CPU): %d%%   |   \322\345\354\357\345\360\340\362\363\360\340: %d C", g_sys.cpu_pct, g_sys.cpu_temp_c);
        draw_text(wx+18, wy+58, s1, C_INK, 0);
        draw_bevel_box(wx+18, wy+76, ww-36, 16, C_WHITE, 1);
        fill_hgrad(wx+20, wy+78, ((ww-40)*g_sys.cpu_pct)/100, 12, C_BGREEN, g_sys.cpu_pct>75?C_BRED:C_CYAN);

        int rpct = g_sys.ram_total_mb > 0 ? (g_sys.ram_used_mb * 100) / g_sys.ram_total_mb : 0;
        snprintf(s2, sizeof(s2), "\317\340\354\377\362\374 (\316\307\323): %d \314\301 / %d \314\301 (%d%%)", g_sys.ram_used_mb, g_sys.ram_total_mb, rpct);
        draw_text(wx+18, wy+100, s2, C_INK, 0);
        draw_bevel_box(wx+18, wy+118, ww-36, 16, C_WHITE, 1);
        fill_hgrad(wx+20, wy+120, ((ww-40)*rpct)/100, 12, C_BLUE, C_SKY);

        fmt_mb_ru(g_sys.c_used_mb, u1, sizeof(u1)); fmt_mb_ru(g_sys.c_total_mb, u2, sizeof(u2));
        int dpct = g_sys.c_total_mb > 0 ? (int)((g_sys.c_used_mb * 100ULL) / g_sys.c_total_mb) : 0;
        snprintf(s3, sizeof(s3), "\304\350\361\352 C: \347\340\355\377\362\356 %s \350\347 %s (%d%%)", u1, u2, dpct);
        draw_text(wx+18, wy+142, s3, C_INK, 0);
        draw_bevel_box(wx+18, wy+160, ww-36, 16, C_WHITE, 1);
        fill_hgrad(wx+20, wy+162, ((ww-40)*dpct)/100, 12, C_TEAL, C_BLUE);

        char tm_hdr[80];
        int tm_int = 0; for (int k = 0; k < APP_COUNT; k++) if (g_wins[k].open) tm_int++;
        int tm_tot = tm_int + g_xwin_cnt;
        snprintf(tm_hdr, sizeof(tm_hdr), "\316\362\352\360\373\362\373\345 \357\360\350\353\356\346\345\355\350\377 (%d) - KOS27 + X11 (Chromium/VPN/Steam):", tm_tot);
        draw_text_bold(wx+18, wy+186, tm_hdr, C_NAVY, 0);
        draw_bevel_box(wx+18, wy+206, ww-36, wh-258, C_WHITE, 1);
        if (g_tm_sel >= tm_tot) g_tm_sel = tm_tot > 0 ? (tm_tot - 1) : 0;
        if (g_tm_sel < 0) g_tm_sel = 0;
        int tm_vis = (wh - 270) / 22; if (tm_vis < 4) tm_vis = 4;
        if (g_tm_scroll > tm_tot - tm_vis) g_tm_scroll = tm_tot - tm_vis;
        if (g_tm_scroll < 0) g_tm_scroll = 0;
        int idx_all = 0, row = 0;
        for (int a = 0; a < APP_COUNT; a++) {
            if (!g_wins[a].open) continue;
            if (idx_all >= g_tm_scroll && row < tm_vis) {
                int ry = wy + 214 + row * 22;
                int sel = (idx_all == g_tm_sel);
                if (sel) fill_rect(wx+21, ry-2, ww-42, 20, C_NAVY);
                char rl[80]; snprintf(rl, sizeof(rl), "%s   [%s]", APP_TITLES[a], g_wins[a].minimized ? "\321\342\270\360\355\363\362\356" : "\320\340\341\356\362\340\345\362");
                draw_text(wx+28, ry, rl, sel ? C_WHITE : C_INK, 0);
                row++;
            }
            idx_all++;
        }
        for (int xi = 0; xi < g_xwin_cnt; xi++) {
            if (idx_all >= g_tm_scroll && row < tm_vis) {
                int ry = wy + 214 + row * 22;
                int sel = (idx_all == g_tm_sel);
                if (sel) fill_rect(wx+21, ry-2, ww-42, 20, C_NAVY);
                fill_rect(wx+26, ry+2, 6, 11, g_xwins[xi].hidden ? C_DARK : C_CYAN);
                char rl[96];
                if (g_xwins[xi].pid > 0)
                    snprintf(rl, sizeof(rl), "[X11] %.30s  (PID %d)  [%s]", g_xwins[xi].title, (int)g_xwins[xi].pid, g_xwins[xi].hidden ? "\321\342\270\360\355\363\362\356" : "\320\340\341\356\362\340\345\362");
                else
                    snprintf(rl, sizeof(rl), "[X11] %.36s  [%s]", g_xwins[xi].title, g_xwins[xi].hidden ? "\321\342\270\360\355\363\362\356" : "\320\340\341\356\362\340\345\362");
                draw_text(wx+36, ry, rl, sel ? C_WHITE : (g_xwins[xi].hidden ? C_MUTED : C_INK), 0);
                row++;
            }
            idx_all++;
        }
        draw_button(wx+18,  wy+wh-40, 134, 28, "\317\345\360\345\352\353\376\367\350\362\374\361\377");
        draw_button(wx+158, wy+wh-40, 130, 28, "\321\355\377\362\374 \347\340\344\340\367\363");
        draw_button(wx+294, wy+wh-40, 102, 28, "\316\341\355\356\342\350\362\374");
        draw_button(wx+ww-104, wy+wh-40, 86, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_MEDIA) {
        fill_rect(wx+16, wy+36, ww-32, 46, g_med_playing ? C_TEAL : C_NAVY);
        draw_text_bold(wx+28, wy+43, g_med_playing ? "\314\305\304\310\300\317\313\305\305\320 - \302\316\321\317\320\316\310\307\302\305\304\305\315\310\305" : "\314\305\304\310\300\317\313\305\305\320 KOS27 (MP3 / WAV / MP4 / MKV)", C_WHITE, 0);
        draw_text(wx+28, wy+62, g_med_status, C_LIGHT, 0);
        draw_bevel_box(wx+16, wy+92, ww-32, wh-184, C_WHITE, 1);
        int md_vis = (wh - 196) / 22; if (md_vis < 4) md_vis = 4;
        if (g_med_scroll > g_med_cnt - md_vis) g_med_scroll = g_med_cnt - md_vis;
        if (g_med_scroll < 0) g_med_scroll = 0;
        for (int r = 0; r < md_vis && (g_med_scroll + r) < g_med_cnt; r++) {
            int i = g_med_scroll + r;
            int ry = wy + 100 + r * 22, sel = (i == g_med_sel);
            if (sel) fill_rect(wx+19, ry-2, ww-38, 20, C_NAVY);
            char ln[72]; snprintf(ln, sizeof(ln), "%s  %.46s", g_med_list[i].is_video ? "[\302\350\344\345\356]" : "[\300\363\344\350\356]", g_med_list[i].name);
            draw_text(wx+28, ry, ln, sel ? C_WHITE : C_INK, 0);
        }
        draw_text(wx+16, wy+wh-82, "\317\356\344\344\345\360\346\352\340 \364\340\351\353\356\342 \350\347 C:, C:\\Zagruzki \350 \357\356\344\352\353\376\367\270\355\355\373\365 USB-\364\353\345\370\345\352 (D:, E:).", C_MUTED, 0);
        draw_button(wx+16,  wy+wh-42, 118, 28, "\310\343\360\340\362\374");
        draw_button(wx+140, wy+wh-42, 96,  28, "\321\362\356\357");
        draw_button(wx+242, wy+wh-42, 114, 28, "\316\341\355\356\342\350\362\374");
        draw_button(wx+ww-104, wy+wh-42, 88, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_INSTALLER) {
        pthread_mutex_lock(&g_inst_mtx);
        fill_rect(wx+16, wy+36, ww-32, 48, g_inst_done ? C_GREEN : (g_inst_busy ? C_BLUE : C_NAVY));
        draw_text_bold(wx+28, wy+44, "\323\361\362\340\355\356\342\352\340 KOS27 \355\340 \346\270\361\362\352\350\351 \344\350\361\352 (\344\356 500 \303\301 / 2 \322\301)", C_WHITE, 0);
        draw_text(wx+28, wy+64, "\321\350\361\362\345\354\340 \340\342\362\356\354\340\362\350\367\345\361\352\350 \360\340\347\342\345\360\355\270\362\361\377 \355\340 \302\305\321\334 \356\341\372\270\354 \342\373\341\360\340\355\355\356\343\356 HDD/SSD!", C_LIGHT, 0);
        draw_text_bold(wx+16, wy+96, "\316\341\355\340\360\363\346\345\355\355\373\345 \364\350\347\350\367\345\361\352\350\345 \344\350\361\352\350 (\352\360\356\354\345 \362\345\352\363\371\345\351 \364\353\345\370\352\350):", C_NAVY, 0);
        draw_bevel_box(wx+16, wy+116, ww-32, 152, C_WHITE, 1);
        if (g_inst_cnt == 0) draw_text(wx+28, wy+140, "\321\342\356\341\356\344\355\373\345 \344\350\361\352\350 \355\345 \355\340\351\344\345\355\373 (\353\350\341\356 \361\350\361\362\345\354\340 \363\346\345 \347\340\357\363\371\345\355\340 \361 HDD/SSD).", C_MUTED, 0);
        else for (int i = 0; i < g_inst_cnt && i < 6; i++) {
            int ry = wy + 124 + i * 24, sel = (i == g_inst_sel);
            if (sel) fill_rect(wx+19, ry-2, ww-38, 22, C_NAVY);
            char sz[24], ln[96]; fmt_mb_ru(g_inst_disks[i].size_mb, sz, sizeof(sz));
            snprintf(ln, sizeof(ln), "%.24s  (%.20s)  -  %.40s", g_inst_disks[i].dev, sz, g_inst_disks[i].model);
            draw_text(wx+28, ry, ln, sel ? C_WHITE : C_INK, 0);
        }
        draw_text_bold(wx+16, wy+282, g_inst_status, g_inst_done ? C_GREEN : (g_inst_confirm ? C_RED : C_NAVY), 0);
        pthread_mutex_unlock(&g_inst_mtx);
        draw_button(wx+16,  wy+wh-42, 198, 28, g_inst_confirm ? "\317\316\304\322\302\305\320\304\310\322\334 \323\321\322\300\315\316\302\312\323" : "\323\361\362\340\355\356\342\350\362\374 \355\340 \344\350\361\352");
        draw_button(wx+222, wy+wh-42, 118, 28, "\317\345\360\345\347\340\343\360\363\347\352\340");
        draw_button(wx+ww-104, wy+wh-42, 88, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_DISPLAY) {
        pthread_mutex_lock(&g_disp_mtx);
        fill_rect(wx+16, wy+36, ww-32, 46, C_NAVY);
        char hd[96];
        snprintf(hd, sizeof(hd), "\335\312\320\300\315 \310 \302\315\305\330\315\310\305 \314\316\315\310\322\316\320\333 (HDMI / VGA)  -  %dx%d", g_scr_w, g_scr_h);
        draw_text_bold(wx+26, wy+43, hd, C_WHITE, 0);
        { char gi[88]; gpu_info_copy(gi, sizeof(gi)); draw_text(wx+26, wy+62, gi, g_gpu_3d_ok ? C_YELLOW : C_LIGHT, 0); }

        draw_text_bold(wx+16, wy+90, "\302\350\344\345\356\357\356\360\362\373 (HDMI / VGA / \375\352\360\340\355 \355\356\363\362\341\363\352\340):", C_NAVY, 0);
        draw_bevel_box(wx+16, wy+108, ww-32, 80, C_WHITE, 1);
        if (g_disp_cnt == 0) {
            draw_text(wx+26, wy+126, g_disp_scanning ? "\317\360\356\342\345\360\352\340 \357\356\360\362\356\342 HDMI / VGA..." : "\317\356\360\362\373 DRM \355\345 \356\341\355\340\360\363\346\345\355\373 (Safe Graphics 2D).", C_MUTED, 0);
        } else {
            for (int i = 0; i < g_disp_cnt && i < 3; i++) {
                int ry = wy + 116 + i * 22;
                char pl[128];
                snprintf(pl, sizeof(pl), "[%-6.6s]  %-10.12s  -  %.20s%.10s%.16s",
                         g_disp_ports[i].type, g_disp_ports[i].conn,
                         g_disp_ports[i].connected ? "\317\356\344\352\353\376\367\270\355" : "\315\345 \357\356\344\352\353\376\367\270\355",
                         g_disp_ports[i].connected ? "  (max: " : "",
                         g_disp_ports[i].connected ? g_disp_ports[i].max_mode : "");
                if (g_disp_ports[i].connected) strncat(pl, ")", sizeof(pl) - strlen(pl) - 1);
                draw_text(wx+26, ry, pl, g_disp_ports[i].connected ? C_GREEN : C_MUTED, 0);
            }
        }

        draw_text_bold(wx+16, wy+196, "\320\345\346\350\354 \342\373\342\356\344\340 \355\340 HDMI / VGA:", C_NAVY, 0);
        for (int i = 0; i < 4; i++) {
            draw_toggle_btn(wx+16 + i*148, wy+214, 142, 26, DISP_MODE_LABELS[i], g_disp_mode == i);
        }

        draw_text_bold(wx+16, wy+248, "\320\340\347\360\345\370\345\355\350\345 \375\352\360\340\355\340 \355\356\363\362\341\363\352\340 (Super-Res) \350 HDMI / VGA:", C_NAVY, 0);
        for (int i = 0; i < 6; i++) {
            int rx = wx + 16 + (i % 3) * 198;
            int ry = wy + 266 + (i / 3) * 30;
            draw_toggle_btn(rx, ry, 190, 26, DISP_RES_LABELS[i], g_disp_res == i);
        }

        draw_text_bold(wx+16, wy+332, "\302\373\342\356\344 \347\342\363\352\340 (\344\353\377 \362\345\353\345\342\350\347\356\360\340/\354\356\355\350\362\356\360\340 \357\356 HDMI):", C_NAVY, 0);
        draw_toggle_btn(wx+16,  wy+350, 286, 26, "\304\350\355\340\354\350\352\350 \355\356\363\362\341\363\352\340 (PCH)", g_disp_audio == 0);
        draw_toggle_btn(wx+314, wy+350, 286, 26, "\307\342\363\352 \367\345\360\345\347 HDMI (\322\302 / \354\356\355\350\362\356\360)", g_disp_audio == 1);

        draw_text_bold(wx+16, wy+384, g_disp_status, g_disp_busy ? C_BLUE : C_NAVY, 0);
        pthread_mutex_unlock(&g_disp_mtx);

        draw_button(wx+16,     wy+wh-40, 150, 28, "\317\360\350\354\345\355\350\362\374");
        draw_button(wx+174,    wy+wh-40, 150, 28, "\316\341\355\356\342\350\362\374 \357\356\360\362\373");
        draw_button(wx+ww-104, wy+wh-40, 88,  28, "\307\340\352\360\373\362\374");
    } else if (app == APP_KOSRAR) {
        pthread_mutex_lock(&g_rar_mtx);
        fill_rect(wx+16, wy+36, ww-32, 50, C_NAVY);
        draw_kosrar_icon(wx+24, wy+44, 2);
        char hd[96]; snprintf(hd, sizeof(hd), "KOSRAR v20.5  -  %.44s", g_rar_title);
        draw_text_bold(wx+64, wy+44, hd, C_WHITE, 0);
        draw_text(wx+64, wy+64, "\317\356\344\344\345\360\346\352\340: ZIP, RAR, 7Z, TAR, GZ, BZ2, XZ, ZST, CAB, ISO, DEB, APK", C_YELLOW, 0);

        /* WinRAR-style Toolbar */
        draw_button(wx+16,  wy+94, 128, 26, "\310\347\342\353\345\367\374 \361\376\344\340");
        draw_button(wx+150, wy+94, 126, 26, "\302 \307\340\343\360\363\347\352\350");
        draw_button(wx+282, wy+94, 128, 26, "\316\362\352\360\373\362\374 \364\340\351\353");
        draw_button(wx+416, wy+94, 86,  26, "\322\345\361\362");
        draw_button(wx+508, wy+94, 116, 26, "\317\360\356\342\356\344\355\350\352");

        /* Archive contents list */
        draw_bevel_box(wx+16, wy+128, ww-32, wh-216, C_WHITE, 1);
        if (g_rar_cnt == 0) {
            draw_text(wx+28, wy+154, g_rar_busy ? "\302\373\357\356\353\355\377\345\362\361\377 \356\357\345\360\340\366\350\377 KOSRAR..." : "\302\373\341\345\360\350\362\345 \340\360\365\350\342 \342 \317\360\356\342\356\344\355\350\352\345 \350 \355\340\346\354\350\362\345 \253\316\362\352\360\373\362\374\273 (\350\353\350 \253\302 ZIP\273).", C_MUTED, 0);
        } else {
            int max_rows = (wh - 224) / 21; if (max_rows < 5) max_rows = 5;
            if (g_rar_scroll > g_rar_cnt - max_rows) g_rar_scroll = g_rar_cnt - max_rows;
            if (g_rar_scroll < 0) g_rar_scroll = 0;
            for (int r = 0; r < max_rows && (g_rar_scroll + r) < g_rar_cnt; r++) {
                int idx = g_rar_scroll + r;
                int ry = wy + 136 + r * 21;
                int sel = (idx == g_rar_sel);
                if (sel) fill_rect(wx+19, ry-2, ww-38, 20, C_NAVY);
                char sz[24];
                if (g_rar_items[idx].is_dir) strcpy(sz, "<\317\340\357\352\340>");
                else fmt_bytes_ru(g_rar_items[idx].size, sz, sizeof(sz));
                char nm[64]; snprintf(nm, sizeof(nm), "%.56s", g_rar_items[idx].name);
                draw_text(wx+28, ry, nm, sel ? C_WHITE : (g_rar_items[idx].is_dir ? C_NAVY : C_INK), 0);
                draw_text(wx+ww-114, ry, sz, sel ? C_YELLOW : C_MUTED, 0);
            }
        }
        draw_text_bold(wx+16, wy+wh-76, g_rar_status, g_rar_busy ? C_BLUE : C_NAVY, 0);
        pthread_mutex_unlock(&g_rar_mtx);

        draw_button(wx+16,     wy+wh-42, 86, 28, "\302\342\345\360\365");
        draw_button(wx+108,    wy+wh-42, 86, 28, "\302\355\350\347");
        draw_button(wx+ww-104, wy+wh-42, 88, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_DIAG) {
        pthread_mutex_lock(&g_diag_mtx);
        uint32_t hdr_col = g_diag_busy ? C_BLUE : (g_diag_fail_cnt > 0 ? C_RED : (g_diag_warn_cnt > 0 ? 0x009C6810u : C_GREEN));
        fill_rect(wx+16, wy+36, ww-32, 46, hdr_col);
        draw_text_bold(wx+26, wy+42, "\300\302\322\316\314\300\322\310\327\305\321\312\300\337 \317\320\316\302\305\320\312\300 \321\310\321\322\305\314\333 KOS27 v20.5", C_WHITE, 0);
        int tot = g_diag_ok_cnt + g_diag_warn_cnt + g_diag_fail_cnt;
        int pct = (tot > 0) ? ((g_diag_ok_cnt * 100) / tot) : 0;
        char sum[128];
        if (g_diag_busy) snprintf(sum, sizeof(sum), "\302\373\357\356\353\355\377\345\362\361\377 \357\360\356\342\345\360\352\340 \363\347\353\356\342 HP ProBook 420 G2...");
        else if (tot > 0) snprintf(sum, sizeof(sum), "\310\362\356\343: %d OK   |   %d \317\320\305\304.   |   %d \316\330\310\301.   |   \307\344\356\360\356\342\374\345: %d%%",
                                   g_diag_ok_cnt, g_diag_warn_cnt, g_diag_fail_cnt, pct);
        else snprintf(sum, sizeof(sum), "\303\356\362\356\342\356 \352 \347\340\357\363\361\352\363 \344\350\340\343\355\356\361\362\350\352\350 (19 \357\356\344\361\350\361\362\345\354).");
        draw_text(wx+26, wy+62, sum, C_LIGHT, 0);

        int dg_box_h = wh - 186; if (dg_box_h < 140) dg_box_h = 140;
        draw_bevel_box(wx+16, wy+90, ww-32, dg_box_h, C_WHITE, 1);
        int max_rows = (dg_box_h - 10) / 23; if (max_rows < 5) max_rows = 5;
        if (g_diag_scroll > g_diag_cnt - max_rows) g_diag_scroll = g_diag_cnt - max_rows;
        if (g_diag_scroll < 0) g_diag_scroll = 0;
        if (g_diag_cnt == 0) {
            draw_text(wx+28, wy+116, g_diag_busy ? "\317\360\356\342\345\360\352\340 CPU, \316\307\323, 3D, \347\342\363\352\340, \361\345\362\350, KOSRAR..." : "\315\340\346\354\350\362\345 \253\317\360\356\342\345\360\350\362\374 \361\355\356\342\340\273 \344\353\377 \347\340\357\363\361\352\340.", C_MUTED, 0);
        } else {
            for (int r = 0; r < max_rows && (g_diag_scroll + r) < g_diag_cnt; r++) {
                int idx = g_diag_scroll + r;
                int ry = wy + 96 + r * 23;
                int sel = (idx == g_diag_sel);
                if (sel) fill_rect(wx+19, ry-2, ww-38, 21, C_NAVY);
                DiagItem* it = &g_diag_items[idx];
                uint32_t bcol = (it->state == 0) ? C_GREEN : ((it->state == 1) ? 0x00C87810u : C_RED);
                const char* blbl = (it->state == 0) ? "OK" : ((it->state == 1) ? "WARN" : "FAIL");
                fill_rect(wx+24, ry, 44, 17, bcol);
                draw_text_bold(wx+28, ry+1, blbl, C_WHITE, 0);
                draw_text_bold(wx+76, ry+1, it->title, sel ? C_WHITE : C_INK, 0);
                char short_d[52]; snprintf(short_d, sizeof(short_d), "%.42s", it->detail);
                draw_text(wx+292, ry+1, short_d, sel ? C_YELLOW : C_MUTED, 0);
            }
        }

        /* Selected item full detail box */
        int det_y = wy + wh - 88;
        draw_bevel_box(wx+16, det_y, ww-32, 40, 0x00F4F7FCu, 1);
        if (g_diag_cnt > 0 && g_diag_sel < g_diag_cnt) {
            char full_d[116]; snprintf(full_d, sizeof(full_d), "%.78s", g_diag_items[g_diag_sel].detail);
            draw_text_bold(wx+24, det_y + 4, full_d, C_NAVY, 0);
        }
        char st_clip[116]; snprintf(st_clip, sizeof(st_clip), "%.80s", g_diag_status);
        draw_text(wx+24, det_y + 21, st_clip, g_diag_fail_cnt > 0 ? C_RED : C_INK, 0);
        pthread_mutex_unlock(&g_diag_mtx);

        draw_button(wx+16,     wy+wh-40, 134, 28, "\317\360\356\342\345\360\350\362\374 \361\355\356\342\340");
        draw_button(wx+156,    wy+wh-40, 144, 28, "\300\342\362\356\350\361\357\360\340\342\353\345\355\350\345");
        draw_button(wx+306,    wy+wh-40, 134, 28, "\321\356\365\360\340\355\350\362\374 \356\362\367\270\362");
        draw_button(wx+446,    wy+wh-40, 56,  28, "\302\342\345\360\365");
        draw_button(wx+506,    wy+wh-40, 52,  28, "\302\355\350\347");
        draw_button(wx+ww-96,  wy+wh-40, 80,  28, "\307\340\352\360\373\362\374");
    } else if (app == APP_AV) {
        pthread_mutex_lock(&g_av_mtx);
        uint32_t hdr_col = g_av_busy ? C_BLUE : (g_av_infected > 0 ? C_RED : (g_av_warns > 0 ? 0x009C6810u : C_GREEN));
        fill_rect(wx+16, wy+36, ww-32, 46, hdr_col);
        draw_icon(wx+22, wy+43, ICON_AV);
        draw_text_bold(wx+62, wy+42, "\300\315\322\310\302\310\320\323\321 KOS27 v20.5  (USB Guard + VirusTotal)", C_WHITE, 0);
        char avs[120];
        if (g_av_busy) snprintf(avs, sizeof(avs), "\310\344\270\362 \357\360\356\342\345\360\352\340: %.36s (%d/%d)...", g_av_target_lbl, g_av_prog_cur, g_av_prog_tot);
        else snprintf(avs, sizeof(avs), "\326\345\353\374: %.26s | \324\340\351\353\356\342: %d | \323\343\360\356\347: %d | VT: %d", g_av_target_lbl, g_av_cnt, g_av_infected, g_av_vt_cnt);
        draw_text(wx+62, wy+62, avs, C_LIGHT, 0);

        /* VirusTotal API Key Row (optional — browser VT report also works without key!) */
        draw_text_bold(wx+16, wy+92, "VT API:", C_NAVY, 0);
        draw_bevel_box(wx+72, wy+88, ww-270, 24, C_WHITE, 1);
        char kmask[56];
        if (g_av_vt_key[0]) snprintf(kmask, sizeof(kmask), "%.14s... (%d)_", g_av_vt_key, (int)strlen(g_av_vt_key));
        else strcpy(kmask, "\302\361\362\340\342\374\362\345 \352\353\376\367 Ctrl+V (\350\353\350 \356\362\352\360. \342 \341\360\340\363\347\345\360\345)_");
        draw_text(wx+78, wy+93, kmask, g_av_vt_key[0] ? C_NAVY : C_MUTED, 0);
        draw_button(wx+ww-192, wy+88, 86, 24, "\321\356\365\360\340\355\350\362\374");
        draw_button(wx+ww-102, wy+88, 86, 24, "\312\353\376\367 VT");

        /* Target Quick Selector (USB D: / E: / C:\Zagruzki) */
        draw_button(wx+16,  wy+118, 128, 24, "\317\360\356\342\345\360\350\362\374 USB");
        draw_button(wx+150, wy+118, 134, 24, "C:\\Zagruzki");
        draw_button(wx+290, wy+118, 136, 24, "\316\362\352\360\373\362\374 \342 VT");
        if (g_av_busy) draw_button(wx+432, wy+118, 130, 24, "\317\360\356\357\363\361\362\350\362\374");
        else           draw_button(wx+432, wy+118, 130, 24, "\302 \352\340\360\340\355\362\350\355");

        /* Scan Results List */
        int box_h = wh - 236; if (box_h < 100) box_h = 100;
        draw_bevel_box(wx+16, wy+148, ww-32, box_h, C_WHITE, 1);
        int max_rows = (box_h - 10) / 22; if (max_rows < 4) max_rows = 4;
        if (g_av_scroll > g_av_cnt - max_rows) g_av_scroll = g_av_cnt - max_rows;
        if (g_av_scroll < 0) g_av_scroll = 0;
        if (g_av_cnt == 0) {
            draw_text(wx+26, wy+170, g_av_busy ? "\302\373\367\350\361\353\345\355\350\345 SHA-256 \350 \347\340\357\360\356\361 \352 VirusTotal..." : "\302\361\362\340\342\374\362\345 USB-\364\353\345\370\352\363 \350\353\350 \342\373\341\345\360\350\362\345 \366\345\353\374 \342\373\370\345 \344\353\377 \357\360\356\342\345\360\352\350.", C_MUTED, 0);
        } else {
            for (int r = 0; r < max_rows && (g_av_scroll + r) < g_av_cnt; r++) {
                int idx = g_av_scroll + r;
                int ry = wy + 154 + r * 22;
                int sel = (idx == g_av_sel);
                if (sel) fill_rect(wx+19, ry-2, ww-38, 20, C_NAVY);
                AvItem* it = &g_av_items[idx];
                uint32_t bc = (it->state == 2) ? C_RED : ((it->state == 1) ? 0x00C87810u : C_GREEN);
                const char* bl = (it->state == 2) ? "\302\310\320\323\321" : ((it->state == 1) ? "WARN" : "OK");
                fill_rect(wx+24, ry, 52, 16, bc);
                draw_text_bold(wx+27, ry+1, bl, C_WHITE, 0);
                char fn_c[32]; snprintf(fn_c, sizeof(fn_c), "%.26s", it->rel);
                draw_text_bold(wx+82, ry+1, fn_c, sel ? C_WHITE : C_INK, 0);
                char dt_c[48]; snprintf(dt_c, sizeof(dt_c), "%.40s", it->detail);
                draw_text(wx+296, ry+1, dt_c, sel ? C_YELLOW : C_MUTED, 0);
            }
        }

        /* Status Bar */
        int sy = wy + wh - 82;
        draw_bevel_box(wx+16, sy, ww-32, 34, 0x00F4F7FCu, 1);
        char st_c[96]; snprintf(st_c, sizeof(st_c), "%.80s", g_av_status);
        draw_text_bold(wx+24, sy + 9, st_c, g_av_infected > 0 ? C_RED : C_NAVY, 0);
        pthread_mutex_unlock(&g_av_mtx);

        draw_button(wx+16,     wy+wh-40, 134, 28, "\321\352\340\355\350\360\356\342\340\362\374");
        draw_button(wx+156,    wy+wh-40, 126, 28, "\317\360\356\357\363\361\362\350\362\374");
        draw_button(wx+288,    wy+wh-40, 62,  28, "\302\342\345\360\365");
        draw_button(wx+356,    wy+wh-40, 62,  28, "\302\355\350\347");
        draw_button(wx+ww-100, wy+wh-40, 84,  28, "\307\340\352\360\373\362\374");
    } else if (app == APP_EXCEL) {
        fill_rect(wx + 12, wy + 34, ww - 24, 32, 0x001D6F42u);
        draw_button(wx + 18,  wy + 38, 74, 24, "\315\356\342\373\351");
        draw_button(wx + 96,  wy + 38, 98, 24, "\321\356\365\360\340\355\350\362\374");
        draw_button(wx + 198, wy + 38, 66, 24, "=SUM");
        draw_button(wx + 268, wy + 38, 66, 24, "=AVG");
        draw_button(wx + 338, wy + 38, 86, 24, "\316\367\350\361\362\350\362\374");
        draw_button(wx + 428, wy + 38, 68, 24, "\304\345\354\356");
        char fn_lbl[44]; snprintf(fn_lbl, sizeof(fn_lbl), "%.28s", g_xls.name[0] ? g_xls.name : "Tablica.xlsx");
        draw_text_bold(wx + 506, wy + 43, fn_lbl, C_WHITE, 0);

        char cref[12]; snprintf(cref, sizeof(cref), "%c%d", 'A' + (g_xls.cur_c % XLS_COLS), (g_xls.cur_r % XLS_ROWS) + 1);
        draw_bevel_box(wx + 12, wy + 70, 52, 24, C_WHITE, 1);
        draw_text_bold(wx + 24, wy + 75, cref, 0x001D6F42u, 0);
        draw_text_bold(wx + 70, wy + 75, "fx:", C_NAVY, 0);
        draw_bevel_box(wx + 94, wy + 70, ww - 106, 24, C_WHITE, 1);
        char fbuf[56]; snprintf(fbuf, sizeof(fbuf), "%.46s_", g_xls.raw[g_xls.cur_r][g_xls.cur_c]);
        draw_text(wx + 100, wy + 75, fbuf, C_INK, 0);

        int gx = wx + 12, gy = wy + 100;
        int gw = ww - 24, gh = wh - 144;
        if (gh < 120) gh = 120;
        int rh_w = 34, ch_h = 22, row_h = 22;
        int col_w = (gw - rh_w) / XLS_COLS;
        if (col_w < 54) col_w = 54;
        int vis_rows = (gh - ch_h) / row_h;
        if (vis_rows < 4) vis_rows = 4;
        if (vis_rows > XLS_ROWS) vis_rows = XLS_ROWS;
        if (g_xls.scroll_r < 0) g_xls.scroll_r = 0;
        if (g_xls.scroll_r > XLS_ROWS - vis_rows) g_xls.scroll_r = XLS_ROWS - vis_rows;

        draw_bevel_box(gx, gy, gw, gh, C_WHITE, 1);
        draw_bevel_box(gx + 1, gy + 1, rh_w, ch_h, C_FACE, 0);
        for (int col_i = 0; col_i < XLS_COLS; col_i++) {
            int cx = gx + 1 + rh_w + col_i * col_w;
            int cw_cur = (col_i == XLS_COLS - 1) ? (gx + gw - 1 - cx) : col_w;
            int hi = (col_i == g_xls.cur_c);
            draw_bevel_box(cx, gy + 1, cw_cur, ch_h, hi ? 0x00D8ECDFu : C_FACE, 0);
            char cl[4] = { (char)('A' + col_i), 0, 0, 0 };
            draw_text_bold(cx + cw_cur / 2 - 4, gy + 4, cl, hi ? 0x001D6F42u : C_INK, 0);
        }
        for (int vr = 0; vr < vis_rows; vr++) {
            int r = g_xls.scroll_r + vr;
            int ry = gy + 1 + ch_h + vr * row_h;
            int rhi = (r == g_xls.cur_r);
            draw_bevel_box(gx + 1, ry, rh_w, row_h, rhi ? 0x00D8ECDFu : C_FACE, 0);
            char rl[16]; snprintf(rl, sizeof(rl), "%d", r + 1);
            draw_text_bold(gx + 8, ry + 4, rl, rhi ? 0x001D6F42u : C_INK, 0);
            for (int col_i = 0; col_i < XLS_COLS; col_i++) {
                int cx = gx + 1 + rh_w + col_i * col_w;
                int cw_cur = (col_i == XLS_COLS - 1) ? (gx + gw - 1 - cx) : col_w;
                int active_cell = (r == g_xls.cur_r && col_i == g_xls.cur_c);
                fill_rect(cx, ry, cw_cur, row_h, active_cell ? 0x00F0FAF4u : C_WHITE);
                draw_rect_outline(cx, ry, cw_cur, row_h, 0x00D0D6DCu);
                const char* txt = g_xls.val[r][col_i];
                if (txt[0]) {
                    int max_ch = (cw_cur - 8) / 7;
                    if (max_ch < 3) max_ch = 3;
                    if (max_ch > 46) max_ch = 46;
                    char clip[48];
                    snprintf(clip, sizeof(clip), "%.*s", max_ch, txt);
                    uint32_t tc = (txt[0] == '#') ? C_RED : (g_xls.raw[r][col_i][0] == '=' ? 0x001D6F42u : C_INK);
                    draw_text(cx + 4, ry + 4, clip, tc, 0);
                }
                if (active_cell) {
                    draw_rect_outline(cx, ry, cw_cur, row_h, 0x001D6F42u);
                    draw_rect_outline(cx + 1, ry + 1, cw_cur - 2, row_h - 2, 0x001D6F42u);
                }
            }
        }
        char xst[64]; snprintf(xst, sizeof(xst), "%.46s", g_xls.status);
        draw_text(wx + 14, wy + wh - 30, xst, C_NAVY, 0);
        draw_button(wx + ww - 300, wy + wh - 36, 106, 26, "\321\356\365\360. \352\340\352...");
        draw_button(wx + ww - 188, wy + wh - 36, 84, 26, "\317\345\367\340\362\374");
        draw_button(wx + ww - 98, wy + wh - 36, 86, 26, "\307\340\352\360\373\362\374");
    } else if (app == APP_PRINTER) {
        pthread_mutex_lock(&g_prn_mtx);
        uint32_t hcol = g_prn_busy ? C_BLUE : ((g_prn_cups_ok && g_prn_drv_ok && g_prn_usb_ok) ? C_GREEN : (g_prn_cups_ok ? C_NAVY : 0x009C6810u));
        fill_rect(wx + 16, wy + 36, ww - 32, 46, hcol);
        draw_text_bold(wx + 26, wy + 42, "\317\320\310\315\322\305\320 \310 \321\312\300\315\305\320 - Panasonic KX-MB1500 (CUPS / mccgdi)", C_WHITE, 0);
        char ps_top[128];
        snprintf(ps_top, sizeof(ps_top), "CUPS: %s  |  \304\360\340\351\342\345\360 mccgdi: %s  |  USB: %s  |  \307\340\344\340\355\350\351: %d",
                 g_prn_cups_ok ? "OK" : "\342\373\352\353", g_prn_drv_ok ? "OK" : "\355\345\362",
                 g_prn_usb_ok ? "\357\356\344\352\353." : "\355\345\362", g_prn_jobs);
        draw_text(wx + 26, wy + 62, ps_top, C_LIGHT, 0);

        /* Action Toolbar (2 rows of 3 clear buttons) */
        draw_button(wx + 16,  wy + 90, 198, 28, "\315\340\351\362\350 \350 \355\340\361\362\360\356\350\362\374");
        draw_button(wx + 222, wy + 90, 200, 28, "\323\361\362\340\355\356\342\350\362\374 mccgdi");
        draw_button(wx + 430, wy + 90, 204, 28, "\321\352\340\367\340\362\374 \344\360\340\351\342\345\360");

        draw_button(wx + 16,  wy + 124, 198, 28, "\317\360\356\341\355\340\377 \357\345\367\340\362\374 A4");
        draw_button(wx + 222, wy + 124, 200, 28, "\321\352\340\355\350\360\356\342\340\362\374 (SANE)");
        draw_button(wx + 430, wy + 124, 204, 28, "\316\367\350\361\362\350\362\374 \356\367\345\360\345\344\374");

        /* Devices & CUPS Queues List */
        int bh = wh - 252; if (bh < 96) bh = 96;
        draw_bevel_box(wx + 16, wy + 160, ww - 32, bh, C_WHITE, 1);
        if (g_prn_cnt == 0) {
            draw_text(wx + 26, wy + 176, "USB-\357\360\350\355\362\345\360 \355\345 \355\340\351\344\345\355. \317\356\344\352\353\376\367\350\362\345 KX-MB1500 \350 \342\352\353\376\367\350\362\345 \357\350\362\340\355\350\345.", C_MUTED, 0);
            draw_text(wx + 26, wy + 200, "\304\353\377 \357\345\367\340\362\350 \357\356\353\356\346\350\362\345 \340\360\365\350\342 mccgdi-*.tar.gz \342 C:\\Zagruzki \350\353\350 \355\340 \364\353\345\370\352\363", C_INK, 0);
            draw_text(wx + 26, wy + 220, "\350 \355\340\346\354\350\362\345 \253\323\361\362\340\355\356\342\350\362\374 mccgdi\273. \317\345\367\340\362\374 \350\347 Chromium \360\340\341\356\362\340\345\362 \357\356 Ctrl+P.", C_INK, 0);
        } else {
            int max_r = (bh - 12) / 24; if (max_r < 3) max_r = 3;
            for (int r = 0; r < g_prn_cnt && r < max_r; r++) {
                int ry = wy + 168 + r * 24;
                fill_rect(wx + 24, ry, 58, 17, g_prn_rows[r].is_queue ? C_GREEN : C_BLUE);
                draw_text_bold(wx + 28, ry + 1, g_prn_rows[r].is_queue ? "CUPS" : "USB", C_WHITE, 0);
                char line[128];
                snprintf(line, sizeof(line), "%.26s  -  %.48s", g_prn_rows[r].id, g_prn_rows[r].desc);
                draw_text(wx + 90, ry + 1, line, C_INK, 0);
            }
        }

        /* Status Bar */
        int sy = wy + wh - 84;
        draw_bevel_box(wx + 16, sy, ww - 32, 36, 0x00F4F7FCu, 1);
        char st_c[104]; snprintf(st_c, sizeof(st_c), "%.82s", g_prn_status);
        draw_text_bold(wx + 24, sy + 10, st_c, g_prn_busy ? C_BLUE : C_NAVY, 0);
        pthread_mutex_unlock(&g_prn_mtx);

        draw_button(wx + 16,      wy + wh - 40, 124, 28, "\316\341\355\356\342\350\362\374");
        draw_button(wx + ww - 102, wy + wh - 40, 86,  28, "\307\340\352\360\373\362\374");
    } else if (app == APP_STORE) {
        pthread_mutex_lock(&g_store_mtx);
        fill_rect(wx + 16, wy + 36, ww - 32, 46, g_store_busy ? C_BLUE : C_NAVY);
        draw_text_bold(wx + 26, wy + 42, "\314\300\303\300\307\310\315 \317\320\316\303\320\300\314\314, .DEB \310 \316\301\315\316\302\313\305\315\310\337 KOS27 v20.5", C_WHITE, 0);
        draw_text(wx + 26, wy + 62, "\323\361\362\340\355\356\342\352\340 \361\356\364\362\340 Debian 12 \342 \356\344\350\355 \352\353\350\352 (\347\340\357\363\361\352 \341\345\347\356\357\340\361\355\356 \357\356\344 kosuser)", C_LIGHT, 0);

        draw_button(wx + 16,  wy + 90, 134, 28, "\323\361\362\340\355\356\342\350\362\374");
        draw_button(wx + 156, wy + 90, 118, 28, "\307\340\357\363\361\362\350\362\374");
        draw_button(wx + 280, wy + 90, 102, 28, "\323\344\340\353\350\362\374");
        draw_button(wx + 388, wy + 90, 126, 28, "\317\356\361\362\340\342\350\362\374 .deb");
        draw_button(wx + 520, wy + 90, 126, 28, "\316\341\355\356\342\350\362\374 \316\321");

        int bh = wh - 216; if (bh < 100) bh = 100;
        draw_bevel_box(wx + 16, wy + 126, ww - 32, bh, C_WHITE, 1);
        int vis = (bh - 10) / 24; if (vis < 4) vis = 4;
        if (g_store_scroll > g_store_cnt - vis) g_store_scroll = g_store_cnt - vis;
        if (g_store_scroll < 0) g_store_scroll = 0;
        for (int r = 0; r < vis && (g_store_scroll + r) < g_store_cnt; r++) {
            int idx = g_store_scroll + r;
            int ry = wy + 132 + r * 24;
            int sel = (idx == g_store_sel);
            if (sel) fill_rect(wx + 19, ry - 2, ww - 38, 22, C_NAVY);
            StoreItem* it = &g_store_items[idx];
            fill_rect(wx + 24, ry, 76, 17, it->installed ? C_GREEN : C_MUTED);
            draw_text_bold(wx + 28, ry + 1, it->installed ? "\323\321\322\300\315\316\302." : "\304\316\321\322\323\317\315\316", C_WHITE, 0);
            draw_text_bold(wx + 108, ry + 1, it->title, sel ? C_WHITE : C_INK, 0);
            char dc[52]; snprintf(dc, sizeof(dc), "%.40s", it->desc);
            draw_text(wx + 312, ry + 1, dc, sel ? C_YELLOW : C_MUTED, 0);
        }

        int sy = wy + wh - 82;
        draw_bevel_box(wx + 16, sy, ww - 32, 34, 0x00F4F7FCu, 1);
        char st_c[100]; snprintf(st_c, sizeof(st_c), "%.82s", g_store_status);
        draw_text_bold(wx + 24, sy + 9, st_c, g_store_busy ? C_BLUE : C_NAVY, 0);
        pthread_mutex_unlock(&g_store_mtx);

        draw_button(wx + 16,       wy + wh - 40, 124, 28, "\316\341\355\356\342\350\362\374");
        draw_button(wx + ww - 102, wy + wh - 40, 86,  28, "\307\340\352\360\373\362\374");
    }
}

static void draw_cursor(void) {
    if (g_headless) {
        for (int r=0;r<16;r++) for (int col=0;col<12;col++) {
            if (CURSOR_BMP[r][col]=='K') put_px(g_cur_x+col,g_cur_y+r,C_BLACK);
            else if (CURSOR_BMP[r][col]=='W') put_px(g_cur_x+col,g_cur_y+r,C_WHITE);
        }
    }
}

#include "kos27_setup98.h"
#include "kos27_boot7.h"

static void render_all(void) {
    if (g_in_sleep) return;

    /* Fullscreen PowerPoint F5 Slideshow! */
    if (g_ppt.presenting) {
        ppt_draw_slide(0, 0, g_scr_w, g_scr_h - 30, &g_ppt.slides[g_ppt.cur], 1, -1);
        fill_rect(0, g_scr_h - 30, g_scr_w, 30, C_FACE);
        char bar[160]; snprintf(bar, sizeof(bar), "\317\356\352\340\347 \361\353\340\351\344\356\342  |  \321\353\340\351\344 %d \350\347 %d  |  \317\360\356\341\345\353 / \312\353\350\352 - \344\340\353\345\345, \321\362\360\345\353\352\340 \342\353\345\342\356 - \355\340\347\340\344, Esc - \342\373\365\356\344", g_ppt.cur + 1, g_ppt.cnt);
        draw_text(14, g_scr_h - 22, bar, C_INK, 0);
        draw_cursor(); fb_present(0); fb_stamp_cursor_hw(g_cur_x, g_cur_y); return;
    }

    if (g_in_setup) { setup98_render(); return; }

    int top_app = wm_top_visible();
    int max_z = -1;
    for (int i = g_zcnt - 1; i >= 0; i--) {
        int a = g_zorder[i];
        if (g_wins[a].open && !g_wins[a].minimized && g_wins[a].maximized &&
            g_wins[a].x <= 0 && g_wins[a].y <= 0 && g_wins[a].w >= g_scr_w && g_wins[a].h >= g_scr_h - 32) {
            max_z = i;
            break;
        }
    }
    if (max_z < 0) {
        draw_wp_rect(0, 0, g_scr_w, g_scr_h - 32, g_wallpaper);
        draw_desktop_all_icons(top_app);
    }
    int start_i = (max_z >= 0) ? max_z : 0;
    for (int i = start_i; i < g_zcnt; i++) {
        int a = g_zorder[i];
        if (g_wins[a].open && !g_wins[a].minimized) draw_single_window(a, a == top_app);
    }

    /* Taskbar + Multi-Window Tabs + Tray ([VPN] | [Wi-Fi] | [Bat %] | [Sun] | [Vol] | [\320\323\321] | [Clock]) */
    int ty = g_scr_h - 32; fill_rect(0, ty, g_scr_w, 32, C_FACE); fill_rect(0, ty, g_scr_w, 1, C_WHITE);
    draw_bevel_box(4, ty+4, 84, 24, C_FACE, g_start_open);
    fill_rect(11,ty+9,5,5,C_BRED); fill_rect(17,ty+9,5,5,C_BGREEN); fill_rect(11,ty+15,5,5,C_BLUE); fill_rect(17,ty+15,5,5,C_YELLOW);
    draw_text_bold(30, ty+8, "\317\363\361\352", C_INK, 0);

    int tr_w = 468, tr_x = g_scr_w - tr_w - 14;
    int open_cnt = 0; for (int a = 0; a < APP_COUNT; a++) if (g_wins[a].open) open_cnt++;
    int ext_active = 0; for (int xi = 0; xi < g_xwin_cnt; xi++) if (g_xwins[xi].active) ext_active = 1;
    int total_tabs = open_cnt + g_xwin_cnt;
    if (total_tabs > 0 && tr_x > 140) {
        int avail = tr_x - 102;
        int max_fit = avail / 58; if (max_fit < 1) max_fit = 1;
        int need_ovf = (total_tabs > max_fit);
        int tab_area = need_ovf ? (avail - 30) : avail;
        int per_page = need_ovf ? (tab_area / 62) : total_tabs;
        if (per_page < 1) per_page = 1;
        int pages = (total_tabs + per_page - 1) / per_page;
        if (g_tb_page >= pages) g_tb_page = 0;
        if (g_tb_page < 0) g_tb_page = 0;
        int tb_start_i = g_tb_page * per_page;
        int show_n = total_tabs - tb_start_i; if (show_n > per_page) show_n = per_page;
        int tw = (tab_area / (show_n > 0 ? show_n : 1)) - 4; if (tw > 156) tw = 156; if (tw < 54) tw = 54;
        int max_ch = (tw - 18) / 7; if (max_ch < 4) max_ch = 4; if (max_ch > 18) max_ch = 18;
        int tx = 96, idx_t = 0;
        for (int a = 0; a < APP_COUNT; a++) {
            if (!g_wins[a].open) continue;
            if (idx_t >= tb_start_i && idx_t < tb_start_i + show_n && tx + tw <= 96 + tab_area) {
                int act = (a == top_app && !ext_active);
                draw_bevel_box(tx, ty+4, tw, 24, act ? C_LIGHT : C_FACE, act);
                char lbl[24]; snprintf(lbl, sizeof(lbl), "%.*s", max_ch, APP_TITLES[a]);
                draw_text_bold(tx + 8, ty + 8, lbl, act ? C_NAVY : (g_wins[a].minimized ? C_MUTED : C_INK), 0);
                tx += tw + 4;
            }
            idx_t++;
        }
        for (int xi = 0; xi < g_xwin_cnt; xi++) {
            if (idx_t >= tb_start_i && idx_t < tb_start_i + show_n && tx + tw <= 96 + tab_area) {
                int act = g_xwins[xi].active;
                draw_bevel_box(tx, ty+4, tw, 24, act ? C_LIGHT : C_FACE, act);
                fill_rect(tx + 6, ty + 10, 6, 12, g_xwins[xi].hidden ? C_DARK : (act ? C_BLUE : C_CYAN));
                char lbl[24]; snprintf(lbl, sizeof(lbl), "%.*s", max_ch > 2 ? max_ch - 2 : 3, g_xwins[xi].title);
                draw_text_bold(tx + 16, ty + 8, lbl, act ? C_NAVY : (g_xwins[xi].hidden ? C_MUTED : C_INK), 0);
                tx += tw + 4;
            }
            idx_t++;
        }
        if (need_ovf) draw_button(tr_x - 30, ty + 4, 26, 24, ">>");
    } else { g_tb_page = 0; }

    draw_bevel_box(tr_x, ty+4, tr_w, 24, C_FACE, 1);
    if (g_gameboost_on) fill_rect(tr_x+2, ty+6, 48, 20, 0x00D84210u);
    draw_text_bold(tr_x+6, ty+8, "BOOST", g_gameboost_on ? C_WHITE : C_MUTED, 0);
    fill_rect(tr_x+52, ty+7, 1, 18, C_DARK);
    draw_rect_outline(tr_x+58, ty+10, 14, 10, C_INK); fill_rect(tr_x+61, ty+8, 6, 2, C_INK); fill_rect(tr_x+63, ty+13, 4, 4, C_BLUE);
    fill_rect(tr_x+80, ty+7, 1, 18, C_DARK);
    if (g_bt_connected) fill_rect(tr_x+82, ty+6, 26, 20, C_BLUE);
    draw_text_bold(tr_x+87, ty+8, "BT", g_bt_connected ? C_WHITE : C_NAVY, 0);
    fill_rect(tr_x+110, ty+7, 1, 18, C_DARK);
    if (g_vpn_connected) fill_rect(tr_x+112, ty+6, 36, 20, C_GREEN);
    draw_text_bold(tr_x+116, ty+8, "VPN", g_vpn_connected ? C_WHITE : C_MUTED, 0);
    fill_rect(tr_x+150, ty+7, 1, 18, C_DARK);
    draw_tray_wifi(tr_x+156, ty+8); fill_rect(tr_x+178, ty+7, 1, 18, C_DARK);
    draw_tray_battery(tr_x+184, ty+8);
    char bp[16]; if (g_bat.pct >= 0) snprintf(bp, sizeof(bp), "%d%%", g_bat.pct); else strcpy(bp, "\321\345\362\374");
    draw_text(tr_x+209, ty+8, bp, C_INK, 0); fill_rect(tr_x+250, ty+7, 1, 18, C_DARK);
    if (g_brt_open) fill_rect(tr_x+252, ty+6, 26, 20, C_LIGHT);
    draw_tray_sun(tr_x+257, ty+8); fill_rect(tr_x+280, ty+7, 1, 18, C_DARK);
    if (g_vol_open) fill_rect(tr_x+282, ty+6, 26, 20, C_LIGHT);
    draw_tray_speaker(tr_x+285, ty+8); fill_rect(tr_x+310, ty+7, 1, 18, C_DARK);
    draw_text_bold(tr_x+317, ty+8, g_kbd_ru ? "\320\323\321" : "ENG", C_NAVY, 0); fill_rect(tr_x+354, ty+7, 1, 18, C_DARK);
    /* Clock + Date (354..468) */
    time_t now = time(NULL); struct tm tmb; struct tm* tm = localtime_r(&now, &tmb);
    char clk[48]; snprintf(clk, sizeof(clk), "%02d:%02d %02d.%02d", tm->tm_hour, tm->tm_min, tm->tm_mday, tm->tm_mon + 1);
    draw_text_bold(tr_x+366, ty+8, clk, C_INK, 1);
    /* Windows 10 "Show Desktop" strip on far right edge */
    draw_bevel_box(g_scr_w - 11, ty+4, 10, 24, C_FACE, 0);

    /* Brief toast banner (thread-safe snapshot) */
    char toast_cp[88] = "";
    pthread_mutex_lock(&g_toast_mtx);
    if (g_toast_msg[0] && now <= g_toast_until) snprintf(toast_cp, sizeof(toast_cp), "%.84s", g_toast_msg);
    pthread_mutex_unlock(&g_toast_mtx);
    if (toast_cp[0]) {
        int tw = text_width(toast_cp, 0) + 32; int tx = g_scr_w - tw - 16, toy = 16;
        draw_soft_shadow(tx, toy, tw, 32); draw_bevel_box(tx, toy, tw, 32, C_NAVY, 0);
        draw_text_bold(tx + 16, toy + 9, toast_cp, C_WHITE, 0);
    }

    if (g_start_open) draw_start_menu();
    if (g_brt_open)   draw_brt_popup();
    if (g_vol_open)   draw_vol_popup();
    draw_av_usb_popup();
    draw_lnk_dialog();
    draw_inp_dialog();
    draw_desktop_context_menu();
    draw_tb_context_menu();
    draw_cursor(); fb_present(0); fb_stamp_cursor_hw(g_cur_x, g_cur_y);
}

/* ---------------- Mouse & Keyboard Handling ---------------- */
static void handle_window_click(int app, int mx, int my, int is_right) {
    if (app < 0 || app >= APP_COUNT) return;
    KosWin* wn = &g_wins[app]; int wx = wn->x, wy = wn->y, ww = wn->w, wh = wn->h;
    if (is_right) { if (app==APP_MINES && in_rect(mx,my,wx+32,wy+78,MN_W*28,MN_H*28)){mines_flag((my-(wy+78))/28,(mx-(wx+32))/28);g_need_redraw=1;} return; }
    if (hit_close_btn(mx,my,wx,wy,ww)) { wm_close(app); return; }
    if (hit_max_btn  (mx,my,wx,wy,ww)) { wm_maximize_toggle(app); return; }
    if (hit_min_btn  (mx,my,wx,wy,ww)) { wm_minimize(app); return; }
    if (!wn->maximized) {
        int rmask = hit_resize_zone(mx, my, wx, wy, ww, wh);
        if (rmask) {
            g_resize_app = app; g_resize_mask = rmask;
            g_resize_sx = mx; g_resize_sy = my;
            g_resize_ox = wx; g_resize_oy = wy;
            g_resize_sw = ww; g_resize_sh = wh;
            g_drag_app = -1;
            return;
        }
    }
    if (hit_titlebar (mx,my,wx,wy,ww)) {
        static int last_tb_app = -1;
        static long long last_tb_ms = 0;
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        long long now_ms = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
        if (last_tb_app == app && (now_ms - last_tb_ms) < 380) {
            last_tb_app = -1;
            wm_maximize_toggle(app);
            return;
        }
        last_tb_app = app; last_tb_ms = now_ms;
        g_drag_app = app; g_drag_ox = mx - g_wins[app].x; g_drag_oy = my - g_wins[app].y; g_drag_sx = mx; g_drag_sy = my; g_drag_moved = 0;
        return;
    }

    if (app == APP_VPN) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-38,88,26)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+16,wy+186,152,30)) { vpn_start_connect(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+176,wy+186,118,30)) { vpn_disconnect(); return; }
        if (in_rect(mx,my,wx+302,wy+186,150,30)) { vpn_load_saved_link(); play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+460,wy+186,124,30)) { pthread_mutex_lock(&g_vpn_mtx); g_vpn_link[0]=0; pthread_mutex_unlock(&g_vpn_mtx); play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+16,wy+wh-38,204,26)) { launch_real_browser("https://www.youtube.com"); return; }
        if (in_rect(mx,my,wx+228,wy+wh-38,152,26)) { launch_happ_app(); return; }
    } else if (app == APP_CAMERA) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-38,88,26)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+18,wy+338,126,28)) { if (g_cam_running) cam_stop(); else cam_start(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+152,wy+338,140,28)) { cam_save_photo_bmp(); g_need_redraw=1; return; }
        int rx = wx + 356, rw = ww - 374;
        if (in_rect(mx,my,rx+12,wy+156,rw-24,32)) { mic_toggle_record(); g_need_redraw=1; return; }
        if (in_rect(mx,my,rx+12,wy+196,rw-24,30)) { mic_play_last(); g_need_redraw=1; return; }
    } else if (app == APP_PPT) {
        if (in_rect(mx,my,wx+12,wy+34,96,26))   { g_ppt.presenting = 1; g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+112,wy+34,78,26))  { ppt_add_slide(0); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+194,wy+34,78,26))  { ppt_add_slide(1); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+276,wy+34,72,26))  { ppt_del_slide(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+352,wy+34,28,26))  { ppt_move_slide(-1); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+384,wy+34,28,26))  { ppt_move_slide(1); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+418,wy+34,118,26)) { g_ppt.slides[g_ppt.cur].theme = (uint8_t)((g_ppt.slides[g_ppt.cur].theme+1)%6); g_ppt.dirty = 1; g_ppt.close_warn = 0; play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+540,wy+34,128,26)) { g_ppt.slides[g_ppt.cur].layout = (uint8_t)((g_ppt.slides[g_ppt.cur].layout+1)%3); g_ppt.dirty = 1; g_ppt.close_warn = 0; play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+672,wy+34,96,26))  { ppt_save_file(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+ww-122,wy+wh-34,108,24)) { inp_dlg_open(INP_SAVEAS_PPT, "\321\356\365\360\340\355\350\362\374 \357\360\345\347\345\355\362\340\366\350\376 \352\340\352...", g_ppt.name[0] ? g_ppt.name : "Prezentaciya.pptx", 0); return; }
        /* Thumbnail sidebar clicks */
        int start_i = (g_ppt.cur >= 6) ? (g_ppt.cur - 5) : 0;
        for (int k = 0; k < 6 && (start_i + k) < g_ppt.cnt; k++)
            if (in_rect(mx, my, wx+16, wy+74+k*66, 114, 56)) { g_ppt.cur = start_i + k; play_sound_async("click"); g_need_redraw=1; return; }
        /* Direct Click-to-Edit on the Slide Canvas! */
        int sx = wx + 146, sy = wy + 68, sw = ww - 160, sh = wh - 150;
        if (in_rect(mx, my, sx, sy, sw, sh)) {
            int ry = my - sy, rx = mx - sx;
            uint8_t ly = g_ppt.slides[g_ppt.cur].layout;
            if (ly == 0) g_ppt.edit_f = (ry < sh/2 - 18) ? 0 : ((ry < sh - 70) ? 1 : 2);
            else if (ly == 1) { if (ry < 52) g_ppt.edit_f = 0; else { int idx = 1 + (ry - 60) / 42; g_ppt.edit_f = idx < 1 ? 1 : (idx > 4 ? 4 : idx); } }
            else { if (ry < 52) g_ppt.edit_f = 0; else { int right = (rx > sw / 2) ? 2 : 0; int row = (ry > 125) ? 1 : 0; g_ppt.edit_f = 1 + right + row; } }
            play_sound_async("click"); g_need_redraw = 1; return;
        }
    } else if (app == APP_BT) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-40,88,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+ww-170,wy+44,146,28)) { bt_start_scan(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+16,wy+wh-40,126,28)) { bt_start_op(0); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+148,wy+wh-40,114,28)) { bt_start_op(1); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+268,wy+wh-40,100,28)) { bt_start_op(2); g_need_redraw=1; return; }
        for (int i=0;i<g_bt_cnt&&i<8;i++) if (in_rect(mx,my,wx+19,wy+100+i*24,ww-38,22)) { g_bt_sel=i; g_need_redraw=1; return; }
    } else if (app == APP_WIFI) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-40,88,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+ww-166,wy+42,148,26)) { wifi_start_scan(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+418,wy+320,156,28)) { wifi_start_connect(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+16,wy+wh-40,148,28)) { open_app(APP_VPN); return; }
        for (int i=0;i<g_wifi_cnt&&i<8;i++) if (in_rect(mx,my,wx+19,wy+90+i*24,ww-38,22)) { g_wifi_sel=i; g_need_redraw=1; return; }
    } else if (app == APP_BATTERY) {
        if (in_rect(mx,my,wx+ww-106,wy+wh-40,84,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+22,wy+wh-40,120,28)) { battery_poll(); play_sound_async("ding"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+150,wy+wh-40,130,28)) { do_sleep(); return; }
    } else if (app == APP_SETTINGS) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-42,84,28)) { wm_close(app); return; }
        for (int i=0;i<6;i++) if (in_rect(mx,my,wx+20+(i%3)*182,wy+56+(i/3)*50,174,44)) { g_wallpaper=i; if (!g_headless) (void)config_save(); g_need_redraw=1; return; }
        for (int i=0;i<5;i++) if (in_rect(mx,my,wx+20+i*110,wy+184,100,26)) { g_mouse_sens=i; if (!g_headless) (void)config_save(); play_sound_async("click"); g_need_redraw=1; return; }
        static const int bp[5]={20,40,60,80,100};
        for (int i=0;i<5;i++) if (in_rect(mx,my,wx+20+i*110,wy+240,100,26)) { g_brightness=bp[i]; backlight_apply(); if (!g_headless) (void)config_save(); play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+20,wy+282,260,28)) { g_ui_sounds=!g_ui_sounds; if (!g_headless) (void)config_save(); if (g_ui_sounds) play_sound_async_ex("click", 1); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+292,wy+282,122,28)) { play_sound_async_ex("notify", 1); return; }
        if (in_rect(mx,my,wx+420,wy+282,140,28)) { open_app(APP_DISPLAY); return; }
        if (in_rect(mx,my,wx+20,wy+wh-42,174,28)) { strcpy(g_settings_msg, config_save()?"\315\340\361\362\360\356\351\352\350 \361\356\365\360\340\355\345\355\373!":"\316\370\350\341\352\340 \347\340\357\350\361\350."); play_sound_async("notify"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+202,wy+wh-42,166,28)) { open_app(APP_DIAG); return; }
    } else if (app == APP_MYPC) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-42,84,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+ww-142,wy+116,114,28)) { fm_select_drive(-1); open_app(APP_FILEMGR); return; }
        if (in_rect(mx,my,wx+20,wy+wh-42,178,28)) { open_app(APP_DIAG); return; }
        if (in_rect(mx,my,wx+204,wy+wh-42,130,28)) { sys_poll_stats(); ext_drives_scan(); play_sound_async("ding"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+340,wy+wh-42,128,28)) { open_app(APP_TASKMGR); return; }
    } else if (app == APP_MINES) {
        if (in_rect(mx,my,wx+110,wy+38,102,26)) { g_mines.flag_mode=!g_mines.flag_mode; g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+220,wy+38,104,26)) { mines_new(); play_sound_async("ding"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+32,wy+78,MN_W*28,MN_H*28)) { int r=(my-(wy+78))/28, c=(mx-(wx+32))/28; if (g_mines.flag_mode) mines_flag(r,c); else mines_open(r,c); g_need_redraw=1; }
    } else if (app == APP_SNAKE) {
        if (in_rect(mx,my,wx+236,wy+36,86,26)) { g_snake.spd=(g_snake.spd+1)%3; g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+328,wy+36,78,26)) { g_snake.paused=!g_snake.paused; g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+412,wy+36,86,26)) { snake_new(); play_sound_async("ding"); g_need_redraw=1; return; }
    } else if (app == APP_IE) {
        if (in_rect(mx,my,wx+12,wy+36,128,26)) { strcpy(g_br_url,"wiki:Windows_95"); browser_go(g_br_url); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+146,wy+36,118,26)) { strcpy(g_br_url,"wiki:\312\356\361\354\356\361"); browser_go(g_br_url); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+270,wy+36,120,26)) { open_app(APP_VPN); return; }
        if (in_rect(mx,my,wx+ww-82,wy+70,70,26)) { browser_go(g_br_url); g_need_redraw=1; return; }
    } else if (app == APP_NOTEPAD) {
        if (in_rect(mx,my,wx+ww-100,wy+wh-40,86,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+14,wy+wh-40,94,28)) { notepad_save(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+112,wy+wh-40,106,28)) {
            char cur_cp[80]; utf8_to_cp1251(g_note_file, cur_cp, (int)sizeof(cur_cp));
            if (is_office_ext(cur_cp) || is_archive_ext(cur_cp)) {
                char* d = strrchr(cur_cp, '.'); if (d) *d = 0;
                strncat(cur_cp, ".txt", sizeof(cur_cp) - strlen(cur_cp) - 1);
            }
            inp_dlg_open(INP_SAVEAS_NOTEPAD, "\321\356\365\360\340\355\350\362\374 \344\356\352\363\354\345\355\362 \352\340\352...", cur_cp, 0); return;
        }
        if (in_rect(mx,my,wx+222,wy+wh-40,84,28)) { if (!g_note_readonly) notepad_save(); char np[320]; snprintf(np, sizeof(np), "%.175s/%.120s", g_note_dir, g_note_file); prn_print_file(np); g_need_redraw=1; return; }
        if (in_rect(mx, my, wx+14, wy+36, ww-28, wh-112)) {
            int max_c = (ww - 46) / 8; if (max_c < 20) max_c = 20;
            int tgt_r = g_note_scroll + (my - (wy + 44)) / 18; if (tgt_r < 0) tgt_r = 0;
            int tgt_c = (mx - (wx + 22) + 4) / 8; if (tgt_c < 0) tgt_c = 0;
            int r = 0, col = 0, best = g_note_len;
            for (int i = 0; i <= g_note_len; i++) {
                if (r == tgt_r && col >= tgt_c) { best = i; break; }
                if (r > tgt_r) { best = i > 0 ? (i - 1) : 0; break; }
                if (i == g_note_len) { best = g_note_len; break; }
                uint8_t ch = (uint8_t)g_note_buf[i];
                if (ch == '\n') { if (r == tgt_r) { best = i; break; } r++; col = 0; }
                else if (ch >= 32 && ++col >= max_c) { r++; col = 0; }
            }
            g_note_cur = best; g_note_sel_all = 0; g_need_redraw = 1; return;
        }
    } else if (app == APP_PAINT) {
        if (in_rect(mx,my,wx+ww-100,wy+wh-40,86,28)) { wm_close(app); return; }
        for (int i=0;i<16;i++) if (in_rect(mx,my,wx+14+(i%2)*28,wy+38+(i/2)*28,24,24)) { g_paint_col=ICON_PAL32[i]; g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+14,wy+wh-40,60,28)) g_paint_sz=2; else if (in_rect(mx,my,wx+80,wy+wh-40,60,28)) g_paint_sz=5;
        else if (in_rect(mx,my,wx+148,wy+wh-40,96,28)) { paint_clear(); g_need_redraw=1; }
        else if (in_rect(mx,my,wx+250,wy+wh-40,108,28)) { paint_save_bmp(); g_need_redraw=1; }
        else if (in_rect(mx,my,wx+80,wy+38,PAINT_W,PAINT_H)) { g_paint_drawing = 1; paint_stamp(mx-(wx+80),my-(wy+38)); g_need_redraw=1; }
    } else if (app == APP_CALC) {
        static const char K[5][4]={{'C','E','N','/'},{'7','8','9','*'},{'4','5','6','-'},{'1','2','3','+'},{'0','.','=','='}};
        for (int r=0;r<5;r++) for (int c=0;c<4;c++) if (in_rect(mx,my,wx+18+c*67,wy+92+r*48,60,40)) { calc_press(K[r][c]); g_need_redraw=1; return; }
    } else if (app == APP_FILEMGR) {
        if (in_rect(mx,my,wx+ww-54,wy+wh-42,38,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+16,wy+34,66,26)) { fm_select_drive(-1); fm_refresh(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+86,wy+34,88,26)) { fm_select_drive(-2); fm_refresh(); g_need_redraw=1; return; }
        pthread_mutex_lock(&g_ext_mtx);
        int ext_n = g_ext_cnt < 3 ? g_ext_cnt : 3;
        pthread_mutex_unlock(&g_ext_mtx);
        for (int d=0;d<ext_n;d++) if (in_rect(mx,my,wx+178+d*74,wy+34,70,26)) { fm_select_drive(d); fm_refresh(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+ww-106,wy+34,90,26)) {
            if (g_fm_drive_idx >= 0) { ext_drive_eject(g_fm_drive_idx); fm_select_drive(-1); }
            else ext_drives_scan();
            fm_refresh(); g_need_redraw=1; return;
        }
        if (in_rect(mx,my,wx+16,wy+wh-42,60,28))  { fm_open_selected(); return; }
        if (in_rect(mx,my,wx+80,wy+wh-42,36,28))  { fm_go_up(); return; }
        if (in_rect(mx,my,wx+120,wy+wh-42,62,28)) { fm_new_txt_file(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+186,wy+wh-42,68,28)) { fm_new_folder(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+258,wy+wh-42,58,28) && g_fm_ecnt > 0 && g_fm_sel < g_fm_ecnt) {
            const char* rnm = g_fm_entries[g_fm_sel].raw_name[0] ? g_fm_entries[g_fm_sel].raw_name : g_fm_entries[g_fm_sel].name;
            char fp[320]; snprintf(fp, sizeof(fp), "%.175s/%.126s", g_fm_cur_dir, rnm);
            kosrar_pack_item(fp, g_fm_entries[g_fm_sel].name, g_fm_cur_dir);
            open_app(APP_KOSRAR);
            return;
        }
        if (in_rect(mx,my,wx+320,wy+wh-42,64,28)) { fm_copy_selected(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+388,wy+wh-42,64,28)) { fm_paste_here(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+456,wy+wh-42,60,28)) { fm_delete_selected_to_trash(); g_need_redraw=1; return; }
        int fm_vis = (wh - 188) / 22; if (fm_vis < 4) fm_vis = 4;
        for (int r = 0; r < fm_vis && (g_fm_scroll + r) < g_fm_ecnt; r++) {
            if (in_rect(mx, my, wx+19, wy+96+r*22, ww-38, 20)) {
                static int last_fm_i = -1; static long long last_fm_ms = 0;
                int hit_i = g_fm_scroll + r;
                struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
                long long nms = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
                if (g_fm_sel == hit_i && last_fm_i == hit_i && (nms - last_fm_ms) < 420) {
                    last_fm_i = -1; fm_open_selected();
                } else {
                    g_fm_sel = hit_i; last_fm_i = hit_i; last_fm_ms = nms;
                    play_sound_async("click"); g_need_redraw = 1;
                }
                return;
            }
        }
    } else if (app == APP_TRASH) {
        if (in_rect(mx,my,wx+ww-102,wy+wh-42,84,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+18,wy+wh-42,114,28)) { trash_restore_sel(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+138,wy+wh-42,128,28)) { trash_empty_all(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+272,wy+wh-42,92,28)) { trash_delete_sel(); g_need_redraw=1; return; }
        int tr_vis = (wh - 176) / 22; if (tr_vis < 4) tr_vis = 4; for (int r=0;r<tr_vis&&(g_trash_scroll+r)<g_trash_cnt;r++) if (in_rect(mx,my,wx+21,wy+86+r*22,ww-42,20)) { g_trash_sel=g_trash_scroll+r; g_need_redraw=1; return; }
    } else if (app == APP_TASKMGR) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-40,86,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+294,wy+wh-40,102,28)) { sys_poll_stats(); if (g_x11_mode && !g_headless) x11_refresh_clients(); play_sound_async("click"); g_need_redraw=1; return; }
        int tm_int = 0; for (int k = 0; k < APP_COUNT; k++) if (g_wins[k].open) tm_int++;
        int tm_tot = tm_int + g_xwin_cnt;
        if (g_tm_sel >= tm_tot) g_tm_sel = tm_tot > 0 ? (tm_tot - 1) : 0;
        int tm_vis = (wh - 270) / 22; if (tm_vis < 4) tm_vis = 4;
        if (g_tm_scroll > tm_tot - tm_vis) g_tm_scroll = tm_tot - tm_vis;
        if (g_tm_scroll < 0) g_tm_scroll = 0;
        for (int r = 0; r < tm_vis && (g_tm_scroll + r) < tm_tot; r++) {
            if (in_rect(mx, my, wx+21, wy+212+r*22, ww-42, 20)) {
                static int last_tm_i = -1; static long long last_tm_ms = 0;
                int hit_i = g_tm_scroll + r;
                struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
                long long nms = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
                if (g_tm_sel == hit_i && last_tm_i == hit_i && (nms - last_tm_ms) < 420) {
                    last_tm_i = -1;
                    if (hit_i < tm_int) { int ii = 0; for (int a = 0; a < APP_COUNT; a++) { if (!g_wins[a].open) continue; if (ii++ == hit_i) { wm_focus(a); g_need_redraw = 1; break; } } }
                    else if ((hit_i - tm_int) < g_xwin_cnt) { x11_xwin_activate(g_xwins[hit_i - tm_int].xid); play_sound_async("click"); g_need_redraw = 1; }
                } else { g_tm_sel = hit_i; last_tm_i = hit_i; last_tm_ms = nms; play_sound_async("click"); g_need_redraw = 1; }
                return;
            }
        }
        int chosen_int = -1, chosen_ext = -1;
        if (g_tm_sel >= 0 && g_tm_sel < tm_int) {
            int idx_i = 0;
            for (int a = 0; a < APP_COUNT; a++) { if (!g_wins[a].open) continue; if (idx_i == g_tm_sel) { chosen_int = a; break; } idx_i++; }
        } else if (g_tm_sel >= tm_int && (g_tm_sel - tm_int) < g_xwin_cnt) {
            chosen_ext = g_tm_sel - tm_int;
        }
        if (in_rect(mx,my,wx+18,wy+wh-40,134,28)) {
            if (chosen_int >= 0) { wm_focus(chosen_int); g_need_redraw = 1; return; }
            if (chosen_ext >= 0) { x11_xwin_activate(g_xwins[chosen_ext].xid); play_sound_async("click"); g_need_redraw = 1; return; }
        }
        if (in_rect(mx,my,wx+158,wy+wh-40,130,28)) {
            if (chosen_int >= 0) { wm_close(chosen_int); return; }
            if (chosen_ext >= 0) {
                x11_xwin_close(g_xwins[chosen_ext].xid, g_xwins[chosen_ext].pid, 1);
                play_sound_async("click");
                g_need_redraw = 1; return;
            }
        }
    } else if (app == APP_MEDIA) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-42,88,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+16,wy+wh-42,118,28)) { media_play_selected(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+140,wy+wh-42,96,28)) { media_stop(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+242,wy+wh-42,114,28)) { ext_drives_scan(); media_refresh(); play_sound_async("click"); g_need_redraw=1; return; }
        int md_vis = (wh - 196) / 22; if (md_vis < 4) md_vis = 4;
        for (int r = 0; r < md_vis && (g_med_scroll + r) < g_med_cnt; r++) {
            if (in_rect(mx, my, wx+19, wy+98+r*22, ww-38, 20)) {
                static int last_md_i = -1; static long long last_md_ms = 0;
                int hit_i = g_med_scroll + r;
                struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
                long long nms = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
                if (g_med_sel == hit_i && last_md_i == hit_i && (nms - last_md_ms) < 420) { last_md_i = -1; media_play_selected(); g_need_redraw = 1; }
                else { g_med_sel = hit_i; last_md_i = hit_i; last_md_ms = nms; play_sound_async("click"); g_need_redraw = 1; }
                return;
            }
        }
    } else if (app == APP_INSTALLER) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-42,88,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+16,wy+wh-42,198,28)) { inst_start_install(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+222,wy+wh-42,118,28)) { do_reboot(); return; }
        for (int i=0;i<g_inst_cnt&&i<6;i++) if (in_rect(mx,my,wx+19,wy+122+i*24,ww-38,22)) { g_inst_sel=i; g_inst_confirm=0; g_need_redraw=1; return; }
    } else if (app == APP_DISPLAY) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-40,88,28)) { wm_close(app); return; }
        for (int i = 0; i < 4; i++) if (in_rect(mx,my,wx+16+i*148,wy+214,142,26)) { g_disp_mode = i; play_sound_async("click"); g_need_redraw=1; return; }
        for (int i = 0; i < 6; i++) if (in_rect(mx,my,wx+16+(i%3)*198,wy+266+(i/3)*30,190,26)) { g_disp_res = i; play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+16,wy+350,286,26))  { disp_switch_audio_quick(0); return; }
        if (in_rect(mx,my,wx+314,wy+350,286,26)) { disp_switch_audio_quick(1); return; }
        if (in_rect(mx,my,wx+16,wy+wh-40,150,28))  { disp_apply_now(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+174,wy+wh-40,150,28)) { disp_scan_ports(); play_sound_async("click"); g_need_redraw=1; return; }
    } else if (app == APP_KOSRAR) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-42,88,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+16,wy+94,128,26))  { kosrar_extract_to(g_fm_cur_dir); return; }
        if (in_rect(mx,my,wx+150,wy+94,126,26)) { char dl[180]; snprintf(dl,sizeof(dl),"%s/Zagruzki",KOS_DRIVE_C); kosrar_extract_to(dl); return; }
        if (in_rect(mx,my,wx+282,wy+94,128,26)) { kosrar_open_selected(); return; }
        if (in_rect(mx,my,wx+416,wy+94,86,26))  { kosrar_test_archive(); return; }
        if (in_rect(mx,my,wx+508,wy+94,116,26)) { open_app(APP_FILEMGR); return; }
        if (in_rect(mx,my,wx+16,wy+wh-42,86,28))  { pthread_mutex_lock(&g_rar_mtx); if (g_rar_scroll > 0) g_rar_scroll -= 5; if (g_rar_scroll < 0) g_rar_scroll = 0; pthread_mutex_unlock(&g_rar_mtx); g_need_redraw=1; return; }
        int rar_vis = (wh - 224) / 21; if (rar_vis < 5) rar_vis = 5;
        if (in_rect(mx,my,wx+108,wy+wh-42,86,28)) { pthread_mutex_lock(&g_rar_mtx); if (g_rar_scroll + rar_vis < g_rar_cnt) g_rar_scroll += 5; pthread_mutex_unlock(&g_rar_mtx); g_need_redraw=1; return; }
        pthread_mutex_lock(&g_rar_mtx);
        for (int r = 0; r < rar_vis && (g_rar_scroll + r) < g_rar_cnt; r++) {
            if (in_rect(mx,my,wx+19,wy+134+r*21,ww-38,20)) {
                static int last_rr_i = -1; static long long last_rr_ms = 0;
                int hit_i = g_rar_scroll + r;
                struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
                long long nms = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
                int dbl = (g_rar_sel == hit_i && last_rr_i == hit_i && (nms - last_rr_ms) < 420);
                g_rar_sel = hit_i;
                pthread_mutex_unlock(&g_rar_mtx);
                if (dbl) { last_rr_i = -1; kosrar_open_selected(); }
                else { last_rr_i = hit_i; last_rr_ms = nms; play_sound_async("click"); g_need_redraw = 1; }
                return;
            }
        }
        pthread_mutex_unlock(&g_rar_mtx);
    } else if (app == APP_DIAG) {
        if (in_rect(mx,my,wx+ww-96,wy+wh-40,80,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+16,wy+wh-40,134,28))  { diag_start(0); return; }
        if (in_rect(mx,my,wx+156,wy+wh-40,144,28)) { diag_start(1); return; }
        if (in_rect(mx,my,wx+306,wy+wh-40,134,28)) { diag_save_report(); return; }
        if (in_rect(mx,my,wx+446,wy+wh-40,56,28))  { pthread_mutex_lock(&g_diag_mtx); if (g_diag_scroll > 0) g_diag_scroll -= 4; if (g_diag_scroll < 0) g_diag_scroll = 0; pthread_mutex_unlock(&g_diag_mtx); g_need_redraw=1; return; }
        int dg_vis = (wh - 196) / 23; if (dg_vis < 5) dg_vis = 5;
        if (in_rect(mx,my,wx+506,wy+wh-40,52,28))  { pthread_mutex_lock(&g_diag_mtx); if (g_diag_scroll + dg_vis < g_diag_cnt) g_diag_scroll += 4; pthread_mutex_unlock(&g_diag_mtx); g_need_redraw=1; return; }
        pthread_mutex_lock(&g_diag_mtx);
        for (int r = 0; r < dg_vis && (g_diag_scroll + r) < g_diag_cnt; r++) {
            if (in_rect(mx,my,wx+19,wy+94+r*23,ww-38,21)) { g_diag_sel = g_diag_scroll + r; pthread_mutex_unlock(&g_diag_mtx); play_sound_async("click"); g_need_redraw=1; return; }
        }
        pthread_mutex_unlock(&g_diag_mtx);
    } else if (app == APP_AV) {
        if (in_rect(mx,my,wx+ww-100,wy+wh-40,84,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+ww-192,wy+88,86,24))    { av_save_vt_key(); return; }
        if (in_rect(mx,my,wx+ww-102,wy+88,86,24))    { launch_real_browser("https://www.virustotal.com/gui/my-apikey"); return; }
        if (in_rect(mx,my,wx+16,wy+118,128,24)) {
            char mnt[96] = "", lbl[48] = "";
            pthread_mutex_lock(&g_ext_mtx);
            if (g_ext_cnt > 0) {
                snprintf(mnt, sizeof(mnt), "%.90s", g_ext_drives[0].mount);
                snprintf(lbl, sizeof(lbl), "USB %c: (%.24s)", g_ext_drives[0].letter, g_ext_drives[0].label);
            }
            pthread_mutex_unlock(&g_ext_mtx);
            if (mnt[0]) av_start_scan(mnt, lbl);
            else { ext_drives_scan(); show_toast("\302\361\362\340\342\374\362\345 USB-\364\353\345\370\352\363 (D:/E:)", 3); play_sound_async("error"); }
            return;
        }
        if (in_rect(mx,my,wx+150,wy+118,134,24)) {
            char dl[180]; snprintf(dl, sizeof(dl), "%s/Zagruzki", KOS_DRIVE_C);
            av_start_scan(dl, "C:\\Zagruzki");
            return;
        }
        if (in_rect(mx,my,wx+290,wy+118,136,24)) { av_open_selected_in_vt(); return; }
        if (in_rect(mx,my,wx+432,wy+118,130,24)) {
            pthread_mutex_lock(&g_av_mtx); int b = g_av_busy; pthread_mutex_unlock(&g_av_mtx);
            if (b) av_cancel_scan(); else av_quarantine_selected();
            return;
        }
        if (in_rect(mx,my,wx+16,wy+wh-40,134,28)) {
            char tgt[180] = "", tlbl[64] = "";
            pthread_mutex_lock(&g_av_mtx);
            snprintf(tgt, sizeof(tgt), "%.176s", g_av_target_dir);
            snprintf(tlbl, sizeof(tlbl), "%.60s", g_av_target_lbl);
            pthread_mutex_unlock(&g_av_mtx);
            if (!tgt[0]) { snprintf(tgt, sizeof(tgt), "%s/Zagruzki", KOS_DRIVE_C); strcpy(tlbl, "C:\\Zagruzki"); }
            av_start_scan(tgt, tlbl);
            return;
        }
        if (in_rect(mx,my,wx+156,wy+wh-40,126,28)) { av_cancel_scan(); return; }
        if (in_rect(mx,my,wx+288,wy+wh-40,62,28))  { pthread_mutex_lock(&g_av_mtx); if (g_av_scroll > 0) g_av_scroll -= 4; if (g_av_scroll < 0) g_av_scroll = 0; pthread_mutex_unlock(&g_av_mtx); g_need_redraw=1; return; }
        int av_vis = (wh - 246) / 22; if (av_vis < 4) av_vis = 4;
        if (in_rect(mx,my,wx+356,wy+wh-40,62,28))  { pthread_mutex_lock(&g_av_mtx); if (g_av_scroll + av_vis < g_av_cnt) g_av_scroll += 4; pthread_mutex_unlock(&g_av_mtx); g_need_redraw=1; return; }
        pthread_mutex_lock(&g_av_mtx);
        for (int r = 0; r < av_vis && (g_av_scroll + r) < g_av_cnt; r++) {
            if (in_rect(mx,my,wx+19,wy+152+r*22,ww-38,20)) { g_av_sel = g_av_scroll + r; pthread_mutex_unlock(&g_av_mtx); play_sound_async("click"); g_need_redraw=1; return; }
        }
        pthread_mutex_unlock(&g_av_mtx);
    } else if (app == APP_EXCEL) {
        if (in_rect(mx, my, wx + ww - 98, wy + wh - 36, 86, 26)) { wm_close(app); return; }
        if (in_rect(mx, my, wx + ww - 300, wy + wh - 36, 106, 26)) { inp_dlg_open(INP_SAVEAS_EXCEL, "\321\356\365\360\340\355\350\362\374 \362\340\341\353\350\366\363 Excel \352\340\352...", g_xls.name[0] ? g_xls.name : "Tablica.xlsx", 0); return; }
        if (in_rect(mx, my, wx + ww - 188, wy + wh - 36, 84, 26)) { if (xls_save_file()) prn_print_file(g_xls.path); g_need_redraw = 1; return; }
        if (in_rect(mx, my, wx + 18,  wy + 38, 74, 24)) { xls_new_blank(); g_need_redraw = 1; return; }
        if (in_rect(mx, my, wx + 96,  wy + 38, 98, 24)) { xls_save_file(); desk_refresh(); g_need_redraw = 1; return; }
        if (in_rect(mx, my, wx + 198, wy + 38, 66, 24)) { xls_insert_auto_func("SUM"); g_need_redraw = 1; return; }
        if (in_rect(mx, my, wx + 268, wy + 38, 66, 24)) { xls_insert_auto_func("AVG"); g_need_redraw = 1; return; }
        if (in_rect(mx, my, wx + 338, wy + 38, 86, 24)) { g_xls.raw[g_xls.cur_r][g_xls.cur_c][0] = 0; g_xls.dirty = 1; g_xls.close_warn = 0; xls_recalc(); play_sound_async("click"); g_need_redraw = 1; return; }
        if (in_rect(mx, my, wx + 428, wy + 38, 68, 24)) { xls_load_demo(); play_sound_async("click"); g_need_redraw = 1; return; }
        int gx = wx + 12, gy = wy + 100, gw = ww - 24, gh = wh - 144;
        if (gh < 120) gh = 120;
        int rh_w = 34, ch_h = 22, row_h = 22;
        int col_w = (gw - rh_w) / XLS_COLS; if (col_w < 54) col_w = 54;
        int vis_rows = (gh - ch_h) / row_h; if (vis_rows < 4) vis_rows = 4; if (vis_rows > XLS_ROWS) vis_rows = XLS_ROWS;
        if (in_rect(mx, my, gx + 1 + rh_w, gy + 1 + ch_h, gw - rh_w - 2, vis_rows * row_h)) {
            int nc = (mx - (gx + 1 + rh_w)) / col_w;
            int nr = g_xls.scroll_r + (my - (gy + 1 + ch_h)) / row_h;
            if (nc < 0) nc = 0;
            if (nc >= XLS_COLS) nc = XLS_COLS - 1;
            if (nr < 0) nr = 0;
            if (nr >= XLS_ROWS) nr = XLS_ROWS - 1;
            g_xls.cur_r = nr; g_xls.cur_c = nc;
            play_sound_async("click"); g_need_redraw = 1; return;
        }
    } else if (app == APP_PRINTER) {
        if (in_rect(mx, my, wx + ww - 102, wy + wh - 40, 86, 28)) { wm_close(app); return; }
        if (in_rect(mx, my, wx + 16, wy + wh - 40, 124, 28))      { prn_refresh(); play_sound_async("click"); return; }
        if (in_rect(mx, my, wx + 16,  wy + 90, 198, 28))  { prn_run_action("auto-setup", NULL, "\317\356\350\361\352 USB-\357\360\350\355\362\345\360\340 \350 \355\340\361\362\360\356\351\352\340 CUPS..."); return; }
        if (in_rect(mx, my, wx + 222, wy + 90, 200, 28))  { prn_run_action("install-driver", "auto", "\317\356\350\361\352 \350 \363\361\362\340\355\356\342\352\340 \344\360\340\351\342\345\360\340 mccgdi (KX-MB1500)..."); return; }
        if (in_rect(mx, my, wx + 430, wy + 90, 204, 28))  { launch_real_browser("https://panasonic.net/cns/pcc/support/fax/common/table/linuxdriver.html"); return; }
        if (in_rect(mx, my, wx + 16,  wy + 124, 198, 28)) { prn_run_action("test-page", NULL, "\324\356\360\354\350\360\356\342\340\355\350\345 \350 \357\345\367\340\362\374 \357\360\356\341\355\356\351 \361\362\360\340\355\350\366\373 A4..."); return; }
        if (in_rect(mx, my, wx + 222, wy + 124, 200, 28)) { prn_run_action("scan", NULL, "\321\352\340\355\350\360\356\342\340\355\350\345 \361\362\360\340\355\350\366\373 \342 C:\\Zagruzki..."); return; }
        if (in_rect(mx, my, wx + 430, wy + 124, 204, 28)) { prn_run_action("cancel-all", NULL, "\316\367\350\361\362\352\340 \356\367\345\360\345\344\350 \357\345\367\340\362\350 CUPS..."); return; }
    } else if (app == APP_STORE) {
        if (in_rect(mx, my, wx + ww - 102, wy + wh - 40, 86, 28)) { wm_close(app); return; }
        if (in_rect(mx, my, wx + 16, wy + wh - 40, 124, 28))      { store_refresh(); play_sound_async("click"); return; }
        if (in_rect(mx, my, wx + 16,  wy + 90, 134, 28)) {
            char pk[40] = "";
            pthread_mutex_lock(&g_store_mtx);
            if (g_store_cnt > 0 && g_store_sel < g_store_cnt) snprintf(pk, sizeof(pk), "%.38s", g_store_items[g_store_sel].pkg);
            pthread_mutex_unlock(&g_store_mtx);
            if (pk[0]) store_run_action("install", pk, "\323\361\362\340\355\356\342\352\340 \357\340\352\345\362\340 \350\347 \360\345\357\356\347\350\362\356\360\350\377 Debian...");
            return;
        }
        if (in_rect(mx, my, wx + 156, wy + 90, 118, 28)) {
            char bn[36] = ""; int inst = 0;
            pthread_mutex_lock(&g_store_mtx);
            if (g_store_cnt > 0 && g_store_sel < g_store_cnt) {
                snprintf(bn, sizeof(bn), "%.34s", g_store_items[g_store_sel].bin);
                inst = g_store_items[g_store_sel].installed;
            }
            pthread_mutex_unlock(&g_store_mtx);
            if (inst && bn[0]) {
                if (!g_headless && !g_x11_mode) {
                    show_toast("\307\340\357\363\361\352 \357\360\356\343\360\340\354\354 \350\347 \354\340\343\340\347\350\355\340 \344\356\361\362\363\357\345\355 \362\356\353\374\352\356 \342 X11.", 3); play_sound_async("error");
                } else {
                    if (!g_headless) {
                        char* av[] = { "/usr/local/bin/kos27-xapp.sh", "app", bn, NULL };
                        spawn_detached(av);
                    }
                    show_toast("\307\340\357\363\361\352 \357\360\356\343\360\340\354\354\373 \342 \356\352\355\345 (kosuser)...", 3); play_sound_async("ding");
                }
            } else {
                show_toast("\321\355\340\367\340\353\340 \363\361\362\340\355\356\342\350\362\345 \342\373\341\360\340\355\355\363\376 \357\360\356\343\360\340\354\354\363.", 3); play_sound_async("error");
            }
            return;
        }
        if (in_rect(mx, my, wx + 280, wy + 90, 102, 28)) {
            char pk[40] = "";
            pthread_mutex_lock(&g_store_mtx);
            if (g_store_cnt > 0 && g_store_sel < g_store_cnt) snprintf(pk, sizeof(pk), "%.38s", g_store_items[g_store_sel].pkg);
            pthread_mutex_unlock(&g_store_mtx);
            if (pk[0]) store_run_action("remove", pk, "\323\344\340\353\345\355\350\345 \342\373\341\360\340\355\355\356\343\356 \357\340\352\345\362\340...");
            return;
        }
        if (in_rect(mx, my, wx + 388, wy + 90, 126, 28)) { store_install_found_deb(); return; }
        if (in_rect(mx, my, wx + 520, wy + 90, 126, 28)) { store_run_action("update-os", NULL, "\316\341\355\356\342\353\345\355\350\345 \341\345\347\356\357\340\361\355\356\361\362\350 Debian 12..."); return; }
        int vis = (wh - 226) / 24; if (vis < 4) vis = 4;
        pthread_mutex_lock(&g_store_mtx);
        for (int r = 0; r < vis && (g_store_scroll + r) < g_store_cnt; r++) {
            if (in_rect(mx, my, wx + 19, wy + 130 + r * 24, ww - 38, 22)) {
                g_store_sel = g_store_scroll + r; pthread_mutex_unlock(&g_store_mtx);
                play_sound_async("click"); g_need_redraw = 1; return;
            }
        }
        pthread_mutex_unlock(&g_store_mtx);
    } else if (in_rect(mx,my,wx+ww-104,wy+wh-40,86,28)) { wm_close(app); }
}

static void handle_click(int mx, int my, int is_right) {
    if (g_ppt.presenting) { if (g_ppt.cur + 1 < g_ppt.cnt) g_ppt.cur++; else g_ppt.presenting = 0; g_need_redraw = 1; return; }
    if (g_in_setup) { if (!is_right) setup98_handle_click(mx, my); return; }
    {
        pthread_mutex_lock(&g_av_mtx);
        int avp = g_av_prompt_open;
        pthread_mutex_unlock(&g_av_mtx);
        if (avp) {
            if (is_right) { pthread_mutex_lock(&g_av_mtx); g_av_prompt_open = 0; pthread_mutex_unlock(&g_av_mtx); g_need_redraw = 1; return; }
            int ax, ay, aw, ah; av_usb_popup_rect(&ax, &ay, &aw, &ah);
            if (in_rect(mx, my, ax + 18, ay + ah - 42, 214, 28)) {
                char mnt[96] = "", lbl[56] = "";
                pthread_mutex_lock(&g_av_mtx); g_av_prompt_open = 0;
                snprintf(mnt, sizeof(mnt), "%.90s", g_av_prompt_mount);
                snprintf(lbl, sizeof(lbl), "USB %c: (%.28s)", g_av_prompt_letter, g_av_prompt_label);
                pthread_mutex_unlock(&g_av_mtx);
                open_app(APP_AV); if (mnt[0]) av_start_scan(mnt, lbl); return;
            }
            if (in_rect(mx, my, ax + 242, ay + ah - 42, 118, 28)) {
                pthread_mutex_lock(&g_av_mtx); g_av_prompt_open = 0; pthread_mutex_unlock(&g_av_mtx);
                play_sound_async("click"); g_need_redraw = 1; return;
            }
            if (in_rect(mx, my, ax + aw - 110, ay + ah - 42, 92, 28)) {
                char tgt_dev[36] = "";
                pthread_mutex_lock(&g_av_mtx); g_av_prompt_open = 0; snprintf(tgt_dev, sizeof(tgt_dev), "%.32s", g_av_prompt_dev); pthread_mutex_unlock(&g_av_mtx);
                int drv_i = 0;
                pthread_mutex_lock(&g_ext_mtx);
                for (int d = 0; d < g_ext_cnt; d++) if (tgt_dev[0] && strcmp(g_ext_drives[d].dev, tgt_dev) == 0) { drv_i = d; break; }
                pthread_mutex_unlock(&g_ext_mtx);
                fm_select_drive(drv_i); open_app(APP_FILEMGR); return;
            }
            if (in_rect(mx, my, ax, ay, aw, ah)) return;
        }
    }
    if (inp_dlg_handle_click(mx, my, is_right)) return;
    if (lnk_dlg_handle_click(mx, my, is_right)) return;
    if (tb_ctx_handle_click(mx, my, is_right)) return;
    if (ctx_handle_click(mx, my, is_right)) return;
    if (g_brt_open) {
        if (is_right) { g_brt_open = 0; g_need_redraw = 1; return; }
        int bx,by,bw,bh; brt_popup_rect(&bx,&by,&bw,&bh);
        if (in_rect(mx,my,bx,by,bw,bh)) {
            int sx=bx+14, sw=bw-28;
            if (in_rect(mx,my,sx,by+38,sw,18)) { g_brightness=((mx-sx)*100)/sw; backlight_apply(); play_sound_async("click"); }
            else if (in_rect(mx,my,bx+14,by+68,50,24)) { g_brightness-=10; backlight_apply(); play_sound_async("click"); }
            else if (in_rect(mx,my,bx+70,by+68,54,24)) { g_brightness=80; backlight_apply(); play_sound_async("click"); }
            else if (in_rect(mx,my,bx+130,by+68,50,24)) { g_brightness+=10; backlight_apply(); play_sound_async("click"); }
            else if (in_rect(mx,my,bx+14,by+100,bw-28,26)) { g_night_light=!g_night_light; g_fb_full_dirty=1; play_sound_async("click"); }
            g_need_redraw=1; return;
        }
        g_brt_open=0; g_need_redraw=1; return;
    }
    if (g_vol_open) {
        if (is_right) { g_vol_open = 0; g_need_redraw = 1; return; }
        int vx,vy,vw,vh; vol_popup_rect(&vx,&vy,&vw,&vh);
        if (in_rect(mx,my,vx,vy,vw,vh)) {
            int sx=vx+14, sw=vw-28;
            if (in_rect(mx,my,sx,vy+38,sw,18)) { g_volume_pct=((mx-sx)*100)/sw; g_sound_muted=0; audio_apply_volume(); play_sound_async("ding"); }
            else if (in_rect(mx,my,vx+14,vy+66,46,24)) { g_volume_pct=g_volume_pct>=10?g_volume_pct-10:0; g_sound_muted=0; audio_apply_volume(); play_sound_async("ding"); }
            else if (in_rect(mx,my,vx+66,vy+66,62,24)) { play_sound_async_ex("notify", 1); }
            else if (in_rect(mx,my,vx+134,vy+66,46,24)) { g_volume_pct=g_volume_pct<=90?g_volume_pct+10:100; g_sound_muted=0; audio_apply_volume(); play_sound_async("ding"); }
            else if (in_rect(mx,my,vx+14,vy+100,vw-28,26)) { g_sound_muted=!g_sound_muted; audio_apply_volume(); }
            g_need_redraw=1; return;
        }
        g_vol_open=0; g_need_redraw=1; return;
    }
    int ty = g_scr_h - 32;
    if (!is_right && in_rect(mx,my,4,ty+4,84,24)) {
        if (g_start_open) sm_close();
        else {
            g_start_open=1; g_start_sel=-1; g_start_cat=-1; g_start_sub_sel=-1;
            if (g_x11_mode && !g_headless) x11_iconify_overlapping(SM_X, sm_y(), SM_W + SM_SUB_W, sm_h());
        }
        g_vol_open=0; g_brt_open=0; g_ctx_open=0; g_ctx_sub=0;
        play_sound_async("click"); g_need_redraw=1; return;
    }
    if (g_start_open) {
        if (is_right) { sm_close(); g_need_redraw = 1; return; }
        /* Check open cascading category submenu first */
        if (g_start_cat >= 0 && g_start_cat < SM_CNT && SM_ITEMS[g_start_cat].sub_idx >= 0) {
            int sx, sy, sw, sh;
            sm_sub_rect(g_start_cat, &sx, &sy, &sw, &sh);
            if (in_rect(mx, my, sx, sy, sw, sh)) {
                int sub_i = SM_ITEMS[g_start_cat].sub_idx;
                int k = (my - (sy + 5)) / SM_SUB_RH;
                if (k >= 0 && k < SM_SUBS[sub_i].cnt) {
                    int target_app = SM_SUBS[sub_i].items[k].app_id;
                    sm_close();
                    open_app(target_app);
                    return;
                }
                return;
            }
        }
        int y=sm_y(), h=sm_h();
        if (in_rect(mx,my,SM_X,y,SM_W,h)) {
            int py=y+h-SM_PWR_H;
            if (in_rect(mx,my,SM_X+32,py+7,52,26))  { sm_close(); do_sleep(); return; }
            if (in_rect(mx,my,SM_X+88,py+7,86,26))  { sm_close(); do_reboot(); return; }
            if (in_rect(mx,my,SM_X+178,py+7,68,26)) { sm_close(); do_poweroff(); return; }
            for (int i=0;i<SM_CNT;i++) {
                if (in_rect(mx,my,SM_X+28,sm_item_y(i),SM_W-32,SM_ROW_H)) {
                    if (SM_ITEMS[i].sub_idx >= 0) {
                        g_start_sel = i;
                        g_start_cat = (g_start_cat == i) ? -1 : i;
                        g_start_sub_sel = -1;
                        play_sound_async("click"); g_need_redraw = 1;
                    } else {
                        int target_app = SM_ITEMS[i].app_id;
                        sm_close();
                        open_app(target_app);
                    }
                    return;
                }
            }
            return;
        }
        sm_close(); g_need_redraw=1; return;
    }
    if (my >= ty) {
        int tr_w = 468, tr_x = g_scr_w - tr_w - 14;
        if (!is_right && mx >= g_scr_w - 12) { show_desktop_toggle(); return; }
        if (!is_right && mx >= tr_x) {
            if (in_rect(mx,my,tr_x,      ty+4,52,24))  { gameboost_toggle(); return; }
            if (in_rect(mx,my,tr_x+52,   ty+4,28,24))  { open_app(ACT_SCREENSHOT); return; }
            if (in_rect(mx,my,tr_x+80,   ty+4,30,24))  { open_app(APP_BT); return; }
            if (in_rect(mx,my,tr_x+110,  ty+4,40,24))  { open_app(APP_VPN); return; }
            if (in_rect(mx,my,tr_x+150,  ty+4,28,24))  { open_app(APP_WIFI); return; }
            if (in_rect(mx,my,tr_x+178,  ty+4,72,24))  { open_app(APP_BATTERY); return; }
            if (in_rect(mx,my,tr_x+250,  ty+4,30,24))  { g_brt_open=!g_brt_open; g_vol_open=0; sm_close(); if (g_brt_open && g_x11_mode && !g_headless) { int px,py,pw,ph; brt_popup_rect(&px,&py,&pw,&ph); x11_iconify_overlapping(px,py,pw,ph); } play_sound_async("click"); g_need_redraw=1; return; }
            if (in_rect(mx,my,tr_x+280,  ty+4,30,24))  { g_vol_open=!g_vol_open; g_brt_open=0; sm_close(); if (g_vol_open && g_x11_mode && !g_headless) { int px,py,pw,ph; vol_popup_rect(&px,&py,&pw,&ph); x11_iconify_overlapping(px,py,pw,ph); } play_sound_async("click"); g_need_redraw=1; return; }
            if (in_rect(mx,my,tr_x+310,  ty+4,44,24))  { g_kbd_ru=!g_kbd_ru; if (g_x11_mode) x11_set_xkb_group(g_kbd_ru); play_sound_async("click"); g_need_redraw=1; return; }
            if (in_rect(mx,my,tr_x+354,  ty+4,114,24)) { open_app(APP_CALENDAR); return; }
            return;
        }
        int open_cnt=0; for (int a=0;a<APP_COUNT;a++) if (g_wins[a].open) open_cnt++;
        int total_tabs = open_cnt + g_xwin_cnt;
        if (total_tabs > 0 && mx >= 96 && mx < tr_x) {
            int avail = tr_x - 102;
            int max_fit = avail / 58; if (max_fit < 1) max_fit = 1;
            int need_ovf = (total_tabs > max_fit);
            int tab_area = need_ovf ? (avail - 30) : avail;
            int per_page = need_ovf ? (tab_area / 62) : total_tabs;
            if (per_page < 1) per_page = 1;
            int pages = (total_tabs + per_page - 1) / per_page;
            if (need_ovf && !is_right && in_rect(mx, my, tr_x - 30, ty + 4, 26, 24)) {
                g_tb_page = (g_tb_page + 1) % pages;
                play_sound_async("click"); g_need_redraw = 1; return;
            }
            if (g_tb_page >= pages) g_tb_page = 0;
            int tb_start_i = g_tb_page * per_page;
            int show_n = total_tabs - tb_start_i; if (show_n > per_page) show_n = per_page;
            int tw = (tab_area / (show_n > 0 ? show_n : 1)) - 4; if (tw > 156) tw = 156; if (tw < 54) tw = 54;
            int tx = 96, idx_t = 0, top = wm_top_visible();
            for (int a=0;a<APP_COUNT;a++) {
                if (!g_wins[a].open) continue;
                if (idx_t >= tb_start_i && idx_t < tb_start_i + show_n && tx + tw <= 96 + tab_area) {
                    if (in_rect(mx,my,tx,ty+4,tw,24)) {
                        if (is_right) { tb_ctx_open_at(mx, 2, a); return; }
                        int obscured = (g_x11_mode && !g_headless && !g_wins[a].minimized &&
                                        x11_rect_overlaps_ext(g_wins[a].x, g_wins[a].y, g_wins[a].w, g_wins[a].h));
                        if (a == top && !obscured) wm_minimize(a);
                        else { wm_focus(a); play_sound_async("click"); g_need_redraw=1; }
                        return;
                    }
                    tx += tw + 4;
                }
                idx_t++;
            }
            for (int xi=0; xi<g_xwin_cnt; xi++) {
                if (idx_t >= tb_start_i && idx_t < tb_start_i + show_n && tx + tw <= 96 + tab_area) {
                    if (in_rect(mx,my,tx,ty+4,tw,24)) {
                        if (is_right) { tb_ctx_open_at(mx, 3, xi); return; }
                        if (g_xwins[xi].active && !g_xwins[xi].hidden) x11_xwin_iconify(g_xwins[xi].xid);
                        else x11_xwin_activate(g_xwins[xi].xid);
                        play_sound_async("click"); g_need_redraw = 1; return;
                    }
                    tx += tw + 4;
                }
                idx_t++;
            }
        }
        if (is_right) { tb_ctx_open_at(mx, 1, -1); return; }
        return;
    }
    for (int i = g_zcnt - 1; i >= 0; i--) {
        int app = g_zorder[i]; if (!g_wins[app].open || g_wins[app].minimized) continue;
        KosWin* wn = &g_wins[app];
        int pad = wn->maximized ? 0 : 6;
        if (in_rect(mx, my, wn->x - pad, wn->y - pad, wn->w + pad * 2, wn->h + pad * 2)) {
            wm_focus(app); g_need_redraw = 1; handle_window_click(app, mx, my, is_right); return;
        }
    }
    int total_di = 3 + g_desk_cnt;
    int hit_di = -1;
    for (int i = 0; i < total_di; i++) {
        int ix, iy; desk_icon_pos(i, &ix, &iy);
        if (in_rect(mx, my, ix - 26, iy - 4, 84, 62)) { hit_di = i; break; }
    }
    if (is_right) {
        if (my < ty) ctx_open_at(mx, my, hit_di);
        return;
    }
    if (hit_di >= 0) {
        static int last_di = -1;
        static long long last_dms = 0;
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        long long nms = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
        if (g_desk_sel == hit_di && last_di == hit_di && (nms - last_dms) < 450) {
            last_di = -1;
            if (hit_di < 3) open_app(hit_di);
            else desk_open_user_item(hit_di - 3);
        } else {
            g_desk_sel = hit_di; last_di = hit_di; last_dms = nms;
            g_desk_drag_idx = hit_di; g_desk_drag_active = 0;
            g_desk_drag_sx = mx; g_desk_drag_sy = my;
            g_desk_drag_cx = mx; g_desk_drag_cy = my;
            play_sound_async("click"); g_need_redraw = 1;
        }
        return;
    }
    if (g_desk_sel >= 0) { g_desk_sel = -1; g_need_redraw = 1; }
}

/* Mouse Wheel & Two-Finger Touchpad Scrolling across ALL scrollable windows! */
static void handle_wheel(int dir) {
    if (g_in_setup || g_inp_mode || g_lnk_dlg_open || g_ctx_open || g_tb_ctx_open || g_start_open) return;
    /* Windows 10 convenience: scroll mouse wheel directly over Volume / Brightness tray icons! */
    if (g_cur_y >= g_scr_h - 32) {
        int tr_x = g_scr_w - 468 - 14;
        if (g_cur_x >= tr_x + 280 && g_cur_x < tr_x + 310) {
            g_volume_pct += (dir < 0) ? 5 : -5;
            if (g_volume_pct < 0) g_volume_pct = 0;
            if (g_volume_pct > 100) g_volume_pct = 100;
            g_sound_muted = 0; audio_apply_volume(); g_need_redraw = 1; return;
        }
        if (g_cur_x >= tr_x + 250 && g_cur_x < tr_x + 280) {
            g_brightness += (dir < 0) ? 10 : -10;
            backlight_apply(); g_need_redraw = 1; return;
        }
        return;
    }
    int top = wm_top_visible();
    if (top < 0) return;
    int step = dir > 0 ? 3 : -3;
    if (top == APP_EXCEL) {
        g_xls.scroll_r += step;
        if (g_xls.scroll_r < 0) g_xls.scroll_r = 0;
        if (g_xls.scroll_r > XLS_ROWS - 4) g_xls.scroll_r = XLS_ROWS - 4;
        g_need_redraw = 1;
    } else if (top == APP_FILEMGR) {
        g_fm_scroll += step;
        if (g_fm_scroll < 0) g_fm_scroll = 0;
        g_need_redraw = 1;
    } else if (top == APP_NOTEPAD) {
        g_note_scroll += step;
        if (g_note_scroll < 0) g_note_scroll = 0;
        g_need_redraw = 1;
    } else if (top == APP_TASKMGR) {
        g_tm_scroll += step; if (g_tm_scroll < 0) g_tm_scroll = 0; g_need_redraw = 1;
    } else if (top == APP_MEDIA) {
        g_med_scroll += step; if (g_med_scroll < 0) g_med_scroll = 0; g_need_redraw = 1;
    } else if (top == APP_TRASH) {
        g_trash_scroll += step;
        if (g_trash_scroll < 0) g_trash_scroll = 0;
        g_need_redraw = 1;
    } else if (top == APP_DIAG) {
        pthread_mutex_lock(&g_diag_mtx);
        g_diag_scroll += step; if (g_diag_scroll < 0) g_diag_scroll = 0;
        pthread_mutex_unlock(&g_diag_mtx);
        g_need_redraw = 1;
    } else if (top == APP_AV) {
        pthread_mutex_lock(&g_av_mtx);
        g_av_scroll += step; if (g_av_scroll < 0) g_av_scroll = 0;
        pthread_mutex_unlock(&g_av_mtx);
        g_need_redraw = 1;
    } else if (top == APP_KOSRAR) {
        pthread_mutex_lock(&g_rar_mtx);
        g_rar_scroll += step; if (g_rar_scroll < 0) g_rar_scroll = 0;
        pthread_mutex_unlock(&g_rar_mtx);
        g_need_redraw = 1;
    } else if (top == APP_IE) {
        pthread_mutex_lock(&g_br_mtx);
        g_br_scroll += step; if (g_br_scroll < 0) g_br_scroll = 0;
        if (g_br_scroll > g_br_lcnt - 4) g_br_scroll = g_br_lcnt > 4 ? (g_br_lcnt - 4) : 0;
        pthread_mutex_unlock(&g_br_mtx);
        g_need_redraw = 1;
    } else if (top == APP_STORE) {
        pthread_mutex_lock(&g_store_mtx);
        g_store_scroll += step; if (g_store_scroll < 0) g_store_scroll = 0;
        pthread_mutex_unlock(&g_store_mtx);
        g_need_redraw = 1;
    }
}

static const uint8_t EV_EN_N[64] = {0,27,'1','2','3','4','5','6','7','8','9','0','-','=','\b','\t','q','w','e','r','t','y','u','i','o','p','[',']','\n',0,'a','s','d','f','g','h','j','k','l',';','\'','`',0,'\\','z','x','c','v','b','n','m',',','.','/',0,'*',0,' '};
static const uint8_t EV_EN_S[64] = {0,27,'!','@','#','$','%','^','&','*','(',')','_','+','\b','\t','Q','W','E','R','T','Y','U','I','O','P','{','}','\n',0,'A','S','D','F','G','H','J','K','L',':','"','~',0,'|','Z','X','C','V','B','N','M','<','>','?',0,'*',0,' '};
static const uint8_t EV_RU_N[64] = {0,27,'1','2','3','4','5','6','7','8','9','0','-','=','\b','\t',0xE9,0xF6,0xF3,0xEA,0xE5,0xED,0xE3,0xF8,0xF9,0xE7,0xF5,0xFA,'\n',0,0xF4,0xFB,0xE2,0xE0,0xEF,0xF0,0xEE,0xEB,0xE4,0xE6,0xFD,0xB8,0,'\\',0xFF,0xF7,0xF1,0xEC,0xE8,0xF2,0xFC,0xE1,0xFE,'.',0,'*',0,' '};
static const uint8_t EV_RU_S[64] = {0,27,'!','"',0xB9,';','%',':','?','*','(',')','_','+','\b','\t',0xC9,0xD6,0xD3,0xCA,0xC5,0xCD,0xC3,0xD8,0xD9,0xC7,0xD5,0xDA,'\n',0,0xD4,0xDB,0xC2,0xC0,0xCF,0xD0,0xCE,0xCB,0xC4,0xC6,0xDD,0xA8,0,'/',0xDF,0xD7,0xD1,0xCC,0xC8,0xD2,0xDC,0xC1,0xDE,',',0,'*',0,' '};

static void append_str_capped(char* dst, size_t maxn, const char* add) {
    size_t dl = strlen(dst), al = strlen(add);
    if (dl + al >= maxn) al = (maxn > dl + 1) ? (maxn - dl - 1) : 0;
    if (al > 0) { memcpy(dst + dl, add, al); dst[dl + al] = 0; }
}

static int g_capslock_on = 0, g_super_down = 0;

static void clipboard_sync_from_x11(void) {
    if (!g_x11_mode || g_headless) return;
    FILE* cp_f = popen("timeout 0.6 xclip -o -selection clipboard 2>/dev/null", "re");
    if (cp_f) {
        char xb[4096] = "";
        size_t nr = fread(xb, 1, sizeof(xb) - 1, cp_f);
        pclose(cp_f);
        if (nr > 0) {
            xb[nr] = 0;
            size_t cw = 0; for (size_t cr = 0; cr < nr; cr++) if (xb[cr] != '\r') xb[cw++] = xb[cr];
            while (cw > 0 && xb[cw-1] == '\n') cw--;
            xb[cw] = 0;
            if (cw > 0) utf8_to_cp1251(xb, g_clipboard, (int)sizeof(g_clipboard));
        }
    }
}

static uint8_t evkey_to_char(int code, int shift, int use_ru) {
    switch (code) {
        case KEY_KP0: return '0'; case KEY_KP1: return '1'; case KEY_KP2: return '2';
        case KEY_KP3: return '3'; case KEY_KP4: return '4'; case KEY_KP5: return '5';
        case KEY_KP6: return '6'; case KEY_KP7: return '7'; case KEY_KP8: return '8';
        case KEY_KP9: return '9'; case KEY_KPDOT: return '.'; case KEY_KPPLUS: return '+';
        case KEY_KPMINUS: return '-'; case KEY_KPASTERISK: return '*'; case KEY_KPSLASH: return '/';
        case KEY_KPENTER: return '\n';
        default: break;
    }
    if (code <= 0 || code >= 64) return 0;
    uint8_t base = use_ru ? EV_RU_N[code] : EV_EN_N[code];
    int is_letter = (base >= 'a' && base <= 'z') || (base >= 0xE0) || (base == 0xB8);
    int eff_shift = is_letter ? (shift ^ g_capslock_on) : shift;
    return use_ru ? (eff_shift ? EV_RU_S[code] : EV_RU_N[code])
                  : (eff_shift ? EV_EN_S[code] : EV_EN_N[code]);
}

static void xls_ensure_cur_visible(void) {
    int gh = g_wins[APP_EXCEL].h - 144; if (gh < 120) gh = 120;
    int vis_rows = (gh - 22) / 22; if (vis_rows < 4) vis_rows = 4; if (vis_rows > XLS_ROWS) vis_rows = XLS_ROWS;
    if (g_xls.cur_r < g_xls.scroll_r) g_xls.scroll_r = g_xls.cur_r;
    if (g_xls.cur_r >= g_xls.scroll_r + vis_rows) g_xls.scroll_r = g_xls.cur_r - vis_rows + 1;
    if (g_xls.scroll_r < 0) g_xls.scroll_r = 0;
    if (g_xls.scroll_r > XLS_ROWS - vis_rows) g_xls.scroll_r = XLS_ROWS - vis_rows;
}

static void handle_evkey(int code, int shift, int alt, int ctrl) {
    if (code == KEY_BRIGHTNESSDOWN) { g_brightness -= 10; backlight_apply(); g_need_redraw = 1; return; }
    if (code == KEY_BRIGHTNESSUP)   { g_brightness += 10; backlight_apply(); g_need_redraw = 1; return; }
    if (code == KEY_VOLUMEDOWN)     { g_volume_pct = g_volume_pct>=10?g_volume_pct-10:0; g_sound_muted=0; audio_apply_volume(); g_need_redraw = 1; return; }
    if (code == KEY_VOLUMEUP)       { g_volume_pct = g_volume_pct<=90?g_volume_pct+10:100; g_sound_muted=0; audio_apply_volume(); g_need_redraw = 1; return; }
    if (code == KEY_MUTE)           { g_sound_muted = !g_sound_muted; audio_apply_volume(); if (g_in_setup) setup98_music_set_muted(g_sound_muted); g_need_redraw = 1; return; }
    if (code == KEY_SYSRQ)          { take_screenshot_bmp(); return; }
    if (g_in_setup) {
        /* Lock down all desktop shortcuts during Windows 98 Setup — ZERO skipping! */
        int use_ru = (g_setup_step == 2 || (g_setup_step == 3 && g_setup_field == 2)) ? 0 : g_kbd_ru;
        uint8_t sch = evkey_to_char(code, shift, use_ru);
        setup98_handle_key(code, sch);
        return;
    }
    if (ctrl && shift && code == KEY_ESC) { open_app(APP_TASKMGR); return; }
    if (code == KEY_SWITCHVIDEOMODE || (ctrl && shift && code == KEY_D)) { open_app(APP_DISPLAY); return; }
    if (ctrl && alt && code == KEY_B) { bsod_trigger_demo(); return; }
    if (ctrl && shift && code == KEY_G) { gameboost_toggle(); return; }
    if (ctrl && shift && code == KEY_H) { open_app(APP_DIAG); return; }

    if (g_ppt.presenting) {
        if (code == KEY_ESC) g_ppt.presenting = 0;
        else if (code == KEY_SPACE || code == KEY_RIGHT || code == KEY_ENTER) { if (g_ppt.cur + 1 < g_ppt.cnt) g_ppt.cur++; else g_ppt.presenting = 0; }
        else if (code == KEY_LEFT && g_ppt.cur > 0) g_ppt.cur--;
        g_need_redraw = 1; return;
    }

    if (code == KEY_LEFTMETA || code == KEY_RIGHTMETA) {
        if (g_start_open) sm_close();
        else {
            g_start_open=1; g_start_sel=-1; g_start_cat=-1; g_start_sub_sel=-1;
            if (g_x11_mode && !g_headless) x11_iconify_overlapping(SM_X, sm_y(), SM_W + SM_SUB_W, sm_h());
        }
        g_vol_open=0; g_brt_open=0; g_ctx_open=0; g_ctx_sub=0; g_tb_ctx_open=0; g_need_redraw=1; return;
    }

    int top = wm_top_visible();
    if (alt && code == KEY_F4 && top >= 0) { wm_close(top); return; }
    if (alt && code == KEY_TAB && g_zcnt >= 2) { wm_focus(g_zorder[0]); play_sound_async("click"); g_need_redraw = 1; return; }
    if (g_super_down) {
        if (code == KEY_D) { show_desktop_toggle(); return; }
        if (code == KEY_E) { open_app(APP_FILEMGR); return; }
        if (code == KEY_R) { open_app(APP_CMD); return; }
        if (code == KEY_L) { do_sleep(); return; }
        if (top >= 0 && code == KEY_LEFT)  { wm_snap_half(top, 0); return; }
        if (top >= 0 && code == KEY_RIGHT) { wm_snap_half(top, 1); return; }
        if (top >= 0 && code == KEY_UP)    { if (!g_wins[top].maximized) wm_maximize_toggle(top); return; }
        if (top >= 0 && code == KEY_DOWN)  { if (g_wins[top].maximized) wm_maximize_toggle(top); else wm_minimize(top); return; }
    }

    if (g_inp_mode) {
        if (ctrl && code == KEY_V) clipboard_sync_from_x11();
        uint8_t ich = evkey_to_char(code, shift, g_kbd_ru);
        if (inp_dlg_handle_key(code, ich, ctrl)) return;
    }
    if (top < 0 && !g_start_open && !g_ctx_open && !g_tb_ctx_open && !g_lnk_dlg_open) {
        if (code == KEY_F5) { desk_refresh(); ext_drives_scan(); trash_refresh(); show_toast("\320\340\341\356\367\350\351 \361\362\356\353 \356\341\355\356\342\353\270\355.", 2); play_sound_async("click"); g_need_redraw = 1; return; }
        if (ctrl && code == KEY_C && g_desk_sel >= 3 && (g_desk_sel - 3) < g_desk_cnt) {
            DeskItem* di = &g_desk_items[g_desk_sel - 3];
            if (di->kind != DK_DIR) {
                snprintf(g_fm_copy_src, sizeof(g_fm_copy_src), "%s/%.126s", KOS_DESKTOP_DIR, di->raw_name);
                snprintf(g_fm_copy_name, sizeof(g_fm_copy_name), "%.126s", di->raw_name);
                show_toast("\324\340\351\353 \361\352\356\357\350\360\356\342\340\355 \342 \341\363\364\345\360.", 2); play_sound_async("click");
            }
            return;
        }
        if (ctrl && code == KEY_V) { desk_paste_clipboard(); g_need_redraw = 1; return; }
        if (g_desk_sel >= 0) {
            if (code == KEY_ENTER) {
                if (g_desk_sel < 3) open_app(g_desk_sel); else desk_open_user_item(g_desk_sel - 3);
                return;
            }
            if (code == KEY_F2 && g_desk_sel >= 3 && (g_desk_sel - 3) < g_desk_cnt) {
                char nm_cp[80]; utf8_to_cp1251(g_desk_items[g_desk_sel - 3].raw_name, nm_cp, (int)sizeof(nm_cp));
                inp_dlg_open(INP_RENAME_DESK, "\317\345\360\345\350\354\345\355\356\342\340\362\374 \364\340\351\353 / \357\340\357\352\363", nm_cp, g_desk_sel - 3);
                return;
            }
            if (code == KEY_DELETE && g_desk_sel >= 3 && (g_desk_sel - 3) < g_desk_cnt) {
                desk_delete_user_item(g_desk_sel - 3);
                return;
            }
        }
    }
    if (code == KEY_ESC) {
        pthread_mutex_lock(&g_av_mtx);
        if (g_av_prompt_open) { g_av_prompt_open=0; pthread_mutex_unlock(&g_av_mtx); g_need_redraw=1; return; }
        pthread_mutex_unlock(&g_av_mtx);
        if (g_ctx_open||g_tb_ctx_open||g_lnk_dlg_open||g_start_open||g_vol_open||g_brt_open) {
            g_ctx_open=0; g_ctx_sub=0; g_tb_ctx_open=0; g_lnk_dlg_open=0; sm_close(); g_vol_open=0; g_brt_open=0;
        } else if (top >= 0 && top != APP_NOTEPAD && top != APP_EXCEL && top != APP_PPT) {
            /* Windows 10 safety: Esc never accidentally discards open Notepad / Excel / PowerPoint (use Alt+F4)! */
            wm_close(top);
        }
        g_need_redraw = 1; return;
    }

    /* Global Bidirectional Ctrl+C / Ctrl+V Clipboard (KOS27 <-> Chromium via xclip!) */
    if (ctrl && code == KEY_C) {
        if (top == APP_VPN) { pthread_mutex_lock(&g_vpn_mtx); snprintf(g_clipboard, sizeof(g_clipboard), "%.500s", g_vpn_link); pthread_mutex_unlock(&g_vpn_mtx); }
        else if (top == APP_IE) snprintf(g_clipboard, sizeof(g_clipboard), "%.95s", g_br_url);
        else if (top == APP_NOTEPAD) snprintf(g_clipboard, sizeof(g_clipboard), "%.4090s", g_note_buf);
        else if (top == APP_PPT) snprintf(g_clipboard, sizeof(g_clipboard), "%.75s", g_ppt.slides[g_ppt.cur].f[g_ppt.edit_f % 5]);
        else if (top == APP_EXCEL) snprintf(g_clipboard, sizeof(g_clipboard), "%.46s", g_xls.raw[g_xls.cur_r][g_xls.cur_c]);
        if (g_x11_mode && !g_headless && g_clipboard[0]) {
            char u8[8192]; cp1251_to_utf8(g_clipboard, u8, (int)sizeof(u8));
            char ctmp[48] = "/tmp/kos27_clip_XXXXXX";
            int cfd = mkostemp(ctmp, O_CLOEXEC);
            if (cfd >= 0) {
                size_t ul = strlen(u8);
                ssize_t wr = write(cfd, u8, ul);
                close(cfd);
                if (wr == (ssize_t)ul) {
                    char* xv[] = { "/bin/sh", "-c", "xclip -i -selection clipboard < \"$1\" >/dev/null 2>&1; rm -f \"$1\"", "_", ctmp, NULL };
                    spawn_detached(xv);
                } else unlink(ctmp);
            }
        }
        play_sound_async("click"); return;
    }
    if (ctrl && code == KEY_X) {
        int cut_ok = 0;
        if (top == APP_NOTEPAD && !g_note_readonly && g_note_len > 0) {
            snprintf(g_clipboard, sizeof(g_clipboard), "%.4090s", g_note_buf);
            notepad_save_undo(); g_note_len = 0; g_note_cur = 0; g_note_buf[0] = 0; notepad_mark_dirty(); cut_ok = 1;
        } else if (top == APP_EXCEL && g_xls.raw[g_xls.cur_r][g_xls.cur_c][0]) {
            snprintf(g_clipboard, sizeof(g_clipboard), "%.46s", g_xls.raw[g_xls.cur_r][g_xls.cur_c]);
            g_xls.raw[g_xls.cur_r][g_xls.cur_c][0] = 0; g_xls.dirty = 1; g_xls.close_warn = 0; xls_recalc(); cut_ok = 1;
        } else if (top == APP_PPT) {
            if (g_ppt.cur < 0 || g_ppt.cur >= g_ppt.cnt) g_ppt.cur = 0;
            char* pf = g_ppt.slides[g_ppt.cur].f[g_ppt.edit_f % 5];
            if (pf[0]) { snprintf(g_clipboard, sizeof(g_clipboard), "%.75s", pf); pf[0] = 0; g_ppt.dirty = 1; g_ppt.close_warn = 0; cut_ok = 1; }
        }
        if (cut_ok) {
            if (g_x11_mode && !g_headless && g_clipboard[0]) {
                char u8[8192]; cp1251_to_utf8(g_clipboard, u8, (int)sizeof(u8));
                char ctmp[48] = "/tmp/kos27_clip_XXXXXX";
                int cfd = mkostemp(ctmp, O_CLOEXEC);
                if (cfd >= 0) {
                    size_t ul = strlen(u8); ssize_t wr = write(cfd, u8, ul); close(cfd);
                    if (wr == (ssize_t)ul) { char* xv[] = { "/bin/sh", "-c", "xclip -i -selection clipboard < \"$1\" >/dev/null 2>&1; rm -f \"$1\"", "_", ctmp, NULL }; spawn_detached(xv); }
                    else unlink(ctmp);
                }
            }
            play_sound_async("click"); g_need_redraw = 1;
        }
        return;
    }
    if (ctrl && code == KEY_V) {
        clipboard_sync_from_x11();
        if (g_clipboard[0]) {
        if (top == APP_VPN) { pthread_mutex_lock(&g_vpn_mtx); append_str_capped(g_vpn_link, sizeof(g_vpn_link), g_clipboard); pthread_mutex_unlock(&g_vpn_mtx); }
        else if (top == APP_IE) append_str_capped(g_br_url, sizeof(g_br_url), g_clipboard);
        else if (top == APP_NOTEPAD) { if (!g_note_readonly) notepad_insert_str(g_clipboard, g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h); else show_toast("\324\340\351\353 \356\362\352\360\373\362 \362\356\353\374\352\356 \344\353\377 \367\362\345\355\350\377.", 2); }
        else if (top == APP_PPT) { append_str_capped(g_ppt.slides[g_ppt.cur].f[g_ppt.edit_f % 5], 76, g_clipboard); g_ppt.dirty = 1; g_ppt.close_warn = 0; }
        else if (top == APP_EXCEL) { append_str_capped(g_xls.raw[g_xls.cur_r][g_xls.cur_c], 48, g_clipboard); xls_sanitize_cell(g_xls.raw[g_xls.cur_r][g_xls.cur_c]); g_xls.dirty = 1; g_xls.close_warn = 0; xls_recalc(); }
        else if (top == APP_AV) { pthread_mutex_lock(&g_av_mtx); append_str_capped(g_av_vt_key, sizeof(g_av_vt_key), g_clipboard); pthread_mutex_unlock(&g_av_mtx); }
        play_sound_async("click"); g_need_redraw = 1; }
        return;
    }

    if (top == APP_PPT && code == KEY_F5) { g_ppt.presenting = 1; g_need_redraw = 1; return; }
    if (ctrl && code == KEY_S) {
        if (top == APP_EXCEL)        { xls_save_file(); desk_refresh(); g_need_redraw = 1; return; }
        else if (top == APP_NOTEPAD) { notepad_save(); desk_refresh(); g_need_redraw = 1; return; }
        else if (top == APP_PPT)     { ppt_save_file(); desk_refresh(); g_need_redraw = 1; return; }
        else if (top == APP_PAINT)   { paint_save_bmp(); g_need_redraw = 1; return; }
    }
    if (ctrl && code == KEY_P) {
        if (top == APP_NOTEPAD) { if (!g_note_readonly) notepad_save(); char np[320]; snprintf(np, sizeof(np), "%.175s/%.120s", g_note_dir, g_note_file); prn_print_file(np); g_need_redraw = 1; return; }
        else if (top == APP_EXCEL) { if (xls_save_file()) prn_print_file(g_xls.path); g_need_redraw = 1; return; }
    }
    if (top == APP_EXCEL) {
        if (code == KEY_UP)    { if (g_xls.cur_r > 0) g_xls.cur_r--; xls_ensure_cur_visible(); g_need_redraw = 1; return; }
        if (code == KEY_DOWN)  { if (g_xls.cur_r + 1 < XLS_ROWS) g_xls.cur_r++; xls_ensure_cur_visible(); g_need_redraw = 1; return; }
        if (code == KEY_LEFT)  { if (g_xls.cur_c > 0) g_xls.cur_c--; g_need_redraw = 1; return; }
        if (code == KEY_RIGHT) { if (g_xls.cur_c + 1 < XLS_COLS) g_xls.cur_c++; g_need_redraw = 1; return; }
        if (code == KEY_DELETE){ g_xls.raw[g_xls.cur_r][g_xls.cur_c][0] = 0; g_xls.dirty = 1; g_xls.close_warn = 0; xls_recalc(); g_need_redraw = 1; return; }
    }
    if (top == APP_FILEMGR) {
        int fm_vis = (g_wins[APP_FILEMGR].h - 188) / 22; if (fm_vis < 4) fm_vis = 4;
        if (code == KEY_UP) { if (g_fm_sel > 0) g_fm_sel--; if (g_fm_sel < g_fm_scroll) g_fm_scroll = g_fm_sel; g_need_redraw = 1; return; }
        if (code == KEY_DOWN) { if (g_fm_sel + 1 < g_fm_ecnt) g_fm_sel++; if (g_fm_sel >= g_fm_scroll + fm_vis) g_fm_scroll = g_fm_sel - fm_vis + 1; g_need_redraw = 1; return; }
        if (code == KEY_ENTER) { fm_open_selected(); return; }
        if (code == KEY_BACKSPACE) { fm_go_up(); return; }
        if (code == KEY_DELETE) { fm_delete_selected_to_trash(); g_need_redraw = 1; return; }
        if (code == KEY_F5) { fm_refresh(); play_sound_async("click"); g_need_redraw = 1; return; }
        if (code == KEY_F2 && g_fm_ecnt > 0 && g_fm_sel < g_fm_ecnt) {
            const char* rnm = g_fm_entries[g_fm_sel].raw_name[0] ? g_fm_entries[g_fm_sel].raw_name : g_fm_entries[g_fm_sel].name;
            char nm_cp[80]; utf8_to_cp1251(rnm, nm_cp, (int)sizeof(nm_cp));
            inp_dlg_open(INP_RENAME_FM, "\317\345\360\345\350\354\345\355\356\342\340\362\374 \364\340\351\353 / \357\340\357\352\363", nm_cp, g_fm_sel); return;
        }
        if (ctrl && code == KEY_C) { fm_copy_selected(); g_need_redraw = 1; return; }
        if (ctrl && code == KEY_V) { fm_paste_here(); g_need_redraw = 1; return; }
    }
    if (top == APP_TRASH) {
        if (code == KEY_UP && g_trash_sel > 0) { g_trash_sel--; if (g_trash_sel < g_trash_scroll) g_trash_scroll = g_trash_sel; g_need_redraw = 1; return; }
        if (code == KEY_DOWN && g_trash_sel + 1 < g_trash_cnt) { int tr_vis = (g_wins[APP_TRASH].h - 176) / 22; if (tr_vis < 4) tr_vis = 4; g_trash_sel++; if (g_trash_sel >= g_trash_scroll + tr_vis) g_trash_scroll = g_trash_sel - tr_vis + 1; g_need_redraw = 1; return; }
        if (code == KEY_ENTER) { trash_restore_sel(); g_need_redraw = 1; return; }
        if (code == KEY_DELETE) { trash_delete_sel(); g_need_redraw = 1; return; }
    }
    if (top == APP_NOTEPAD) {
        if (ctrl && code == KEY_A) { g_note_sel_all = 1; show_toast("\302\345\361\374 \362\345\352\361\362 \342\373\344\345\353\345\355 (Ctrl+C / Backspace / \342\342\356\344).", 2); play_sound_async("click"); g_need_redraw = 1; return; }
        if (ctrl && code == KEY_Z && !g_note_readonly && g_note_undo_valid) {
            char cur_tmp[4096]; memcpy(cur_tmp, g_note_buf, (size_t)g_note_len + 1u);
            snprintf(g_note_buf, sizeof(g_note_buf), "%s", g_note_undo);
            snprintf(g_note_undo, sizeof(g_note_undo), "%s", cur_tmp);
            g_note_len = (int)strlen(g_note_buf); if (g_note_cur > g_note_len) g_note_cur = g_note_len;
            g_note_sel_all = 0; notepad_ensure_cur_visible(g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h);
            play_sound_async("click"); g_need_redraw = 1; return;
        }
        if (code == KEY_LEFT)  { g_note_sel_all = 0; if (g_note_cur > 0) g_note_cur--; notepad_ensure_cur_visible(g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h); g_need_redraw = 1; return; }
        if (code == KEY_RIGHT) { g_note_sel_all = 0; if (g_note_cur < g_note_len) g_note_cur++; notepad_ensure_cur_visible(g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h); g_need_redraw = 1; return; }
        if (code == KEY_UP)    { g_note_sel_all = 0; notepad_move_vert(-1, g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h); g_need_redraw = 1; return; }
        if (code == KEY_DOWN)  { g_note_sel_all = 0; notepad_move_vert(1, g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h); g_need_redraw = 1; return; }
        if (code == KEY_HOME)  { g_note_sel_all = 0; while (g_note_cur > 0 && g_note_buf[g_note_cur - 1] != '\n') g_note_cur--; notepad_ensure_cur_visible(g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h); g_need_redraw = 1; return; }
        if (code == KEY_END)   { g_note_sel_all = 0; while (g_note_cur < g_note_len && g_note_buf[g_note_cur] != '\n') g_note_cur++; notepad_ensure_cur_visible(g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h); g_need_redraw = 1; return; }
        if (code == KEY_DELETE && !g_note_readonly) {
            if (g_note_sel_all) { notepad_save_undo(); g_note_len = 0; g_note_cur = 0; g_note_buf[0] = 0; notepad_mark_dirty(); g_need_redraw = 1; return; }
            if (g_note_cur < g_note_len) { notepad_save_undo(); memmove(g_note_buf + g_note_cur, g_note_buf + g_note_cur + 1, (size_t)(g_note_len - g_note_cur)); g_note_len--; notepad_mark_dirty(); g_need_redraw = 1; return; }
        }
    }
    if (top == APP_TASKMGR) {
        int tm_int = 0; for (int k = 0; k < APP_COUNT; k++) if (g_wins[k].open) tm_int++;
        int tm_tot = tm_int + g_xwin_cnt;
        if (code == KEY_UP && g_tm_sel > 0) { g_tm_sel--; if (g_tm_sel < g_tm_scroll) g_tm_scroll = g_tm_sel; g_need_redraw = 1; return; }
        if (code == KEY_DOWN && g_tm_sel + 1 < tm_tot) { int tm_vis = (g_wins[APP_TASKMGR].h - 270) / 22; if (tm_vis < 4) tm_vis = 4; g_tm_sel++; if (g_tm_sel >= g_tm_scroll + tm_vis) g_tm_scroll = g_tm_sel - tm_vis + 1; g_need_redraw = 1; return; }
        if (code == KEY_ENTER && tm_tot > 0) {
            if (g_tm_sel < tm_int) { int ii=0; for (int a=0;a<APP_COUNT;a++){if (!g_wins[a].open) continue; if (ii++==g_tm_sel){wm_focus(a);g_need_redraw=1;break;}} }
            else if (g_tm_sel - tm_int < g_xwin_cnt) { x11_xwin_activate(g_xwins[g_tm_sel - tm_int].xid); g_need_redraw = 1; }
            return;
        }
        if (code == KEY_DELETE && tm_tot > 0) {
            if (g_tm_sel < tm_int) { int ii=0; for (int a=0;a<APP_COUNT;a++){if (!g_wins[a].open) continue; if (ii++==g_tm_sel){wm_close(a);break;}} }
            else if (g_tm_sel - tm_int < g_xwin_cnt) { x11_xwin_close(g_xwins[g_tm_sel - tm_int].xid, g_xwins[g_tm_sel - tm_int].pid, 1); g_need_redraw = 1; }
            return;
        }
    }
    if (top == APP_MEDIA) {
        if (code == KEY_UP && g_med_sel > 0) { g_med_sel--; if (g_med_sel < g_med_scroll) g_med_scroll = g_med_sel; g_need_redraw = 1; return; }
        if (code == KEY_DOWN && g_med_sel + 1 < g_med_cnt) { int md_vis = (g_wins[APP_MEDIA].h - 196) / 22; if (md_vis < 4) md_vis = 4; g_med_sel++; if (g_med_sel >= g_med_scroll + md_vis) g_med_scroll = g_med_sel - md_vis + 1; g_need_redraw = 1; return; }
        if (code == KEY_ENTER) { media_play_selected(); g_need_redraw = 1; return; }
    }
    if (top == APP_STORE) {
        pthread_mutex_lock(&g_store_mtx);
        if (code == KEY_UP && g_store_sel > 0) { g_store_sel--; if (g_store_sel < g_store_scroll) g_store_scroll = g_store_sel; pthread_mutex_unlock(&g_store_mtx); g_need_redraw = 1; return; }
        if (code == KEY_DOWN && g_store_sel + 1 < g_store_cnt) { int bh = g_wins[APP_STORE].h - 216; if (bh < 100) bh = 100; int st_vis = (bh - 10) / 24; if (st_vis < 4) st_vis = 4; g_store_sel++; if (g_store_sel >= g_store_scroll + st_vis) g_store_scroll = g_store_sel - st_vis + 1; pthread_mutex_unlock(&g_store_mtx); g_need_redraw = 1; return; }
        pthread_mutex_unlock(&g_store_mtx);
    }
    if (top == APP_KOSRAR) {
        pthread_mutex_lock(&g_rar_mtx);
        if (code == KEY_UP && g_rar_sel > 0) { g_rar_sel--; if (g_rar_sel < g_rar_scroll) g_rar_scroll = g_rar_sel; pthread_mutex_unlock(&g_rar_mtx); g_need_redraw = 1; return; }
        if (code == KEY_DOWN && g_rar_sel + 1 < g_rar_cnt) { int rar_vis = (g_wins[APP_KOSRAR].h - 224) / 21; if (rar_vis < 5) rar_vis = 5; g_rar_sel++; if (g_rar_sel >= g_rar_scroll + rar_vis) g_rar_scroll = g_rar_sel - rar_vis + 1; pthread_mutex_unlock(&g_rar_mtx); g_need_redraw = 1; return; }
        pthread_mutex_unlock(&g_rar_mtx);
        if (code == KEY_ENTER) { kosrar_open_selected(); return; }
    }
    if (top == APP_DIAG) {
        pthread_mutex_lock(&g_diag_mtx);
        if (code == KEY_UP && g_diag_sel > 0) { g_diag_sel--; if (g_diag_sel < g_diag_scroll) g_diag_scroll = g_diag_sel; pthread_mutex_unlock(&g_diag_mtx); g_need_redraw = 1; return; }
        if (code == KEY_DOWN && g_diag_sel + 1 < g_diag_cnt) { int dg_vis = (g_wins[APP_DIAG].h - 196) / 23; if (dg_vis < 5) dg_vis = 5; g_diag_sel++; if (g_diag_sel >= g_diag_scroll + dg_vis) g_diag_scroll = g_diag_sel - dg_vis + 1; pthread_mutex_unlock(&g_diag_mtx); g_need_redraw = 1; return; }
        pthread_mutex_unlock(&g_diag_mtx);
    }
    if (top == APP_BT) {
        pthread_mutex_lock(&g_bt_mtx);
        if (code == KEY_UP && g_bt_sel > 0) { g_bt_sel--; pthread_mutex_unlock(&g_bt_mtx); g_need_redraw = 1; return; }
        if (code == KEY_DOWN && g_bt_sel + 1 < g_bt_cnt) { g_bt_sel++; pthread_mutex_unlock(&g_bt_mtx); g_need_redraw = 1; return; }
        pthread_mutex_unlock(&g_bt_mtx);
    }
    if (top == APP_WIFI) {
        pthread_mutex_lock(&g_wifi_mtx);
        if (code == KEY_UP && g_wifi_sel > 0) { g_wifi_sel--; pthread_mutex_unlock(&g_wifi_mtx); g_need_redraw = 1; return; }
        if (code == KEY_DOWN && g_wifi_sel + 1 < g_wifi_cnt) { g_wifi_sel++; pthread_mutex_unlock(&g_wifi_mtx); g_need_redraw = 1; return; }
        pthread_mutex_unlock(&g_wifi_mtx);
    }
    if (top == APP_CMD) {
        if (code == KEY_UP && g_cmd_hcnt > 0) { if (g_cmd_hidx > 0) g_cmd_hidx--; snprintf(g_cmd_in, sizeof(g_cmd_in), "%.62s", g_cmd_hist[g_cmd_hidx]); g_need_redraw = 1; return; }
        if (code == KEY_DOWN && g_cmd_hcnt > 0) { if (g_cmd_hidx + 1 < g_cmd_hcnt) { g_cmd_hidx++; snprintf(g_cmd_in, sizeof(g_cmd_in), "%.62s", g_cmd_hist[g_cmd_hidx]); } else { g_cmd_hidx = g_cmd_hcnt; g_cmd_in[0] = 0; } g_need_redraw = 1; return; }
    }
    if (top == APP_SNAKE) {
        if (code == KEY_RIGHT || code == KEY_D) snake_dir(0);
        else if (code == KEY_DOWN || code == KEY_S) snake_dir(1);
        else if (code == KEY_LEFT || code == KEY_A) snake_dir(2);
        else if (code == KEY_UP || code == KEY_W) snake_dir(3);
        else if (code == KEY_SPACE) { if (g_snake.over) snake_new(); else g_snake.paused = !g_snake.paused; g_need_redraw = 1; }
        return;
    }

    if (top == APP_CALC && code == KEY_DELETE) { calc_press('C'); g_need_redraw = 1; return; }
    int use_ru = (top == APP_VPN || top == APP_CMD || top == APP_AV || top == APP_CALC) ? 0 : g_kbd_ru;
    uint8_t ch = evkey_to_char(code, shift, use_ru);
    if (!ch) return;



    if (top == APP_AV) {
        pthread_mutex_lock(&g_av_mtx);
        size_t l = strlen(g_av_vt_key);
        if (ch == '\n') { pthread_mutex_unlock(&g_av_mtx); av_save_vt_key(); return; }
        else if (ch == '\b' && l > 0) g_av_vt_key[l - 1] = 0;
        else if (ch >= 32 && l < sizeof(g_av_vt_key) - 2) { g_av_vt_key[l] = (char)ch; g_av_vt_key[l + 1] = 0; }
        pthread_mutex_unlock(&g_av_mtx);
        g_need_redraw = 1;
    } else if (top == APP_VPN) {
        if (ch == '\n') { vpn_start_connect(); g_need_redraw = 1; return; }
        pthread_mutex_lock(&g_vpn_mtx);
        size_t l = strlen(g_vpn_link);
        if (ch == '\b' && l > 0) g_vpn_link[l - 1] = 0;
        else if (ch >= 32 && l < sizeof(g_vpn_link) - 2) { g_vpn_link[l] = (char)ch; g_vpn_link[l + 1] = 0; }
        pthread_mutex_unlock(&g_vpn_mtx);
        g_need_redraw = 1;
    } else if (top == APP_EXCEL) {
        char* cell = g_xls.raw[g_xls.cur_r][g_xls.cur_c];
        size_t l = strlen(cell);
        if (ch == '\n') { if (g_xls.cur_r + 1 < XLS_ROWS) g_xls.cur_r++; xls_ensure_cur_visible(); }
        else if (ch == '\t') { g_xls.cur_c = shift ? ((g_xls.cur_c + XLS_COLS - 1) % XLS_COLS) : ((g_xls.cur_c + 1) % XLS_COLS); }
        else if (ch == '\b' && l > 0) { cell[l - 1] = 0; g_xls.dirty = 1; g_xls.close_warn = 0; xls_recalc(); }
        else if (ch >= 32 && ch != '|' && l < 46) { cell[l] = (char)ch; cell[l + 1] = 0; g_xls.dirty = 1; g_xls.close_warn = 0; xls_recalc(); }
        g_need_redraw = 1;
    } else if (top == APP_PPT) {
        if (g_ppt.cur < 0 || g_ppt.cur >= g_ppt.cnt) g_ppt.cur = 0;
        char* f = g_ppt.slides[g_ppt.cur].f[g_ppt.edit_f % 5]; size_t l = strlen(f);
        if (ch == '\n' || ch == '\t') { g_ppt.edit_f = (g_ppt.edit_f + 1) % 5; }
        else if (ch == '\b' && l > 0) { f[l - 1] = 0; g_ppt.dirty = 1; g_ppt.close_warn = 0; }
        else if (ch >= 32 && l < 72) { f[l] = (char)ch; f[l + 1] = 0; g_ppt.dirty = 1; g_ppt.close_warn = 0; }
        g_need_redraw = 1;
    } else if (top == APP_WIFI) {
        if (ch == '\n') { wifi_start_connect(); g_need_redraw = 1; return; }
        pthread_mutex_lock(&g_wifi_mtx);
        size_t l = strlen(g_wifi_pass);
        if (ch == '\b' && l > 0) g_wifi_pass[l-1] = 0;
        else if (ch >= 32 && l < 44) { g_wifi_pass[l] = (char)ch; g_wifi_pass[l+1] = 0; }
        pthread_mutex_unlock(&g_wifi_mtx);
        g_need_redraw = 1;
    } else if (top == APP_IE) {
        size_t l = strlen(g_br_url);
        if (ch == '\n') browser_go(g_br_url); else if (ch == '\b' && l > 0) g_br_url[l-1]=0; else if (ch>=32 && l<90){g_br_url[l]=(char)ch;g_br_url[l+1]=0;}
        g_need_redraw = 1;
    } else if (top == APP_NOTEPAD) {
        if (g_note_readonly) { show_toast("\324\340\351\353 \356\362\352\360\373\362 \362\356\353\374\352\356 \344\353\377 \367\362\345\355\350\377.", 2); play_sound_async("error"); return; }
        if (ch == '\b') {
            if (g_note_sel_all) {
                notepad_save_undo(); g_note_len = 0; g_note_cur = 0; g_note_buf[0] = 0; notepad_mark_dirty();
            } else if (g_note_cur > 0 && g_note_len > 0) {
                notepad_save_undo();
                memmove(g_note_buf + g_note_cur - 1, g_note_buf + g_note_cur, (size_t)(g_note_len - g_note_cur) + 1u);
                g_note_cur--; g_note_len--; notepad_mark_dirty();
                notepad_ensure_cur_visible(g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h);
            }
        } else if (ch == '\t') {
            notepad_insert_str("    ", g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h);
        } else if (ch == '\n' || ch >= 32) {
            char ins[2] = { (char)ch, 0 };
            notepad_insert_str(ins, g_wins[APP_NOTEPAD].w, g_wins[APP_NOTEPAD].h);
        }
        g_need_redraw = 1;
    } else if (top == APP_CALC) {
        char ck = (char)ch;
        if (ck == 'c') ck = 'C';
        else if (ck == 'e') ck = 'E';
        calc_press(ck); g_need_redraw = 1;
    }
    else if (top == APP_CMD) {
        size_t l = strlen(g_cmd_in);
        if (ch == '\n') {
            if (g_cmd_cnt >= 14) { memmove(g_cmd_lines[0], g_cmd_lines[1], 13*sizeof(g_cmd_lines[0])); g_cmd_cnt=13; }
            if (g_cmd_in[0]) {
                if (g_cmd_hcnt < 16) snprintf(g_cmd_hist[g_cmd_hcnt++], 64, "%.62s", g_cmd_in);
                else { memmove(g_cmd_hist[0], g_cmd_hist[1], 15 * sizeof(g_cmd_hist[0])); snprintf(g_cmd_hist[15], 64, "%.62s", g_cmd_in); }
                g_cmd_hidx = g_cmd_hcnt;
            }
            snprintf(g_cmd_lines[g_cmd_cnt++], 76, "C:\\>%s", g_cmd_in);
            if (strcmp(g_cmd_in,"cls")==0) g_cmd_cnt=0;
            else if (strcmp(g_cmd_in,"vpn")==0) open_app(APP_VPN);
            else if (strcmp(g_cmd_in,"happ")==0) open_app(ACT_HAPP);
            else if (strcmp(g_cmd_in,"excel")==0 || strcmp(g_cmd_in,"xls")==0) open_app(APP_EXCEL);
            else if (strcmp(g_cmd_in,"printer")==0 || strcmp(g_cmd_in,"print")==0) open_app(APP_PRINTER);
            else if (strcmp(g_cmd_in,"store")==0 || strcmp(g_cmd_in,"update")==0 || strcmp(g_cmd_in,"apps")==0) open_app(APP_STORE);
            else if (strcmp(g_cmd_in,"bt")==0) open_app(APP_BT);
            else if (strcmp(g_cmd_in,"youtube")==0) open_app(ACT_YOUTUBE);
            else if (strcmp(g_cmd_in,"browser")==0) open_app(ACT_CHROMIUM);
            else if (strcmp(g_cmd_in,"steam")==0) open_app(ACT_STEAM);
            else if (strcmp(g_cmd_in,"3d")==0) open_app(ACT_3DTEST);
            else if (strcmp(g_cmd_in,"display")==0 || strcmp(g_cmd_in,"hdmi")==0 || strcmp(g_cmd_in,"vga")==0) open_app(APP_DISPLAY);
            else if (strcmp(g_cmd_in,"bsod")==0) bsod_trigger_demo();
            else if (strcmp(g_cmd_in,"boost")==0) gameboost_toggle();
            else if (strcmp(g_cmd_in,"rar")==0 || strcmp(g_cmd_in,"kosrar")==0) open_app(APP_KOSRAR);
            else if (strcmp(g_cmd_in,"diag")==0 || strcmp(g_cmd_in,"check")==0 || strcmp(g_cmd_in,"test")==0) open_app(APP_DIAG);
            else if (strcmp(g_cmd_in,"av")==0 || strcmp(g_cmd_in,"virus")==0) open_app(APP_AV);
            else if (strcmp(g_cmd_in,"splash")==0) { boot7_play_splash(); g_need_redraw=1; }
            else if (strcmp(g_cmd_in,"setup")==0) {
                pthread_mutex_lock(&g_s98_disk_mtx);
                g_s98_target_idx=0; g_s98_fmt_confirm=0; g_s98_formatted=0; g_s98_hdd_active=0; g_s98_hdd_done=0; g_s98_hdd_installed=0; g_s98_hdd_dev[0]=0; g_s98_hdd_prog[0]=0;
                pthread_mutex_unlock(&g_s98_disk_mtx);
                g_setup_saved_once=0; g_in_setup=1; g_setup_step=0; g_setup_eula_ok=0; g_setup_started=0; g_setup_elapsed_ms=0; g_fb_full_dirty=1;
                if (g_x11_mode) x11_raise_fullscreen_overlay(1);
                setup98_music_start();
            }
            else if (strcmp(g_cmd_in,"crash")==0) { raise(SIGSEGV); }
            else if (strcmp(g_cmd_in,"gpu")==0 && g_cmd_cnt<15) { char gi[88]; gpu_info_copy(gi, sizeof(gi)); snprintf(g_cmd_lines[g_cmd_cnt++], 76, "%.74s", gi); }
            else if (strcmp(g_cmd_in,"screen")==0) open_app(ACT_SCREENSHOT);
            else if (strcmp(g_cmd_in,"cam")==0) open_app(APP_CAMERA);
            else if (strcmp(g_cmd_in,"ppt")==0) open_app(APP_PPT);
            else if (strcmp(g_cmd_in,"wifi")==0) open_app(APP_WIFI);
            else if (strcmp(g_cmd_in,"bat")==0) open_app(APP_BATTERY);
            else if (strcmp(g_cmd_in,"sleep")==0) do_sleep();
            else if (strcmp(g_cmd_in,"reboot")==0) do_reboot();
            else if (strcmp(g_cmd_in,"off")==0) do_poweroff();
            else if (strcmp(g_cmd_in,"help")==0 && g_cmd_cnt<15) strcpy(g_cmd_lines[g_cmd_cnt++],"\312\356\354\340\355\344\373: diag, boost, rar, steam, 3d, hdmi, bsod, gpu, vpn, wifi, cls");
            g_cmd_in[0] = 0;
        } else if (ch == '\b' && l > 0) g_cmd_in[l-1] = 0;
        else if (ch >= 32 && l < 60) { g_cmd_in[l] = (char)ch; g_cmd_in[l+1] = 0; }
        g_need_redraw = 1;
    }
}

static void save_ppm(const char* path) {
    FILE* f = fopen(path, "wb"); if (!f) return; fprintf(f, "P6\n%d %d\n255\n", g_scr_w, g_scr_h);
    for (int i = 0; i < g_scr_w * g_scr_h; i++) { uint32_t c = g_backbuf[i]; uint8_t rgb[3]={(uint8_t)(c>>16),(uint8_t)(c>>8),(uint8_t)c}; fwrite(rgb,1,3,f); }
    fclose(f);
}

static void fb_check_reopen(void) {
    if (g_headless) return;
    if (g_x11_mode) { x11_check_screen_resize(); wm_clamp_to_screen(); return; }
    char cur_drv[64] = "";
    read_sysfs_str("/sys/class/graphics/fb0/name", cur_drv, sizeof(cur_drv));
    int changed = (cur_drv[0] && g_fb_drv_name[0] && strcmp(cur_drv, g_fb_drv_name) != 0);
    if (!changed && g_fb_fd >= 0) {
        struct fb_var_screeninfo vi;
        if (ioctl(g_fb_fd, FBIOGET_VSCREENINFO, &vi) < 0 || (int)vi.xres != g_fb_w || (int)vi.yres != g_fb_h) {
            changed = 1;
        }
    }
    if (changed) {
        fb_close();
        fb_init();
        g_wp_cache_id = -1;
        g_fb_full_dirty = 1;
        wm_clamp_to_screen();
        backlight_init();
        backlight_apply();
        g_need_redraw = 1;
    }
}

static uint64_t g_last_parts_hash = 0;
static int proc_partitions_changed(void) {
    int fd = open("/proc/partitions", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    char buf[4096];
    ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);
    if (n <= 0) return 0;
    uint64_t h = 1469598103934665603ULL;
    for (ssize_t i = 0; i < n; i++) { h ^= (uint8_t)buf[i]; h *= 1099511628211ULL; }
    if (g_last_parts_hash == 0) { g_last_parts_hash = h; return 0; }
    if (h != g_last_parts_hash) { g_last_parts_hash = h; return 1; }
    return 0;
}

static void* hw_probe_thread(void* arg) { (void)arg; detect_gpu_3d(); wifi_detect_hw(); kos_request_redraw(); return NULL; }

int main(int argc, char** argv) {
    atexit(kos27_cleanup_atexit);
    signal(SIGTERM, kos27_term_signal); signal(SIGUSR1, kos27_usr_signal); signal(SIGUSR2, kos27_usr_signal);
    signal(SIGINT,  kos27_term_signal);
    signal(SIGPIPE, SIG_IGN);
    if (argc >= 3 && strcmp(argv[1], "--test-wp3") == 0) {
        g_headless = 1; fb_init(); wm_init_defaults(); detect_gpu_3d(); battery_poll();
        g_wallpaper = 3;
        open_app(APP_SETTINGS);
        render_all();
        save_ppm(argv[2]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--test-store") == 0) {
        g_headless = 1; fb_init(); wm_init_defaults(); detect_gpu_3d(); battery_poll();
        open_app(APP_STORE);
        usleep(60000);
        render_all();
        save_ppm(argv[2]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--test-printer") == 0) {
        g_headless = 1; fb_init(); wm_init_defaults(); detect_gpu_3d(); battery_poll();
        open_app(APP_PRINTER);
        usleep(60000);
        render_all();
        save_ppm(argv[2]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--test-start") == 0) {
        g_headless = 1; fb_init(); wm_init_defaults(); detect_gpu_3d(); battery_poll();
        desk_refresh();
        g_start_open = 1; g_start_sel = 3; g_start_cat = 3; g_start_sub_sel = 0;
        render_all();
        save_ppm(argv[2]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--test-excel") == 0) {
        g_headless = 1; fb_init(); wm_init_defaults(); detect_gpu_3d(); battery_poll();
        desk_refresh();
        open_app(APP_EXCEL);
        ctx_open_at(420, 180, -1); g_ctx_sub = 1;
        render_all();
        save_ppm(argv[2]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--test-av") == 0) {
        g_headless = 1; fb_init(); wm_init_defaults(); detect_gpu_3d(); battery_poll();
        open_app(APP_AV);
        av_start_scan(KOS_DRIVE_C, "USB D: (Flash_32GB)");
        usleep(90000);
        pthread_mutex_lock(&g_av_mtx);
        g_av_prompt_open = 1; g_av_prompt_letter = 'D';
        strcpy(g_av_prompt_dev, "/dev/sdc1"); strcpy(g_av_prompt_label, "SanDisk_32GB"); g_av_prompt_mb = 30720;
        pthread_mutex_unlock(&g_av_mtx);
        render_all();
        save_ppm(argv[2]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--test-diag") == 0) {
        g_headless = 1; fb_init(); wm_init_defaults(); detect_gpu_3d(); battery_poll();
        open_app(APP_DIAG);
        usleep(80000);
        render_all();
        save_ppm(argv[2]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--test-splash") == 0) {
        g_headless = 1; fb_init();
        boot7_render_frame(135, 186); /* Glowing Windows 7 flag + "Запуск KOS27..." */
        save_ppm(argv[2]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--test-resize") == 0) {
        g_headless = 1; fb_init(); wm_init_defaults(); detect_gpu_3d(); battery_poll();
        g_wallpaper = 2; /* Render new Brick Wall wallpaper! */
        open_app(APP_FILEMGR);
        wm_maximize_toggle(APP_FILEMGR);
        render_all();
        wm_maximize_toggle(APP_FILEMGR);
        g_resize_app = APP_FILEMGR; g_resize_mask = 3;
        g_resize_sx = 500; g_resize_sy = 400;
        g_resize_sw = g_wins[APP_FILEMGR].w; g_resize_sh = g_wins[APP_FILEMGR].h;
        wm_apply_resize(720, 560);
        g_resize_app = -1;
        open_app(APP_MYPC);
        open_app(APP_DIAG);
        usleep(80000);
        render_all();
        save_ppm(argv[2]);
        return 0;
    }
    if (argc >= 4 && strcmp(argv[1], "--test-setup") == 0) {
        g_headless = 1; fb_init(); detect_cpu(); detect_gpu_3d(); sys_poll_stats(); battery_poll();
        g_in_setup = 1; g_setup_step = atoi(argv[2]);
        if (g_setup_step == 8) { inst_scan_disks(); g_s98_target_idx = 1; g_s98_fmt_confirm = 1; }
        if (g_setup_step == 9) { g_setup_started = 1; g_setup_elapsed_ms = 67000; }
        if (g_setup_step == 10) { g_s98_hdd_installed = 1; strcpy(g_s98_hdd_dev, "/dev/sda"); }
        setup98_render();
        save_ppm(argv[3]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--test-bsod") == 0) {
        g_headless = 1; fb_init(); detect_cpu(); detect_gpu_3d();
        bsod_render_screen("0x00000050", "PAGE_FAULT_IN_NONPAGED_AREA", "SIGSEGV", (uintptr_t)0x00007FFF00000027ULL, 1);
        save_ppm(argv[2]);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "--test-render") == 0) {
        g_headless = 1; fb_init(); wm_init_defaults(); detect_gpu_3d(); battery_poll();
        open_app(APP_PPT);    g_wins[APP_PPT].x = 40;    g_wins[APP_PPT].y = 30;
        open_app(APP_CAMERA); g_wins[APP_CAMERA].x = 700; g_wins[APP_CAMERA].y = 40;
        open_app(APP_MYPC);      g_wins[APP_MYPC].x = 60;      g_wins[APP_MYPC].y = 30;
        open_app(APP_TASKMGR);   g_wins[APP_TASKMGR].x = 670;  g_wins[APP_TASKMGR].y = 30;
        open_app(APP_DISPLAY); g_wins[APP_DISPLAY].x = 120; g_wins[APP_DISPLAY].y = 110;
        kosrar_open_archive("/tmp/demo.zip", "demo.zip"); open_app(APP_KOSRAR); g_wins[APP_KOSRAR].x = 420; g_wins[APP_KOSRAR].y = 140;
        usleep(60000);
        render_all();
        /* Verify full-screen 1366x768 screenshot BMP save & readback! */
        write_rgb32_bmp("/tmp/kos27_v16_screen.bmp", g_backbuf, g_scr_w, g_scr_h);
        save_ppm(argv[2]);
        return 0;
    }

    /* Instant early-boot splash mode: renders Win7 logo on /dev/fb0 immediately & exits cleanly before Xorg! */
    if (argc >= 2 && strcmp(argv[1], "--boot-splash") == 0) {
        fb_init();
        backlight_init();
        backlight_apply();
        boot7_play_splash();
        return 0;
    }

    int want_x11 = 0, no_splash = 0;
    for (int ai = 1; ai < argc; ai++) {
        if (strcmp(argv[ai], "--x11") == 0) want_x11 = 1;
        else if (strcmp(argv[ai], "--no-splash") == 0) no_splash = 1;
    }
    wake_pipe_init();
    if (want_x11) {
        if (!x11_init_desktop()) fb_init();
        else x11_refresh_clients();
    } else {
        fb_init();
    }
    bsod_install_handlers(); backlight_init(); backlight_apply();
    if (!no_splash) boot7_play_splash();
    wm_init_defaults(); detect_cpu();
    g_gpu_3d_ok = (access("/dev/dri/renderD128", F_OK) == 0 || access("/dev/dri/card0", F_OK) == 0) ? 1 : 0;
    snprintf(g_gpu_info, sizeof(g_gpu_info), g_gpu_3d_ok ? "3D GPU: Intel HD Graphics [OpenGL+Vulkan]" : "2D Framebuffer (Safe Graphics)");
    disp_load_cfg(); disp_scan_ports(); battery_poll(); sys_poll_stats(); trash_refresh(); desk_refresh(); ext_drives_scan();
    { pthread_t hwt; if (pthread_create(&hwt, NULL, hw_probe_thread, NULL) == 0) pthread_detach(hwt); }
    if (config_load()) { g_in_setup = 0; if (g_x11_mode) x11_set_xkb_group(g_kbd_ru); ensure_drive_c(); vpn_load_saved_link(); if (access("/tmp/kos27_audio_ready", F_OK) == 0) audio_apply_volume(); backlight_apply(); render_all(); play_sound_async("startup"); }
    else { g_in_setup = 1; g_setup_step = 0; if (access("/tmp/kos27_audio_ready", F_OK) == 0) audio_apply_volume(); backlight_apply(); setup98_music_start(); render_all(); }

    if (!g_x11_mode) input_open_all();

    int shift = 0, alt = 0, ctrl = 0, btn_l = 0, m_ax = 0, m_ay = 0, ev_meta_used = 0;
    struct timespec last_snk, last_bat, last_draw, last_rescan, last_sec;
    clock_gettime(CLOCK_MONOTONIC, &last_snk);
    last_bat = last_snk; last_draw = last_snk; last_rescan = last_snk; last_sec = last_snk;
    int last_clock_min = -1;
    long long last_boot_gap = kos27_suspend_gap_sec();

    while (!g_stop_req) {
        int snake_active = (g_wins[APP_SNAKE].open && !g_wins[APP_SNAKE].minimized && !g_snake.over && !g_snake.paused);
        int cal_visible  = (g_wins[APP_CALENDAR].open && !g_wins[APP_CALENDAR].minimized);
        int live_stats   = ((g_wins[APP_TASKMGR].open && !g_wins[APP_TASKMGR].minimized) ||
                            (g_wins[APP_BATTERY].open && !g_wins[APP_BATTERY].minimized));

        struct pollfd pfds[34];
        int pcnt = 0, x11_slot = -1, wake_slot = -1;
        if (g_x11_mode && g_x11_dpy) {
            x11_slot = pcnt++;
            pfds[x11_slot].fd = ConnectionNumber(g_x11_dpy);
            pfds[x11_slot].events = POLLIN;
            pfds[x11_slot].revents = 0;
        } else {
            pcnt = g_ev_cnt < 32 ? g_ev_cnt : 32;
            for (int i = 0; i < pcnt; i++) { pfds[i].fd = g_ev_fds[i]; pfds[i].events = POLLIN; pfds[i].revents = 0; }
        }
        if (g_wake_pipe[0] >= 0) {
            wake_slot = pcnt++;
            pfds[wake_slot].fd = g_wake_pipe[0];
            pfds[wake_slot].events = POLLIN;
            pfds[wake_slot].revents = 0;
        }

        int setup_anim = (g_in_setup && g_setup_step == 9);
        int setup_wait_aud = (g_in_setup && g_setup_music_want && !g_setup_music_muted && g_setup_music_pid <= 0);
        int timeout_ms = g_x11_mode ? (live_stats ? 3000 : 15000) : (live_stats ? 3000 : 5000);
        if (g_need_redraw) timeout_ms = 8;
        else if (g_vol_apply_pend || (g_x11_mode && g_kill_pend_xid)) timeout_ms = 50;
        else if (snake_active) {
            static const long snk_sp[3] = { 210, 125, 70 };
            struct timespec st_now; clock_gettime(CLOCK_MONOTONIC, &st_now);
            long el_ms = (st_now.tv_sec - last_snk.tv_sec)*1000L + (st_now.tv_nsec - last_snk.tv_nsec)/1000000L;
            long rem_ms = snk_sp[g_snake.spd % 3] - el_ms;
            timeout_ms = (rem_ms > 1) ? (int)rem_ms : 1;
        }
        else if (setup_anim) timeout_ms = 90;
        else if (setup_wait_aud) timeout_ms = 250;
        else if (cal_visible) timeout_ms = 500;
        else {
            /* Wake precisely at the next wall-clock minute boundary for the taskbar clock! */
            time_t wt0 = time(NULL);
            int ms_to_min = (60 - (int)(wt0 % 60)) * 1000 + 50;
            if (ms_to_min < timeout_ms) timeout_ms = ms_to_min;
            pthread_mutex_lock(&g_toast_mtx);
            time_t tu = g_toast_until;
            pthread_mutex_unlock(&g_toast_mtx);
            if (tu > wt0) {
                int ms_toast = (int)(tu - wt0 + 1) * 1000;
                if (ms_toast < timeout_ms) timeout_ms = ms_toast;
            }
        }

        if (!(g_x11_mode && g_x11_dpy && XPending(g_x11_dpy) > 0)) {
            if (pcnt > 0) (void)poll(pfds, (nfds_t)pcnt, timeout_ms);
            else usleep(50000);
        }

        if (wake_slot >= 0 && (pfds[wake_slot].revents & POLLIN)) {
            char drain[64];
            while (read(g_wake_pipe[0], drain, sizeof(drain)) > 0) {}
        }

        int cursor_moved = 0;
        int exp_dirty = 0, exp_x0 = g_scr_w, exp_y0 = g_scr_h, exp_x1 = 0, exp_y1 = 0;
        if (g_x11_mode && g_x11_dpy) {
            int prop_sync = 0;
            while (XPending(g_x11_dpy) > 0) {
                XEvent xev;
                XNextEvent(g_x11_dpy, &xev);
                if (xev.type == Expose) {
                    int ex0 = xev.xexpose.x, ey0 = xev.xexpose.y;
                    int ex1 = ex0 + xev.xexpose.width, ey1 = ey0 + xev.xexpose.height;
                    if (ex0 < exp_x0) exp_x0 = ex0;
                    if (ey0 < exp_y0) exp_y0 = ey0;
                    if (ex1 > exp_x1) exp_x1 = ex1;
                    if (ey1 > exp_y1) exp_y1 = ey1;
                    exp_dirty = 1;
                } else if (xev.type == ClientMessage) {
                    if (xev.xclient.message_type == g_a_wm_protocols && (Atom)xev.xclient.data.l[0] == g_a_wm_del_win) {
                        int top_a = wm_top_visible();
                        if (top_a >= 0) wm_close(top_a);
                    }
                } else if (xev.type == PropertyNotify) {
                    Atom a = xev.xproperty.atom;
                    if (a == g_a_client_list || a == g_a_active_win || a == g_a_wm_name || a == g_a_wm_state || a == XA_WM_NAME) prop_sync = 1;
                } else if (xev.type == ConfigureNotify) {
                    x11_check_screen_resize();
                    wm_clamp_to_screen();
                } else if (xev.type == MotionNotify) {
                    if (!(btn_l && wm_top_visible() == APP_PAINT)) {
                        while (XPending(g_x11_dpy) > 0) {
                            XEvent peek;
                            XPeekEvent(g_x11_dpy, &peek);
                            if (peek.type != MotionNotify) break;
                            XNextEvent(g_x11_dpy, &xev);
                        }
                    }
                    g_cur_x = xev.xmotion.x;
                    g_cur_y = xev.xmotion.y;
                    if (g_tb_ctx_open) { x11_set_cursor_for_mask(0); tb_ctx_update_hover(g_cur_x, g_cur_y); }
                    else if (g_ctx_open) { x11_set_cursor_for_mask(0); ctx_update_hover(g_cur_x, g_cur_y); }
                    else if (g_start_open) { x11_set_cursor_for_mask(0); sm_update_hover(g_cur_x, g_cur_y); }
                    else if (btn_l && g_desk_drag_idx >= 0) { g_desk_drag_cx = g_cur_x; g_desk_drag_cy = g_cur_y; if (abs(g_cur_x - g_desk_drag_sx) > 6 || abs(g_cur_y - g_desk_drag_sy) > 6) { g_desk_drag_active = 1; g_need_redraw = 1; } }
                    else if (btn_l && g_resize_app >= 0) { wm_apply_resize(g_cur_x, g_cur_y); }
                    else if (!btn_l && !g_in_setup && !g_start_open) {
                        int hmask = 0;
                        for (int zi = g_zcnt - 1; zi >= 0; zi--) {
                            int za = g_zorder[zi];
                            if (!g_wins[za].open || g_wins[za].minimized) continue;
                            KosWin* zwn = &g_wins[za];
                            int pad = zwn->maximized ? 0 : 6;
                            if (in_rect(g_cur_x, g_cur_y, zwn->x - pad, zwn->y - pad, zwn->w + pad*2, zwn->h + pad*2)) {
                                if (!zwn->maximized) hmask = hit_resize_zone(g_cur_x, g_cur_y, zwn->x, zwn->y, zwn->w, zwn->h);
                                break;
                            }
                        }
                        x11_set_cursor_for_mask(hmask);
                    }
                    else if (btn_l && g_drag_app >= 0) {
                        wm_apply_drag(g_cur_x, g_cur_y);
                    } else if (btn_l && g_paint_drawing && wm_top_visible() == APP_PAINT) {
                        int wx = g_wins[APP_PAINT].x, wy = g_wins[APP_PAINT].y;
                        if (in_rect(g_cur_x, g_cur_y, wx+80, wy+38, PAINT_W, PAINT_H)) {
                            paint_stamp(g_cur_x-(wx+80), g_cur_y-(wy+38));
                            g_need_redraw = 1;
                        }
                    }
                } else if (xev.type == ButtonPress) {
                    if (!g_x11_ov_active && g_x11_win) XSetInputFocus(g_x11_dpy, g_x11_win, RevertToPointerRoot, CurrentTime);
                    g_cur_x = xev.xbutton.x;
                    g_cur_y = xev.xbutton.y;
                    if (xev.xbutton.button == 1) { btn_l = 1; handle_click(g_cur_x, g_cur_y, 0); }
                    else if (xev.xbutton.button == 3) { handle_click(g_cur_x, g_cur_y, 1); }
                    else if (xev.xbutton.button == 4) { handle_wheel(-1); }
                    else if (xev.xbutton.button == 5) { handle_wheel(1); }
                } else if (xev.type == ButtonRelease) {
                    if (xev.xbutton.button == 1) {
                        int da = g_drag_app, moved = g_drag_moved;
                        btn_l = 0; g_drag_app = -1; g_resize_app = -1; g_drag_moved = 0; g_paint_drawing = 0;
                        if (moved && da >= 0 && da < APP_COUNT && g_wins[da].open) {
                            if (xev.xbutton.y <= 4) { if (!g_wins[da].maximized) wm_maximize_toggle(da); }
                            else if (xev.xbutton.x <= 6) wm_snap_half(da, 0);
                            else if (xev.xbutton.x >= g_scr_w - 6) wm_snap_half(da, 1);
                        }
                        desk_finish_drag(xev.xbutton.x, xev.xbutton.y);
                    }
                } else if (xev.type == KeyPress) {
                    int evc = (int)xev.xkey.keycode - 8;
                    int xsh = (xev.xkey.state & ShiftMask)   ? 1 : 0;
                    int xct = (xev.xkey.state & ControlMask) ? 1 : 0;
                    int xal = (xev.xkey.state & Mod1Mask)    ? 1 : 0;
                    g_capslock_on = (xev.xkey.state & LockMask) ? 1 : 0;
                    if (evc == KEY_LEFTMETA || evc == KEY_RIGHTMETA) {
                        g_super_down = 1; ev_meta_used = 0;
                    } else {
                        g_super_down = (xev.xkey.state & Mod4Mask) ? 1 : 0;
                        if (g_super_down) ev_meta_used = 1;
                        if ((evc == KEY_LEFTSHIFT || evc == KEY_RIGHTSHIFT) && xal) {
                            if (g_x11_has_xkb) x11_sync_kbd_from_xkb(&g_kbd_ru); else g_kbd_ru = !g_kbd_ru;
                            g_need_redraw = 1;
                        } else if ((evc == KEY_LEFTALT || evc == KEY_RIGHTALT) && xsh) {
                            if (g_x11_has_xkb) x11_sync_kbd_from_xkb(&g_kbd_ru); else g_kbd_ru = !g_kbd_ru;
                            g_need_redraw = 1;
                        } else if (evc > 0) {
                            if (g_x11_has_xkb) x11_sync_kbd_from_xkb(&g_kbd_ru);
                            handle_evkey(evc, xsh, xal, xct);
                        }
                    }
                } else if (xev.type == KeyRelease) {
                    int evc = (int)xev.xkey.keycode - 8;
                    if (evc == KEY_LEFTMETA || evc == KEY_RIGHTMETA) {
                        g_super_down = 0;
                        if (!ev_meta_used) handle_evkey(evc, 0, 0, 0);
                    } else {
                        g_super_down = (xev.xkey.state & Mod4Mask) ? 1 : 0;
                    }
                }
            }
            if (prop_sync && x11_refresh_clients()) g_need_redraw = 1;
            if (exp_dirty && !g_need_redraw && exp_x1 > exp_x0 && exp_y1 > exp_y0) {
                x11_blit_rect(exp_x0, exp_y0, exp_x1 - exp_x0, exp_y1 - exp_y0);
            }
        } else {
            int dead_slots[32]; int dead_cnt = 0;
            struct input_event ev;
            g_input_reopened = 0;
            int ev_n = (wake_slot >= 0) ? wake_slot : pcnt;
            for (int i = 0; i < ev_n && !g_input_reopened; i++) {
                if (pfds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                    dead_slots[dead_cnt++] = i;
                    continue;
                }
                if (!(pfds[i].revents & POLLIN)) continue;
                for (;;) {
                    ssize_t rd = read(g_ev_fds[i], &ev, sizeof(ev));
                    if (rd != (ssize_t)sizeof(ev)) {
                        if (rd < 0 && (errno == ENODEV || errno == EBADF)) dead_slots[dead_cnt++] = i;
                        break;
                    }
                    if (ev.type == EV_REL) {
                        int mult = MOUSE_SENS_NUM[g_mouse_sens % 5];
                        if (ev.code == REL_X) { m_ax += ev.value * mult; int d = m_ax / 2; m_ax -= d * 2; g_cur_x += d; if (d) cursor_moved = 1; }
                        else if (ev.code == REL_Y) { m_ay += ev.value * mult; int d = m_ay / 2; m_ay -= d * 2; g_cur_y += d; if (d) cursor_moved = 1; }
                        if (g_cur_x < 0) g_cur_x = 0;
                        if (g_cur_y < 0) g_cur_y = 0;
                        if (g_cur_x > g_scr_w-12) g_cur_x = g_scr_w-12;
                        if (g_cur_y > g_scr_h-16) g_cur_y = g_scr_h-16;
                        if (g_tb_ctx_open) { tb_ctx_update_hover(g_cur_x, g_cur_y); }
                        else if (g_ctx_open) { ctx_update_hover(g_cur_x, g_cur_y); }
                        else if (g_start_open) { sm_update_hover(g_cur_x, g_cur_y); }
                        else if (btn_l && g_desk_drag_idx >= 0) { g_desk_drag_cx = g_cur_x; g_desk_drag_cy = g_cur_y; if (abs(g_cur_x - g_desk_drag_sx) > 6 || abs(g_cur_y - g_desk_drag_sy) > 6) { g_desk_drag_active = 1; g_need_redraw = 1; } }
                        else if (btn_l && g_resize_app >= 0) { wm_apply_resize(g_cur_x, g_cur_y); }
                        else if (btn_l && g_drag_app >= 0) { wm_apply_drag(g_cur_x, g_cur_y); }
                        else if (btn_l && g_paint_drawing && wm_top_visible() == APP_PAINT) { int wx=g_wins[APP_PAINT].x, wy=g_wins[APP_PAINT].y; if (in_rect(g_cur_x,g_cur_y,wx+80,wy+38,PAINT_W,PAINT_H)) { paint_stamp(g_cur_x-(wx+80),g_cur_y-(wy+38)); g_need_redraw = 1; } }
                    } else if (ev.type == EV_ABS) {
                        int mult = MOUSE_SENS_NUM[g_mouse_sens % 5];
                        if (ev.code == ABS_X) {
                            if (g_abs_t[i] && g_abs_px[i] >= 0) {
                                int raw = ev.value - g_abs_px[i];
                                int span = g_abs_span_x[i] > 100 ? g_abs_span_x[i] : 3200;
                                if (abs(raw) < span / 4) {
                                    int denom = span * 2;
                                    g_abs_ax[i] += raw * g_scr_w * mult;
                                    int d = g_abs_ax[i] / denom;
                                    g_abs_ax[i] -= d * denom;
                                    if (d) { g_cur_x += d; cursor_moved = 1; }
                                }
                            }
                            g_abs_px[i] = ev.value;
                        } else if (ev.code == ABS_Y) {
                            if (g_abs_t[i] && g_abs_py[i] >= 0) {
                                int raw = ev.value - g_abs_py[i];
                                int span = g_abs_span_y[i] > 100 ? g_abs_span_y[i] : 2400;
                                if (abs(raw) < span / 4) {
                                    int denom = span * 2;
                                    g_abs_ay[i] += raw * g_scr_h * mult;
                                    int d = g_abs_ay[i] / denom;
                                    g_abs_ay[i] -= d * denom;
                                    if (d) { g_cur_y += d; cursor_moved = 1; }
                                }
                            }
                            g_abs_py[i] = ev.value;
                        }
                        if (g_cur_x < 0) g_cur_x = 0;
                        if (g_cur_y < 0) g_cur_y = 0;
                        if (g_cur_x > g_scr_w-12) g_cur_x = g_scr_w-12;
                        if (g_cur_y > g_scr_h-16) g_cur_y = g_scr_h-16;
                        if (g_tb_ctx_open) { tb_ctx_update_hover(g_cur_x, g_cur_y); }
                        else if (g_ctx_open) { ctx_update_hover(g_cur_x, g_cur_y); }
                        else if (g_start_open) { sm_update_hover(g_cur_x, g_cur_y); }
                        else if (btn_l && g_desk_drag_idx >= 0) { g_desk_drag_cx = g_cur_x; g_desk_drag_cy = g_cur_y; if (abs(g_cur_x - g_desk_drag_sx) > 6 || abs(g_cur_y - g_desk_drag_sy) > 6) { g_desk_drag_active = 1; g_need_redraw = 1; } }
                        else if (btn_l && g_resize_app >= 0) { wm_apply_resize(g_cur_x, g_cur_y); }
                        else if (btn_l && g_drag_app >= 0) { wm_apply_drag(g_cur_x, g_cur_y); }
                        else if (btn_l && g_paint_drawing && wm_top_visible() == APP_PAINT) { int wx=g_wins[APP_PAINT].x, wy=g_wins[APP_PAINT].y; if (in_rect(g_cur_x,g_cur_y,wx+80,wy+38,PAINT_W,PAINT_H)) { paint_stamp(g_cur_x-(wx+80),g_cur_y-(wy+38)); g_need_redraw = 1; } }
                    } else if (ev.type == EV_KEY) {
                        if (ev.code == BTN_TOUCH) {
                            g_abs_t[i] = (ev.value != 0);
                            g_abs_px[i] = -1; g_abs_py[i] = -1;
                            g_abs_ax[i] = 0;  g_abs_ay[i] = 0;
                        }
                        else if (ev.code == BTN_LEFT) { btn_l=(ev.value!=0); if (ev.value==1) { handle_click(g_cur_x,g_cur_y,0); if (g_input_reopened) break; } else { int da = g_drag_app, moved = g_drag_moved; g_drag_app=-1; g_resize_app=-1; g_drag_moved=0; g_paint_drawing=0; if (moved && da >= 0 && da < APP_COUNT && g_wins[da].open) { if (g_cur_y <= 4) { if (!g_wins[da].maximized) wm_maximize_toggle(da); } else if (g_cur_x <= 6) wm_snap_half(da, 0); else if (g_cur_x >= g_scr_w - 6) wm_snap_half(da, 1); } desk_finish_drag(g_cur_x, g_cur_y); } }
                        else if (ev.code == BTN_RIGHT) { if (ev.value==1) handle_click(g_cur_x,g_cur_y,1); }
                        else if (ev.code == KEY_LEFTSHIFT || ev.code == KEY_RIGHTSHIFT) { shift=(ev.value!=0); if (shift&&alt){g_kbd_ru=!g_kbd_ru;g_need_redraw=1;} }
                        else if (ev.code == KEY_LEFTALT || ev.code == KEY_RIGHTALT) { alt=(ev.value!=0); if (shift&&alt){g_kbd_ru=!g_kbd_ru;g_need_redraw=1;} }
                        else if (ev.code == KEY_LEFTCTRL || ev.code == KEY_RIGHTCTRL) { ctrl=(ev.value!=0); }
                        else if (ev.code == KEY_CAPSLOCK) { if (ev.value == 1) g_capslock_on = !g_capslock_on; }
                        else if (ev.code == KEY_LEFTMETA || ev.code == KEY_RIGHTMETA) {
                            if (ev.value == 1) { g_super_down = 1; ev_meta_used = 0; }
                            else if (ev.value == 0) { g_super_down = 0; if (!ev_meta_used) handle_evkey(ev.code, shift, alt, ctrl); }
                        }
                        else if (ev.value == 1 || ev.value == 2) { if (g_super_down) ev_meta_used = 1; handle_evkey(ev.code, shift, alt, ctrl); if (g_input_reopened) break; }
                    }
                }
            }
            if (!g_input_reopened) for (int d = dead_cnt - 1; d >= 0; d--) input_remove_slot(dead_slots[d]);
        }

        if (g_sigusr1_start) {
            g_sigusr1_start = 0;
            if (!g_in_setup) {
                char wcmd[32] = "start";
                FILE* wf = fopen("/tmp/kos27_wm_cmd", "r");
                if (wf) {
                    if (fgets(wcmd, sizeof(wcmd), wf)) {
                        size_t wl = strlen(wcmd);
                        while (wl > 0 && (wcmd[wl-1]=='\n'||wcmd[wl-1]=='\r'||wcmd[wl-1]==' ')) wcmd[--wl] = 0;
                    }
                    fclose(wf);
                    unlink("/tmp/kos27_wm_cmd");
                }
                if (g_x11_mode && !g_headless) x11_refresh_clients();
                int top_w = wm_top_visible();
                if (strcmp(wcmd, "explorer") == 0) open_app(APP_FILEMGR);
                else if (strcmp(wcmd, "cmd") == 0) open_app(APP_CMD);
                else if (strcmp(wcmd, "taskmgr") == 0) open_app(APP_TASKMGR);
                else if (strcmp(wcmd, "sleep") == 0) do_sleep();
                else if (strcmp(wcmd, "close") == 0) { if (top_w >= 0) wm_close(top_w); }
                else if (strcmp(wcmd, "snap-left") == 0)  { if (top_w >= 0) wm_snap_half(top_w, 0); }
                else if (strcmp(wcmd, "snap-right") == 0) { if (top_w >= 0) wm_snap_half(top_w, 1); }
                else if (strcmp(wcmd, "snap-up") == 0)    { if (top_w >= 0 && !g_wins[top_w].maximized) wm_maximize_toggle(top_w); }
                else if (strcmp(wcmd, "snap-down") == 0)  { if (top_w >= 0) { if (g_wins[top_w].maximized) wm_maximize_toggle(top_w); else wm_minimize(top_w); } }
                else if (strcmp(wcmd, "alt-tab") == 0) {
                    if (g_zcnt >= 2) { wm_focus(g_zorder[0]); play_sound_async("click"); }
                    else if (g_xwin_cnt > 0) { x11_xwin_activate(g_xwins[0].xid); play_sound_async("click"); }
                }
                else if (strcmp(wcmd, "screenshot") == 0) { take_screenshot_bmp(); }
                else if (strcmp(wcmd, "vol-up") == 0)     { g_volume_pct = g_volume_pct <= 90 ? g_volume_pct + 10 : 100; g_sound_muted = 0; audio_apply_volume(); }
                else if (strcmp(wcmd, "vol-down") == 0)   { g_volume_pct = g_volume_pct >= 10 ? g_volume_pct - 10 : 0;   g_sound_muted = 0; audio_apply_volume(); }
                else if (strcmp(wcmd, "vol-mute") == 0)   { g_sound_muted = !g_sound_muted; audio_apply_volume(); }
                else if (strcmp(wcmd, "brt-up") == 0)     { g_brightness += 10; backlight_apply(); }
                else if (strcmp(wcmd, "brt-down") == 0)   { g_brightness -= 10; backlight_apply(); }
                else {
                    if (g_start_open) sm_close();
                    else {
                        g_start_open = 1; g_start_sel = -1; g_start_cat = -1; g_start_sub_sel = -1;
                        g_vol_open = 0; g_brt_open = 0; g_ctx_open = 0; g_ctx_sub = 0; g_tb_ctx_open = 0;
                        if (g_x11_mode && !g_headless) {
                            x11_iconify_overlapping(SM_X, sm_y(), SM_W + SM_SUB_W, sm_h());
                            if (g_x11_win) XSetInputFocus(g_x11_dpy, g_x11_win, RevertToPointerRoot, CurrentTime);
                        }
                    }
                }
                if (g_x11_mode && !g_headless && g_x11_win) XSetInputFocus(g_x11_dpy, g_x11_win, RevertToPointerRoot, CurrentTime);
                g_need_redraw = 1;
            }
        }
        if (g_sigusr2_desk) {
            g_sigusr2_desk = 0;
            if (!g_in_setup) show_desktop_toggle();
        }
        reap_detached_pids();
        long long cur_gap = kos27_suspend_gap_sec();
        if (cur_gap - last_boot_gap >= 2) {
            last_boot_gap = cur_gap;
            kos27_handle_resume();
        } else {
            last_boot_gap = cur_gap;
        }
        struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
        if (g_x11_mode && !g_headless && x11_poll_pending_kill(&now)) g_need_redraw = 1;
        if (g_vol_apply_pend) {
            long long nms = (long long)now.tv_sec * 1000LL + now.tv_nsec / 1000000LL;
            if (nms - g_vol_last_ms >= 80) { g_vol_last_ms = nms; g_vol_apply_pend = 0; audio_apply_volume_now(); }
        }
        if (g_need_fm_refresh)  { g_need_fm_refresh = 0;  fm_refresh(); desk_refresh(); g_need_redraw = 1; }
        if (g_need_med_refresh) { g_need_med_refresh = 0; media_refresh(); g_need_redraw = 1; }
        if (g_av_prompt_need_focus) {
            g_av_prompt_need_focus = 0;
            if (g_x11_mode && !g_headless) {
                int ax, ay, aw, ah; av_usb_popup_rect(&ax, &ay, &aw, &ah);
                x11_refresh_clients();
                x11_iconify_overlapping(ax, ay, aw, ah);
            }
            g_need_redraw = 1;
        }
        if (g_in_setup) setup98_music_poll();
        if (setup_anim) setup98_tick(&now);
        if (snake_active) {
            long ms = (now.tv_sec - last_snk.tv_sec)*1000L + (now.tv_nsec - last_snk.tv_nsec)/1000000L;
            static const long sp[3] = { 210, 125, 70 };
            if (ms >= sp[g_snake.spd % 3]) { last_snk = now; if (snake_step()) g_need_redraw = 1; }
        }
        /* Expire toast safely */
        pthread_mutex_lock(&g_toast_mtx);
        if (g_toast_msg[0] && time(NULL) > g_toast_until) { g_toast_msg[0] = 0; g_need_redraw = 1; }
        pthread_mutex_unlock(&g_toast_mtx);

        if (g_disp_need_fb_recheck) { g_disp_need_fb_recheck = 0; fb_check_reopen(); }
        {
            char rp[256] = "", rn[64] = "";
            pthread_mutex_lock(&g_rar_mtx);
            if (g_rar_open_ready_path[0]) {
                snprintf(rp, sizeof(rp), "%.250s", g_rar_open_ready_path);
                snprintf(rn, sizeof(rn), "%.60s", g_rar_open_ready_name);
                g_rar_open_ready_path[0] = 0; g_rar_open_ready_name[0] = 0;
            }
            pthread_mutex_unlock(&g_rar_mtx);
            if (rp[0]) fm_open_universal_path(rp, rn);
        }

        /* 1-second check: only redraw if clock minute changed or Calendar seconds are visible */
        if (now.tv_sec != last_sec.tv_sec) {
            last_sec = now;
            time_t wt = time(NULL);
            struct tm ltmb; struct tm* ltm = localtime_r(&wt, &ltmb);
            if (ltm && ltm->tm_min != last_clock_min) { last_clock_min = ltm->tm_min; g_need_redraw = 1; }
            else if (cal_visible) g_need_redraw = 1;
        }

        if (now.tv_sec - last_rescan.tv_sec >= 5) {
            last_rescan = now;
            if (!g_x11_mode) input_rescan_new();
            if (g_x11_mode && !g_headless && x11_refresh_clients()) g_need_redraw = 1;
            if (!g_in_setup && !g_headless && proc_partitions_changed()) ext_drives_scan();
            if (g_med_pid > 0 && waitpid(g_med_pid, NULL, WNOHANG) > 0) { g_med_pid = -1; g_med_playing = 0; g_need_redraw = 1; }
        }
        /* Smart telemetry tick: 3s when TaskMgr/Battery open, 15s when idle; only redraw if values changed! */
        long bat_period = live_stats ? 3 : 15;
        if (now.tv_sec - last_bat.tv_sec >= bat_period) {
            last_bat = now;
            fb_check_reopen();
            int prev_pct = g_bat.pct, prev_ac = g_bat.on_ac, prev_chg = g_bat.charging;
            battery_poll();
            if (live_stats || (g_wins[APP_MYPC].open && !g_wins[APP_MYPC].minimized)) {
                sys_poll_stats();
                g_need_redraw = 1;
            } else if (g_bat.pct != prev_pct || g_bat.on_ac != prev_ac || g_bat.charging != prev_chg) {
                g_need_redraw = 1;
            }
        }
        if (g_need_redraw) {
            long draw_ms = (now.tv_sec - last_draw.tv_sec)*1000L + (now.tv_nsec - last_draw.tv_nsec)/1000000L;
            if (draw_ms >= 16) {
                g_need_redraw = 0;
                last_draw = now;
                render_all();
            } else if (cursor_moved) {
                fb_move_cursor_fast(g_cur_x, g_cur_y);
            }
        } else if (cursor_moved) {
            fb_move_cursor_fast(g_cur_x, g_cur_y);
        }
    }
    return 0;
}
