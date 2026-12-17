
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
static int       g_vsync_on = 1, g_headless = 0;
static volatile int g_need_redraw = 1;

static char g_bl_dir[128] = ""; static long g_bl_max = 0; static int g_bl_hw_ok = 0, g_brightness = 85, g_night_light = 0;
static int g_tm_sel = 0;
static char g_clipboard[512] = "";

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
    if (!g_bl_hw_ok || g_bl_max <= 0) return;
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

static void fb_close(void) {
    if (g_headless) return;
    if (g_fb_map && g_fb_map != MAP_FAILED) { munmap(g_fb_map, g_fb_size); g_fb_map = NULL; }
    if (g_fb_fd >= 0) { close(g_fb_fd); g_fb_fd = -1; }
    tty_set_graphics(0);
}

static void kos27_cleanup_atexit(void) {
    fb_close();
}

static void kos27_term_signal(int sig) {
    (void)sig;
    fb_close();
    _exit(0);
}

static void fb_init(void) {
    if (g_headless) {
        g_scr_w = g_fb_w = 1366; g_scr_h = g_fb_h = 768; g_fb_bpp = 32; g_fb_pitch = g_scr_w * 4;
        size_t need = (size_t)g_scr_w * (size_t)g_scr_h;
        if (need > g_backbuf_cap) { free(g_backbuf); g_backbuf = (uint32_t*)calloc(need, 4); g_backbuf_cap = need; }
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
        free(g_backbuf);
        g_backbuf = (uint32_t*)calloc(need, 4);
        g_backbuf_cap = need;
    }
    read_sysfs_str("/sys/class/graphics/fb0/name", g_fb_drv_name, sizeof(g_fb_drv_name));
    g_vsync_on = 1;
    fprintf(stderr, "KOS27 FB ready: %s %dx%d %dbpp pitch=%d smem=%zu rgb=(%u,%u,%u) off=(%d,%d)\n",
            g_fb_drv_name[0] ? g_fb_drv_name : "fb0", g_fb_w, g_fb_h, g_fb_bpp, g_fb_pitch, g_fb_size,
            g_fb_r_off, g_fb_g_off, g_fb_b_off, g_fb_xoff, g_fb_yoff);
}

static int  g_ev_fds[32];
static int  g_ev_cnt = 0;
static int  g_abs_px[32], g_abs_py[32], g_abs_t[32];

static void input_open_all(void) {
    g_ev_cnt = 0;
    for (int i = 0; i < 32; i++) {
        char p[32]; snprintf(p, sizeof(p), "/dev/input/event%d", i);
        int fd = open(p, O_RDONLY | O_NONBLOCK);
        if (fd >= 0) { g_ev_fds[g_ev_cnt] = fd; g_abs_px[g_ev_cnt] = -1; g_abs_py[g_ev_cnt] = -1; g_abs_t[g_ev_cnt] = 0; g_ev_cnt++; }
    }
}
static void input_close_all(void) {
    for (int i = 0; i < g_ev_cnt; i++) if (g_ev_fds[i] >= 0) close(g_ev_fds[i]);
    g_ev_cnt = 0;
}

static void fb_present(int do_vsync) {
    if (g_headless || !g_fb_map || !g_backbuf) return;
    if (do_vsync && g_vsync_on) {
        int z = 0;
        if (ioctl(g_fb_fd, FBIO_WAITFORVSYNC, &z) < 0) {
            if (errno == ENOTTY || errno == EINVAL || errno == ENOSYS) g_vsync_on = 0;
        }
    }
    int sw_dim = (!g_bl_hw_ok && g_brightness < 100) ? g_brightness : 100;
    uint32_t rm = (uint32_t)sw_dim;
    uint32_t gm = (uint32_t)(g_night_light ? (sw_dim * 90) / 100 : sw_dim);
    uint32_t bm = (uint32_t)(g_night_light ? (sw_dim * 68) / 100 : sw_dim);
    int bpp_bytes = g_fb_bpp / 8;
    if (bpp_bytes < 2) return;
    int cw = g_scr_w < g_fb_w ? g_scr_w : g_fb_w;
    int ch = g_scr_h < g_fb_h ? g_scr_h : g_fb_h;
    int max_w = (g_fb_pitch / bpp_bytes) - g_fb_xoff;
    if (max_w < cw) cw = max_w;
    if (cw <= 0 || ch <= 0) return;
    int is_bgr_swap = (g_fb_r_off == 0 && g_fb_b_off == 16);

    for (int y = 0; y < ch; y++) {
        size_t row_off = (size_t)(y + g_fb_yoff) * (size_t)g_fb_pitch + (size_t)g_fb_xoff * (size_t)bpp_bytes;
        if (row_off + (size_t)cw * (size_t)bpp_bytes > g_fb_size) break;
        const uint32_t* s = g_backbuf + (size_t)y * (size_t)g_scr_w;
        uint8_t* dst = g_fb_map + row_off;
        if (g_fb_bpp == 32) {
            if (sw_dim == 100 && !g_night_light && !is_bgr_swap) {
                memcpy(dst, s, (size_t)cw * 4u);
            } else {
                uint32_t* d = (uint32_t*)dst;
                for (int x = 0; x < cw; x++) {
                    uint32_t c = s[x];
                    uint32_t r = (((c >> 16) & 0xFFu) * rm) / 100u;
                    uint32_t g = (((c >> 8)  & 0xFFu) * gm) / 100u;
                    uint32_t b = ((c & 0xFFu) * bm) / 100u;
                    d[x] = is_bgr_swap ? ((b << 16) | (g << 8) | r) : ((r << 16) | (g << 8) | b);
                }
            }
        } else if (g_fb_bpp == 24) {
            for (int x = 0; x < cw; x++) {
                uint32_t c = s[x];
                uint8_t r = (uint8_t)((((c >> 16) & 0xFFu) * rm) / 100u);
                uint8_t g = (uint8_t)((((c >> 8)  & 0xFFu) * gm) / 100u);
                uint8_t b = (uint8_t)(((c & 0xFFu) * bm) / 100u);
                if (is_bgr_swap) { dst[x*3+0] = r; dst[x*3+1] = g; dst[x*3+2] = b; }
                else             { dst[x*3+0] = b; dst[x*3+1] = g; dst[x*3+2] = r; }
            }
        } else if (g_fb_bpp == 16) {
            uint16_t* d = (uint16_t*)dst;
            for (int x = 0; x < cw; x++) {
                uint32_t c = s[x];
                uint32_t r = (((c >> 16) & 0xFFu) * rm) / 100u;
                uint32_t g = (((c >> 8)  & 0xFFu) * gm) / 100u;
                uint32_t b = ((c & 0xFFu) * bm) / 100u;
                d[x] = (uint16_t)(((r & 0xF8u) << 8) | ((g & 0xFCu) << 3) | ((b & 0xF8u) >> 3));
            }
        }
    }
    /* Trigger DRM fbdev damage/frontbuffer flush on Intel i915 / simpledrm */
    (void)ioctl(g_fb_fd, FBIOPAN_DISPLAY, &g_fb_vi);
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
static void spawn_detached(char* const argv[]) {
    pid_t pid = fork();
    if (pid == 0) {
        pid_t gpid = fork();
        if (gpid == 0) {
            int dn = open("/dev/null", O_RDWR);
            if (dn >= 0) { dup2(dn,0); dup2(dn,1); dup2(dn,2); close(dn); }
            execvp(argv[0], argv);
            _exit(127);
        }
        _exit(0);
    } else if (pid > 0) {
        int st = 0;
        waitpid(pid, &st, 0);
    }
}
static void audio_apply_volume(void) {
    if (g_headless) return;
    if (g_sound_muted || g_volume_pct <= 0) {
        char* av[] = {"amixer","-q","sset","Master","mute",NULL}; spawn_detached(av);
        char* pv[] = {"pactl","set-sink-mute","@DEFAULT_SINK@","1",NULL}; spawn_detached(pv);
    } else {
        char ps[16]; snprintf(ps, sizeof(ps), "%d%%", g_volume_pct);
        char* av[] = {"amixer","-q","sset","Master","unmute",ps,NULL}; spawn_detached(av);
        char* pm[] = {"pactl","set-sink-mute","@DEFAULT_SINK@","0",NULL}; spawn_detached(pm);
        char* pv[] = {"pactl","set-sink-volume","@DEFAULT_SINK@",ps,NULL}; spawn_detached(pv);
    }
}
static void play_sound_async(const char* name) {
    if (g_headless || g_sound_muted || g_volume_pct <= 0) return;
    char p[160]; snprintf(p, sizeof(p), "%s/%s.wav", KOS_SOUNDS_DIR, name); char* av[] = {"aplay","-q",p,NULL}; spawn_detached(av);
}
static void play_sound_sync(const char* name) {
    if (g_headless || g_sound_muted || g_volume_pct <= 0) return;
    char p[160]; snprintf(p, sizeof(p), "%s/%s.wav", KOS_SOUNDS_DIR, name);
    pid_t pid = fork(); if (pid == 0) { int dn = open("/dev/null", O_RDWR); if (dn >= 0) { dup2(dn,0); dup2(dn,1); dup2(dn,2); close(dn); } execlp("aplay","aplay","-q",p,(char*)NULL); _exit(127); }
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
    for (int r = y; r < y + h; r++) { uint32_t* row = g_backbuf + r * g_scr_w + x; for (int i = 0; i < w; i++) row[i] = c; }
}
static void fill_hgrad(int x, int y, int w, int h, uint32_t c0, uint32_t c1) {
    if (w <= 0 || h <= 0) return;
    for (int i = 0; i < w; i++) { uint32_t col = rgb_lerp(c0, c1, i, w); int px = x + i; if ((uint32_t)px < (uint32_t)g_scr_w) for (int r = y; r < y + h; r++) if ((uint32_t)r < (uint32_t)g_scr_h) g_backbuf[r * g_scr_w + px] = col; }
}
static void draw_soft_shadow(int x, int y, int w, int h) {
    for (int r = y + 6; r < y + h + 6; r++) if ((uint32_t)r < (uint32_t)g_scr_h) for (int c = x + w; c < x + w + 6; c++) if ((uint32_t)c < (uint32_t)g_scr_w) g_backbuf[r*g_scr_w+c] = ((g_backbuf[r*g_scr_w+c] >> 1) & 0x007F7F7Fu);
    for (int r = y + h; r < y + h + 6; r++) if ((uint32_t)r < (uint32_t)g_scr_h) for (int c = x + 6; c < x + w; c++) if ((uint32_t)c < (uint32_t)g_scr_w) g_backbuf[r*g_scr_w+c] = ((g_backbuf[r*g_scr_w+c] >> 1) & 0x007F7F7Fu);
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
    for (int g = 0; g < 2000; g++) { put_px(x0, y0, c); if (x0 == x1 && y0 == y1) break; int e2 = err * 2; if (e2 >= dy) { err += dy; x0 += sx; } if (e2 <= dx) { err += dx; y0 += sy; } }
}
static int text_width(const char* s, int mono) { int w = 0; while (*s) { uint8_t ch = (uint8_t)*s++; w += mono ? 8 : FONT_W[ch]; } return w; }
static void draw_text(int x, int y, const char* s, uint32_t col, int mono) {
    while (*s) { uint8_t ch = (uint8_t)*s++; for (int r = 0; r < 16; r++) { uint16_t bits = FONT_DATA[ch][r]; if (!bits) continue; for (int c = 0; c < 16; c++) if (bits & (1u << c)) put_px(x + c, y + r, col); } x += mono ? 8 : FONT_W[ch]; }
}
static void draw_text_bold(int x, int y, const char* s, uint32_t col, int mono) { draw_text(x, y, s, col, mono); draw_text(x + 1, y, s, col, mono); }
static void draw_icon(int x, int y, int icon_id) { const uint8_t* d = ICONS[icon_id]; for (int r = 0; r < 32; r++) for (int c = 0; c < 32; c++) { uint8_t p = d[r*32+c]; if (p != 255) put_px(x+c, y+r, ICON_PAL32[p&15]); } }
static void draw_button(int x, int y, int w, int h, const char* lbl) { draw_bevel_box(x, y, w, h, C_FACE, 0); draw_text(x + (w - text_width(lbl, 0)) / 2, y + (h - 15) / 2, lbl, C_INK, 0); }
static void draw_toggle_btn(int x, int y, int w, int h, const char* lbl, int act) { draw_bevel_box(x, y, w, h, act ? C_NAVY : C_FACE, act); draw_text(x + (w - text_width(lbl, 0)) / 2, y + (h - 15) / 2, lbl, act ? C_WHITE : C_INK, 0); }
static int in_rect(int px, int py, int x, int y, int w, int h) { return (px >= x && px < x + w && py >= y && py < y + h); }

static void draw_window_frame(int x, int y, int w, int h, const char* title, int active) {
    draw_soft_shadow(x, y, w, h); draw_bevel_box(x, y, w, h, C_FACE, 0);
    fill_hgrad(x + 4, y + 4, w - 8, 24, active ? C_NAVY : C_INACT_L, active ? C_SKY : C_INACT_R);
    draw_text_bold(x + 12, y + 8, title, active ? C_WHITE : C_LIGHT, 0);
    int mx = x + w - 45, by = y + 7; draw_bevel_box(mx, by, 18, 18, C_FACE, 0); fill_rect(mx + 4, by + 12, 9, 2, C_BLACK);
    int cx = x + w - 25; draw_bevel_box(cx, by, 18, 18, C_FACE, 0);
    draw_line(cx+5, by+5, cx+12, by+12, C_BLACK); draw_line(cx+6, by+5, cx+12, by+11, C_BLACK);
    draw_line(cx+12, by+5, cx+5, by+12, C_BLACK); draw_line(cx+11, by+5, cx+5, by+11, C_BLACK);
}
static int hit_min_btn  (int mx, int my, int x, int y, int w) { return in_rect(mx, my, x + w - 45, y + 7, 18, 18); }
static int hit_close_btn(int mx, int my, int x, int y, int w) { return in_rect(mx, my, x + w - 25, y + 7, 18, 18); }
static int hit_titlebar (int mx, int my, int x, int y, int w) { return in_rect(mx, my, x + 4, y + 4, w - 52, 24); }

/* ---------------- Include Modular Subsystems (VPN, Webcam+Mic, PowerPoint Pro!) ---------------- */
#include "kos27_vpn.h"
#include "kos27_media.h"
#include "kos27_ppt.h"
#include "kos27_bt.h"
#include "kos27_daily.h"

/* ---------------- Accurate ACPI Battery ---------------- */
typedef struct { int present, on_ac, charging, pct, mins_to_full, mins_to_empty; char name[32]; } BatState;
static BatState g_bat = {0, 1, 0, -1, -1, -1, ""};

static void battery_poll(void) {
    if (g_headless) { g_bat.present=1; g_bat.on_ac=1; g_bat.charging=1; g_bat.pct=62; g_bat.mins_to_full=38; g_bat.mins_to_empty=-1; strcpy(g_bat.name,"BAT0"); return; }
    char bat_dir[160] = ""; int mains_online = -1;
    DIR* d = opendir("/sys/class/power_supply");
    if (d) {
        struct dirent* e;
        while ((e = readdir(d)) != NULL) {
            if (e->d_name[0] == '.') continue;
            char tp[200], tv[32]; snprintf(tp, sizeof(tp), "/sys/class/power_supply/%.80s/type", e->d_name); read_sysfs_str(tp, tv, sizeof(tv));
            if (strcmp(tv, "Battery") == 0 && !bat_dir[0]) { snprintf(bat_dir, sizeof(bat_dir), "/sys/class/power_supply/%.80s", e->d_name); snprintf(g_bat.name, sizeof(g_bat.name), "%.30s", e->d_name); }
            else if (strcmp(tv, "Mains") == 0) { char op[200]; snprintf(op, sizeof(op), "/sys/class/power_supply/%.80s/online", e->d_name); mains_online = (int)read_sysfs_long(op, -1); }
        }
        closedir(d);
    }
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
    FILE* p = popen("lspci 2>/dev/null | grep -i -E 'network|wireless|wi-fi' | head -n 1 | cut -d: -f3-", "r");
    if (p) { char buf[128] = {0}; if (fgets(buf, sizeof(buf), p)) { char* s = buf; while (*s == ' ') s++; size_t l = strlen(s); while (l>0&&(s[l-1]=='\n'||s[l-1]=='\r')) s[--l]=0; if (l > 2) utf8_to_cp1251(s, g_wifi_hw, sizeof(g_wifi_hw)); } pclose(p); }
}
static void* wifi_scan_thread(void* arg) {
    (void)arg;
    if (g_headless) {
        pthread_mutex_lock(&g_wifi_mtx); g_wifi_cnt = 2;
        strcpy(g_wifi_nets[0].ssid_cp,"Home_WiFi_5G"); g_wifi_nets[0].signal=94; g_wifi_nets[0].secured=1; g_wifi_nets[0].active=1;
        strcpy(g_wifi_nets[1].ssid_cp,"Keenetic-420"); g_wifi_nets[1].signal=72; g_wifi_nets[1].secured=1; g_wifi_nets[1].active=0;
        g_wifi_connected=1; strcpy(g_wifi_cur_ssid,"Home_WiFi_5G"); strcpy(g_wifi_status,"\317\356\344\352\353\376\367\345\355\356: Home_WiFi_5G");
        g_wifi_busy=0; g_need_redraw=1; pthread_mutex_unlock(&g_wifi_mtx); return NULL;
    }
    char* unblk[] = {"nmcli","radio","wifi","on",NULL}; spawn_detached(unblk);
    FILE* fp = popen("nmcli -t -f IN-USE,SSID,SIGNAL,SECURITY dev wifi list --rescan yes 2>/dev/null", "r");
    WifiItem tmp[WIFI_MAX]; memset(tmp, 0, sizeof(tmp)); int cnt = 0, conn = 0; char cur_cp[40] = "";
    if (fp) {
        char line[256];
        while (fgets(line, sizeof(line), fp) && cnt < WIFI_MAX) {
            size_t l = strlen(line); while (l>0&&(line[l-1]=='\n'||line[l-1]=='\r')) line[--l]=0;
            char* p1 = strchr(line,':'); if (!p1) continue; *p1++=0; char* p2 = strchr(p1,':'); if (!p2) continue; *p2++=0; char* p3 = strchr(p2,':'); if (!p3) continue; *p3++=0;
            if (!p1[0]) continue;
            int dup=0; for (int i=0;i<cnt;i++) if (strcmp(tmp[i].ssid_utf8,p1)==0){dup=1;break;} if (dup) continue;
            snprintf(tmp[cnt].ssid_utf8, sizeof(tmp[cnt].ssid_utf8), "%.62s", p1); utf8_to_cp1251(p1, tmp[cnt].ssid_cp, 40);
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
    g_wifi_busy = 0; g_need_redraw = 1; pthread_mutex_unlock(&g_wifi_mtx); return NULL;
}
typedef struct { char ssid[64], pass[64]; } WifiConnArgs;
static void* wifi_connect_thread(void* varg) {
    WifiConnArgs* a = (WifiConnArgs*)varg; pid_t pid = fork(); int ok = 0;
    if (pid == 0) { int dn = open("/dev/null", O_WRONLY); if (dn>=0){dup2(dn,1);dup2(dn,2);close(dn);} if (a->pass[0]){char* av[]={"nmcli","dev","wifi","connect",a->ssid,"password",a->pass,NULL};execvp("nmcli",av);} else {char* av[]={"nmcli","dev","wifi","connect",a->ssid,NULL};execvp("nmcli",av);} _exit(127); }
    else if (pid > 0) { int st = 0; waitpid(pid, &st, 0); ok = (WIFEXITED(st) && WEXITSTATUS(st) == 0); }
    char sc[40]; utf8_to_cp1251(a->ssid, sc, 40); free(a);
    pthread_mutex_lock(&g_wifi_mtx);
    if (ok) { g_wifi_connected=1; snprintf(g_wifi_cur_ssid,sizeof(g_wifi_cur_ssid),"%.38s",sc); snprintf(g_wifi_status,sizeof(g_wifi_status),"\317\356\344\352\353\376\367\345\355\356 \352 Wi-Fi: %.38s",sc); play_sound_async("connect"); }
    else { strcpy(g_wifi_status,"\316\370\350\341\352\340 \357\356\344\352\353\376\367\345\355\350\377. \317\360\356\342\345\360\374\362\345 \357\340\360\356\353\374."); play_sound_async("error"); }
    g_wifi_busy=0; g_need_redraw=1; pthread_mutex_unlock(&g_wifi_mtx); return NULL;
}
static void wifi_start_scan(void) { pthread_mutex_lock(&g_wifi_mtx); if (g_wifi_busy){pthread_mutex_unlock(&g_wifi_mtx);return;} g_wifi_busy=1; strcpy(g_wifi_status,"\317\356\350\361\352 \361\345\362\345\351 Wi-Fi..."); pthread_mutex_unlock(&g_wifi_mtx); pthread_t th; pthread_create(&th,NULL,wifi_scan_thread,NULL); pthread_detach(th); }
static void wifi_start_connect(void) { pthread_mutex_lock(&g_wifi_mtx); if (g_wifi_busy||g_wifi_cnt<=0||g_wifi_sel>=g_wifi_cnt){pthread_mutex_unlock(&g_wifi_mtx);return;} g_wifi_busy=1; strcpy(g_wifi_status,"\317\356\344\352\353\376\367\345\355\350\345..."); WifiConnArgs* a=(WifiConnArgs*)calloc(1,sizeof(WifiConnArgs)); snprintf(a->ssid,sizeof(a->ssid),"%.62s",g_wifi_nets[g_wifi_sel].ssid_utf8); cp1251_to_utf8(g_wifi_pass,a->pass,64); pthread_mutex_unlock(&g_wifi_mtx); pthread_t th; pthread_create(&th,NULL,wifi_connect_thread,a); pthread_detach(th); }

/* ---------------- Persistent Config & Setup ---------------- */
static int g_in_setup = 0, g_setup_step = 0, g_key_ok = 0, g_wallpaper = 0, g_mouse_sens = 1, g_kbd_ru = 1;
static char g_key_buf[24] = "", g_key_msg[64] = "", g_username[24] = "\317\356\353\374\347\356\342\340\362\345\353\374", g_cpu_brand[64] = "Intel Core i5-5200U", g_settings_msg[64] = "";
static const int MOUSE_SENS_NUM[5] = { 1, 2, 3, 4, 6 };
static const char* MOUSE_SENS_LABELS[5] = { "0.5x","1.0x","1.5x","2.0x","3.0x" };

static int validate_key_div7(const char* s) { int d=0, r=0, nz=0; for (int i=0;s[i];i++) { char c=s[i]; if (c=='-'||c==' ') continue; if (c<'0'||c>'9') return -1; int v=c-'0'; if (v) nz=1; r=(r*10+v)%7; d++; } return (d<1||!nz)?-1:r; }
static void detect_cpu(void) { FILE* f = fopen("/proc/cpuinfo","r"); if (!f) return; char ln[160]; while (fgets(ln,sizeof(ln),f)) if (strncmp(ln,"model name",10)==0) { char* p=strchr(ln,':'); if (p) { p++; while (*p==' ') p++; size_t l=strlen(p); while (l>0&&(p[l-1]=='\n'||p[l-1]=='\r')) p[--l]=0; snprintf(g_cpu_brand,sizeof(g_cpu_brand),"%.62s",p); break; } } fclose(f); }
static void ensure_drive_c(void) {
    mkdir(KOS_DATA_DIR,0755); mkdir(KOS_DRIVE_C,0755); mkdir(KOS_TRASH_DIR,0755);
    char dl[160]; snprintf(dl, sizeof(dl), "%s/Zagruzki", KOS_DRIVE_C); mkdir(dl, 0755);
    (void)symlink(dl, "/var/lib/kos27/Downloads");
    char p[160]; snprintf(p, sizeof(p), "%s/Zametki.txt", KOS_DRIVE_C);
    if (access(p, F_OK) != 0) { FILE* f = fopen(p,"w"); if (f) { fprintf(f, "\313\350\367\355\373\345 \347\340\354\345\362\352\350 (%s)\n-------------------------\n1. \302\361\362\340\342\374\362\345 VPN-\361\361\373\353\352\363 \342 \356\352\355\345 \253VPN-\352\353\350\345\355\362\273 (\350\353\350 \342 C:\\vpn.txt)\n2. \316\362\352\360\356\351\362\345 \253\312\340\354\345\360\340 \350 \354\350\352\360\356\364\356\355\273 \344\353\377 \364\356\362\356 \350 \347\340\357\350\361\350 \343\356\353\356\361\340\n3. \317\356\357\360\356\341\363\351\362\345 \355\356\342\373\351 \363\344\356\341\355\373\351 \253\317\360\345\347\345\355\362\340\366\350\350 (PowerPoint)\273!\n", g_username); fclose(f); } }
    snprintf(p, sizeof(p), "%s/vpn.txt", KOS_DRIVE_C);
    if (access(p, F_OK) != 0) { FILE* f = fopen(p,"w"); if (f) { fprintf(f, "\n"); fclose(f); } }
}
static int config_load(void) {
    FILE* f = fopen(KOS_CFG_PATH,"r"); if (!f) return 0; char ln[128]; int inst = 0;
    while (fgets(ln, sizeof(ln), f)) {
        size_t l = strlen(ln); while (l>0&&(ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l]=0;
        if (strncmp(ln,"installed=",10)==0) inst=atoi(ln+10);
        else if (strncmp(ln,"wallpaper=",10)==0) g_wallpaper=atoi(ln+10)%6;
        else if (strncmp(ln,"mouse_sens=",11)==0) g_mouse_sens=atoi(ln+11)%5;
        else if (strncmp(ln,"volume=",7)==0) g_volume_pct=atoi(ln+7);
        else if (strncmp(ln,"muted=",6)==0) g_sound_muted=atoi(ln+6);
        else if (strncmp(ln,"brightness=",11)==0) g_brightness=atoi(ln+11);
        else if (strncmp(ln,"night=",6)==0) g_night_light=atoi(ln+6);
        else if (strncmp(ln,"vsync=",6)==0) g_vsync_on=atoi(ln+6);
        else if (strncmp(ln,"kbd_ru=",7)==0) g_kbd_ru=atoi(ln+7);
        else if (strncmp(ln,"user=",5)==0 && ln[5]) snprintf(g_username,sizeof(g_username),"%.22s",ln+5);
    }
    fclose(f); if (g_volume_pct<0) g_volume_pct=0; if (g_volume_pct>100) g_volume_pct=100; if (g_brightness<10) g_brightness=10; if (g_brightness>100) g_brightness=100;
    return inst == 1;
}
static int config_save(void) {
    mkdir(KOS_DATA_DIR,0755); FILE* f = fopen(KOS_CFG_PATH,"w"); if (!f) return 0;
    fprintf(f,"installed=1\nwallpaper=%d\nmouse_sens=%d\nvolume=%d\nmuted=%d\nbrightness=%d\nnight=%d\nvsync=%d\nkbd_ru=%d\nuser=%s\n",
            g_wallpaper, g_mouse_sens, g_volume_pct, g_sound_muted, g_brightness, g_night_light, g_vsync_on, g_kbd_ru, g_username);
    fclose(f); sync(); return 1;
}

/* ---------------- Games, Browser, Notepad, Paint, Calc, FileMgr, CMD ---------------- */
#define MN_W 10
#define MN_H 10
#define MN_MINES 15
typedef struct { uint8_t mine[MN_H][MN_W], open[MN_H][MN_W], flag[MN_H][MN_W], adj[MN_H][MN_W]; int state, flag_mode, flags_left, inited; } MinesState;
static MinesState g_mines;
static void mines_new(void) {
    srand((unsigned)time(NULL)^(unsigned)getpid()); memset(&g_mines,0,sizeof(g_mines)); g_mines.inited=1; g_mines.flags_left=MN_MINES;
    int p=0; while (p<MN_MINES) { int r=rand()%MN_H, c=rand()%MN_W; if (!g_mines.mine[r][c]){g_mines.mine[r][c]=1;p++;} }
    for (int r=0;r<MN_H;r++) for (int c=0;c<MN_W;c++) if (!g_mines.mine[r][c]) { uint8_t cnt=0; for (int dr=-1;dr<=1;dr++) for (int dc=-1;dc<=1;dc++){int nr=r+dr,nc=c+dc; if (nr>=0&&nr<MN_H&&nc>=0&&nc<MN_W&&g_mines.mine[nr][nc]) cnt++;} g_mines.adj[r][c]=cnt; }
}
static void mines_open(int sr, int sc) {
    if (g_mines.state!=0||sr<0||sr>=MN_H||sc<0||sc>=MN_W||g_mines.open[sr][sc]||g_mines.flag[sr][sc]) return;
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
    if (strncmp(query,"wiki:",5)==0) { char q_utf[128]; cp1251_to_utf8(query+5,q_utf,sizeof(q_utf)); for (int i=0;q_utf[i];i++) if (q_utf[i]==' ') q_utf[i]='_'; snprintf(url,sizeof(url),"https://ru.wikipedia.org/api/rest_v1/page/summary/%s",q_utf); }
    else if (strncmp(query,"http://",7)==0||strncmp(query,"https://",8)==0) snprintf(url,sizeof(url),"%.250s",query);
    else snprintf(url,sizeof(url),"https://%.240s",query);
    free(query);
    char cmd[560];
    const char* pflag = g_vpn_connected ? "--proxy socks5h://127.0.0.1:10808" : "";
    snprintf(cmd, sizeof(cmd), "curl -sL %s --max-time 8 -A 'KOS27/14' '%s' 2>/dev/null | sed 's/<[^>]*>/ /g; s/\"extract\":\"/\\n--- \\n/g' | tr -s ' \\t' ' ' | head -c 16000", pflag, url);
    FILE* fp = popen(cmd,"r"); char raw[16384]={0}; size_t nr = fp ? fread(raw,1,sizeof(raw)-1,fp) : 0; if (fp) pclose(fp);
    raw[nr]=0; char cp[16384]; utf8_to_cp1251(raw, cp, sizeof(cp));
    pthread_mutex_lock(&g_br_mtx); g_br_lcnt=0; g_br_scroll=0;
    if (nr==0) { strcpy(g_br_lines[g_br_lcnt++],"\315\345 \363\344\340\353\356\361\374 \347\340\343\360\363\347\350\362\374 \361\362\360\340\355\350\366\363. \317\360\356\342\345\360\374\362\345 Wi-Fi \350\353\350 VPN."); strcpy(g_br_status,"\315\345\362 \361\356\345\344\350\355\345\355\350\377."); }
    else {
        const char* p = cp;
        while (*p && g_br_lcnt < BR_MAX_LINES) { while (*p==' '||*p=='\r'||*p=='\n') p++; if (!*p) break; char l[92]; int len=0; while (*p&&*p!='\n'&&*p!='\r'&&len<80) l[len++]=*p++; l[len]=0; if (len>0) strcpy(g_br_lines[g_br_lcnt++], l); }
        strcpy(g_br_status, g_vpn_connected ? "\307\340\343\360\363\346\345\355\356 \367\345\360\345\347 VPN." : "\307\340\343\360\363\346\345\355\356 \367\345\360\345\347 Wi-Fi.");
    }
    g_br_busy=0; g_need_redraw=1; pthread_mutex_unlock(&g_br_mtx); return NULL;
}
static void browser_go(const char* u) { pthread_mutex_lock(&g_br_mtx); if (g_br_busy){pthread_mutex_unlock(&g_br_mtx);return;} g_br_busy=1; strcpy(g_br_status,"\307\340\343\360\363\347\352\340..."); char* q=strdup(u); pthread_mutex_unlock(&g_br_mtx); pthread_t th; pthread_create(&th,NULL,browser_fetch_thread,q); pthread_detach(th); }

static char g_note_file[44] = "Zametki.txt", g_note_buf[4096] = "", g_note_st[72] = "\303\356\362\356\342\356"; static int g_note_len = 0;
#define PAINT_W 480
#define PAINT_H 300
static uint32_t g_paint_buf[PAINT_W * PAINT_H], g_paint_col = C_NAVY; static int g_paint_sz = 3, g_paint_inited = 0;
static int32_t g_calc_acc = 0, g_calc_cur = 0; static char g_calc_op = 0; static int g_calc_new = 1, g_calc_err = 0;

/* Enhanced Everyday Explorer (C:, \307\340\343\360\363\347\352\350, External USB/HDD D:, E:, F: + Copy/Paste + Trash!) */
typedef struct { char name[52]; int is_dir; uint64_t size; } FmEntry;
static FmEntry g_fm_entries[48];
static int  g_fm_ecnt = 0, g_fm_sel = 0;
static int  g_fm_drive_idx = -1; /* -1 = C:, -2 = C:\Zagruzki, 0..3 = External D:/E:/F:/G: */
static char g_fm_cur_dir[180] = KOS_DRIVE_C;
static char g_fm_copy_src[240] = "", g_fm_copy_name[52] = "";
static char g_fm_status[80] = "\303\356\362\356\342\356";
static int  g_newfile_seq = 1;

static void fm_select_drive(int didx) {
    g_fm_drive_idx = didx;
    if (didx == -1) snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%s", KOS_DRIVE_C);
    else if (didx == -2) { snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%s/Zagruzki", KOS_DRIVE_C); mkdir(g_fm_cur_dir, 0755); }
    else if (didx >= 0 && didx < g_ext_cnt) snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%.160s", g_ext_drives[didx].mount);
    else { g_fm_drive_idx = -1; snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%s", KOS_DRIVE_C); }
}

static void fm_refresh(void) {
    g_fm_ecnt = 0;
    DIR* d = opendir(g_fm_cur_dir);
    if (!d) { fm_select_drive(-1); d = opendir(g_fm_cur_dir); if (!d) return; }
    struct dirent* e;
    while ((e = readdir(d)) != NULL && g_fm_ecnt < 48) {
        if (e->d_name[0] == '.') continue;
        FmEntry* fe = &g_fm_entries[g_fm_ecnt++];
        snprintf(fe->name, sizeof(fe->name), "%.50s", e->d_name);
        char fp[256]; snprintf(fp, sizeof(fp), "%.175s/%.50s", g_fm_cur_dir, e->d_name);
        struct stat st;
        if (stat(fp, &st) == 0) { fe->is_dir = S_ISDIR(st.st_mode) ? 1 : 0; fe->size = (uint64_t)st.st_size; }
        else { fe->is_dir = 0; fe->size = 0; }
    }
    closedir(d);
    if (g_fm_sel >= g_fm_ecnt) g_fm_sel = 0;
}

static void fm_copy_selected(void) {
    if (g_fm_ecnt <= 0 || g_fm_sel >= g_fm_ecnt || g_fm_entries[g_fm_sel].is_dir) { strcpy(g_fm_status, "\302\373\341\345\360\350\362\345 \364\340\351\353 \344\353\377 \352\356\357\350\360\356\342\340\355\350\377."); return; }
    snprintf(g_fm_copy_src, sizeof(g_fm_copy_src), "%.175s/%.50s", g_fm_cur_dir, g_fm_entries[g_fm_sel].name);
    snprintf(g_fm_copy_name, sizeof(g_fm_copy_name), "%.50s", g_fm_entries[g_fm_sel].name);
    snprintf(g_fm_status, sizeof(g_fm_status), "\321\352\356\357\350\360\356\342\340\355\356: %.42s", g_fm_copy_name);
    play_sound_async("click");
}

static void fm_paste_here(void) {
    if (!g_fm_copy_src[0] || !g_fm_copy_name[0]) { strcpy(g_fm_status, "\301\363\364\345\360 \364\340\351\353\356\342 \357\363\361\362."); return; }
    char dst[256]; snprintf(dst, sizeof(dst), "%.175s/%.50s", g_fm_cur_dir, g_fm_copy_name);
    if (strcmp(dst, g_fm_copy_src) == 0) snprintf(dst, sizeof(dst), "%.175s/Copy_%.44s", g_fm_cur_dir, g_fm_copy_name);
    FILE* fi = fopen(g_fm_copy_src, "rb"); if (!fi) { strcpy(g_fm_status, "\310\361\365\356\344\355\373\351 \364\340\351\353 \355\345 \355\340\351\344\345\355."); return; }
    FILE* fo = fopen(dst, "wb"); if (!fo) { fclose(fi); strcpy(g_fm_status, "\315\345\362 \357\360\340\342 \347\340\357\350\361\350 \355\340 \344\350\361\352."); return; }
    char buf[16384]; size_t n; while ((n = fread(buf, 1, sizeof(buf), fi)) > 0) fwrite(buf, 1, n, fo);
    fclose(fi); fclose(fo); sync(); fm_refresh(); sys_poll_stats();
    snprintf(g_fm_status, sizeof(g_fm_status), "\302\361\362\340\342\353\345\355\356: %.42s", g_fm_copy_name);
    play_sound_async("ding");
}

static void fm_new_txt_file(void) {
    char fn[32], fp[256];
    snprintf(fn, sizeof(fn), "Noviy_%02d.txt", g_newfile_seq++);
    snprintf(fp, sizeof(fp), "%.175s/%s", g_fm_cur_dir, fn);
    FILE* f = fopen(fp, "w"); if (f) { fprintf(f, "\315\356\342\373\351 \344\356\352\363\354\345\355\362 KOS27\n"); fclose(f); sync(); fm_refresh(); snprintf(g_fm_status, sizeof(g_fm_status), "\321\356\347\344\340\355 \364\340\351\353: %s", fn); play_sound_async("ding"); }
}

static void fm_delete_selected_to_trash(void) {
    if (g_fm_ecnt <= 0 || g_fm_sel >= g_fm_ecnt || g_fm_entries[g_fm_sel].is_dir) { strcpy(g_fm_status, "\302\373\341\345\360\350\362\345 \364\340\351\353 \344\353\377 \363\344\340\353\345\355\350\377."); return; }
    char fp[256]; snprintf(fp, sizeof(fp), "%.175s/%.50s", g_fm_cur_dir, g_fm_entries[g_fm_sel].name);
    if (trash_move_file(fp, g_fm_entries[g_fm_sel].name)) {
        snprintf(g_fm_status, sizeof(g_fm_status), "\316\362\357\360\340\342\353\345\355\356 \342 \312\356\360\347\350\355\363: %.40s", g_fm_entries[g_fm_sel].name);
        fm_refresh(); sys_poll_stats(); play_sound_async("click");
    }
}

static char g_cmd_lines[16][76]; static int g_cmd_cnt = 0; static char g_cmd_in[64] = "";

/* fm_refresh defined above */
static void notepad_open_path(const char* dir, const char* name) { snprintf(g_note_file,sizeof(g_note_file),"%.42s",name); char p[256]; snprintf(p,sizeof(p),"%.175s/%.42s",dir,g_note_file); FILE* f=fopen(p,"r"); g_note_len=0; g_note_buf[0]=0; if (f){g_note_len=(int)fread(g_note_buf,1,sizeof(g_note_buf)-1,f);g_note_buf[g_note_len]=0;fclose(f);} snprintf(g_note_st,sizeof(g_note_st),"\316\362\352\360\373\362: %.42s",g_note_file); }
static void notepad_open(const char* name) { notepad_open_path(KOS_DRIVE_C, name); }
static void notepad_save(void) { char p[160]; snprintf(p,sizeof(p),"%s/%s",KOS_DRIVE_C,g_note_file); FILE* f=fopen(p,"w"); if (f){fwrite(g_note_buf,1,(size_t)g_note_len,f);fclose(f);sync();snprintf(g_note_st,sizeof(g_note_st),"\321\356\365\360\340\355\345\355\356: C:\\%.42s",g_note_file);play_sound_async("ding");} }
static void paint_clear(void) { for (int i=0;i<PAINT_W*PAINT_H;i++) g_paint_buf[i]=C_WHITE; g_paint_inited=1; }
static void paint_stamp(int cx, int cy) { int r0=g_paint_sz/2; for (int dy=-r0;dy<=r0;dy++) for (int dx=-r0;dx<=r0;dx++){int x=cx+dx,y=cy+dy; if (x>=0&&x<PAINT_W&&y>=0&&y<PAINT_H) g_paint_buf[y*PAINT_W+x]=g_paint_col;} }
static void calc_press(char k) {
    if (k=='C'){g_calc_acc=0;g_calc_cur=0;g_calc_op=0;g_calc_new=1;g_calc_err=0;play_sound_async("click");return;}
    if (k=='E'){g_calc_cur=0;g_calc_new=1;g_calc_err=0;play_sound_async("click");return;}
    if (g_calc_err) return;
    if (k>='0'&&k<='9'){if (g_calc_new){g_calc_cur=0;g_calc_new=0;} if (abs(g_calc_cur)<200000000) g_calc_cur=g_calc_cur*10+(k-'0'); play_sound_async("click");}
    else if (k=='+'||k=='-'||k=='*'||k=='/'){g_calc_acc=g_calc_cur;g_calc_op=k;g_calc_new=1;play_sound_async("click");}
    else if (k=='='||k=='\n'){ if (g_calc_op=='+') g_calc_cur=g_calc_acc+g_calc_cur; else if (g_calc_op=='-') g_calc_cur=g_calc_acc-g_calc_cur; else if (g_calc_op=='*') g_calc_cur=g_calc_acc*g_calc_cur; else if (g_calc_op=='/'){if (g_calc_cur==0) g_calc_err=1; else g_calc_cur=g_calc_acc/g_calc_cur;} g_calc_op=0;g_calc_new=1;play_sound_async("click"); }
    else if (k=='\b') g_calc_cur/=10;
}

/* ---------------- Multi-Window Manager (18 Apps!) ---------------- */
enum AppId {
    APP_MYPC=0, APP_TRASH=1, APP_SETTINGS=2, APP_IE=3, APP_VPN=4,
    APP_CAMERA=5, APP_PPT=6, APP_MINES=7, APP_SNAKE=8, APP_NOTEPAD=9,
    APP_PAINT=10, APP_CALC=11, APP_CALENDAR=12, APP_FILEMGR=13,
    APP_CMD=14, APP_WIFI=15, APP_BATTERY=16, APP_PHOTO=17, APP_BT=18,
    APP_TASKMGR=19, APP_MEDIA=20, APP_INSTALLER=21, APP_COUNT=22,
    ACT_CHROMIUM=100, ACT_YOUTUBE=101, ACT_SCREENSHOT=102
};
static const char* APP_TITLES[APP_COUNT] = {
    "\314\356\351 \352\356\354\357\374\376\362\345\360","\312\356\360\347\350\355\340","\315\340\361\362\360\356\351\352\350","\310\355\362\345\360\355\345\362","VPN-\352\353\350\345\355\362",
    "\312\340\354\345\360\340 \350 \354\350\352\360\356\364\356\355","\317\360\345\347\345\355\362\340\366\350\350","\321\340\357\270\360","\307\354\345\351\352\340","\301\353\356\352\355\356\362",
    "\320\350\361\356\342\340\355\350\345","\312\340\353\374\352\363\353\377\362\356\360","\312\340\353\345\355\344\340\360\374","\317\360\356\342\356\344\355\350\352","\312\356\354\340\355\344\355\340\377 \361\362\360\356\352\340",
    "\321\345\362\374 \350 Wi-Fi","\301\340\362\340\360\345\377","\317\360\356\361\354\356\362\360 \364\356\362\356","Bluetooth",
    "\304\350\361\357\345\362\367\345\360 \347\340\344\340\367","\314\345\344\350\340\357\353\345\345\360","\323\361\362\340\355\356\342\352\340 \355\340 \344\350\361\352"
};
static const char* DESK_LABELS[3] = { "\314\356\351 \352\356\354\357\374\376\362\345\360", "\312\356\360\347\350\355\340", "\315\340\361\362\360\356\351\352\350" };
#define SM_CNT 17
typedef struct { const char* label; uint32_t col; int app_id, sep; } SmItem;
static const SmItem SM_ITEMS[SM_CNT] = {
    { "\301\360\340\363\347\345\360 (Chromium)",     C_CYAN,   ACT_CHROMIUM,  0 },
    { "YouTube",                C_BRED,   ACT_YOUTUBE,   0 },
    { "VPN-\352\353\350\345\355\362",             C_BGREEN, APP_VPN,       0 },
    { "Bluetooth",              C_BLUE,   APP_BT,        0 },
    { "\314\345\344\350\340\357\353\345\345\360 (MP3/MP4)",   C_PURPLE, APP_MEDIA,     1 },
    { "\312\340\354\345\360\340 \350 \354\350\352\360\356\364\356\355",      C_PURPLE, APP_CAMERA,    0 },
    { "\321\352\360\350\355\370\356\362 \375\352\360\340\355\340 (PrtSc)",C_TEAL,   ACT_SCREENSHOT,0 },
    { "\317\360\345\347\345\355\362\340\366\350\350 (PowerPoint)",C_RED,   APP_PPT,       0 },
    { "\321\340\357\270\360 (\310\343\360\340)",           C_BRED,   APP_MINES,     1 },
    { "\307\354\345\351\352\340 (\310\343\360\340)",          C_BGREEN, APP_SNAKE,     0 },
    { "\301\353\356\352\355\356\362",                C_TEAL,   APP_NOTEPAD,   1 },
    { "\320\350\361\356\342\340\355\350\345",              C_YELLOW, APP_PAINT,     0 },
    { "\312\340\353\374\352\363\353\377\362\356\360",            C_NAVY,   APP_CALC,      0 },
    { "\312\340\353\345\355\344\340\360\374 \350 \367\340\361\373",       C_BLUE,   APP_CALENDAR,  0 },
    { "\317\360\356\342\356\344\355\350\352 (C: / D:)",    C_YELLOW, APP_FILEMGR,   1 },
    { "\304\350\361\357\345\362\367\345\360 \347\340\344\340\367",        C_GREEN,  APP_TASKMGR,   0 },
    { "\312\356\354\340\355\344\355\340\377 \361\362\360\356\352\340",       C_BLACK,  APP_CMD,       0 }
};

typedef struct { int open, minimized, x, y, w, h; } KosWin;
static KosWin g_wins[APP_COUNT];
static int g_zorder[APP_COUNT], g_zcnt = 0, g_drag_app = -1, g_drag_ox = 0, g_drag_oy = 0;
static int g_desk_sel = 0, g_start_open = 0, g_start_sel = 0, g_vol_open = 0, g_brt_open = 0, g_in_sleep = 0;
static int g_cur_x = 680, g_cur_y = 380;

static void wm_init_defaults(void) {
    static const int dims[APP_COUNT][2] = {
        {580,410}, {500,360}, {580,480}, {680,480}, {600,370},
        {640,420}, {780,520}, {344,426}, {516,426}, {560,400},
        {580,406}, {300,366}, {460,340}, {620,420}, {560,350},
        {590,450}, {460,310}, {610,430}, {560,410},
        {520,440}, {560,400}, {580,370}
    };
    memset(g_wins, 0, sizeof(g_wins)); g_zcnt = 0;
    for (int i = 0; i < APP_COUNT; i++) {
        g_wins[i].w = dims[i][0] > g_scr_w - 24 ? g_scr_w - 24 : dims[i][0];
        g_wins[i].h = dims[i][1] > g_scr_h - 48 ? g_scr_h - 48 : dims[i][1];
        g_wins[i].x = 120 + (i % 5) * 40; g_wins[i].y = 26 + (i % 4) * 30;
        if (g_wins[i].x + g_wins[i].w > g_scr_w - 16) g_wins[i].x = g_scr_w - g_wins[i].w - 16;
        if (g_wins[i].y + g_wins[i].h > g_scr_h - 44) g_wins[i].y = 20;
    }
}
static int wm_top_visible(void) { for (int i = g_zcnt - 1; i >= 0; i--) { int a = g_zorder[i]; if (g_wins[a].open && !g_wins[a].minimized) return a; } return -1; }
static void wm_focus(int app) {
    if (app < 0 || app >= APP_COUNT) return;
    g_wins[app].minimized = 0;
    int pos = -1; for (int i = 0; i < g_zcnt; i++) if (g_zorder[i] == app) { pos = i; break; }
    if (pos >= 0) { for (int i = pos; i < g_zcnt - 1; i++) g_zorder[i] = g_zorder[i + 1]; g_zorder[g_zcnt - 1] = app; }
    else if (g_zcnt < APP_COUNT) g_zorder[g_zcnt++] = app;
}
static void wm_close(int app) {
    if (app < 0 || app >= APP_COUNT) return;
    if (app == APP_CAMERA) { cam_stop(); mic_monitor_stop(); }
    if (app == APP_MEDIA) media_stop();
    g_wins[app].open = 0; g_wins[app].minimized = 0;
    int pos = -1; for (int i = 0; i < g_zcnt; i++) if (g_zorder[i] == app) { pos = i; break; }
    if (pos >= 0) { for (int i = pos; i < g_zcnt - 1; i++) g_zorder[i] = g_zorder[i + 1]; g_zcnt--; }
    if (g_drag_app == app) g_drag_app = -1;
    play_sound_async("click"); g_need_redraw = 1;
}
static void wm_minimize(int app) { if (app < 0 || app >= APP_COUNT || !g_wins[app].open) return; g_wins[app].minimized = 1; if (g_drag_app == app) g_drag_app = -1; play_sound_async("click"); g_need_redraw = 1; }

static void render_all(void);
static void launch_real_browser(const char* url);
static void open_app(int app) {
    if (app == ACT_CHROMIUM)   { launch_real_browser("https://ya.ru"); return; }
    if (app == ACT_YOUTUBE)    { launch_real_browser("https://www.youtube.com"); return; }
    if (app == ACT_SCREENSHOT) { g_start_open = 0; g_vol_open = 0; g_brt_open = 0; render_all(); take_screenshot_bmp(); return; }
    if (app < 0 || app >= APP_COUNT) return;
    g_start_open = 0; g_vol_open = 0; g_brt_open = 0; g_settings_msg[0] = 0;
    int was_open = g_wins[app].open; g_wins[app].open = 1; wm_focus(app);
    if (app == APP_WIFI) wifi_start_scan();
    else if (app == APP_BT) bt_start_scan();
    else if (app == APP_MYPC) { sys_poll_stats(); ext_drives_scan(); }
    else if (app == APP_TRASH) trash_refresh();
    else if (app == APP_TASKMGR) sys_poll_stats();
    else if (app == APP_MEDIA) { ext_drives_scan(); media_refresh(); }
    else if (app == APP_INSTALLER) inst_scan_disks();
    else if (app == APP_VPN) { if (!g_vpn_link[0]) vpn_load_saved_link(); }
    else if (app == APP_CAMERA) { cam_start(); mic_monitor_start(); }
    else if (app == APP_PPT && !g_ppt.inited) ppt_init(g_username);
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

/* Seamlessly launch real Chromium Browser (YouTube, VK, Telegram, any site!) and return straight to KOS27! */
static void launch_real_browser(const char* url) {
    if (!url || !url[0]) url = "https://www.youtube.com";
    g_start_open = 0; g_vol_open = 0; g_brt_open = 0;
    if (g_headless) { show_toast("\301\360\340\363\347\345\360 Chromium (\362\345\361\362\356\342\373\351 \360\345\346\350\354)", 3); return; }
    cam_stop();
    mic_monitor_stop();
    show_power_screen("\307\340\357\363\361\352 \341\360\340\363\347\345\360\340 KOS27...");
    input_close_all();
    fb_close();

    pid_t pid = fork();
    if (pid == 0) {
        execl("/usr/local/bin/kos27-browser.sh", "kos27-browser.sh", url, (char*)NULL);
        _exit(127);
    } else if (pid > 0) {
        int st = 0; waitpid(pid, &st, 0);
    }

    /* Restore exact KOS27 desktop framebuffer & input immediately! */
    fb_init();
    input_open_all();
    battery_poll();
    g_need_redraw = 1;
}

static void launch_fullscreen_video(const char* full_path) {
    if (!full_path || !full_path[0]) return;
    if (g_headless) { show_toast("\302\350\344\345\356\357\353\345\345\360 mpv (\362\345\361\362)", 3); return; }
    cam_stop(); mic_monitor_stop();
    show_power_screen("\307\340\357\363\361\352 \342\350\344\345\356\357\353\345\345\360\340 KOS27 (\342\373\365\356\344: Esc / Q)...");
    input_close_all(); fb_close();
    pid_t pid = fork();
    if (pid == 0) { execl("/usr/local/bin/kos27-video.sh", "kos27-video.sh", full_path, (char*)NULL); _exit(127); }
    else if (pid > 0) { int st = 0; waitpid(pid, &st, 0); }
    fb_init(); input_open_all(); battery_poll(); g_need_redraw = 1;
}


static void do_sleep(void) { g_start_open=0; g_vol_open=0; g_brt_open=0; g_in_sleep=1; fill_rect(0,0,g_scr_w,g_scr_h,0x00050810u); const char* s="\321\357\377\371\350\351 \360\345\346\350\354 KOS27"; draw_text_bold((g_scr_w-text_width(s,0))/2,g_scr_h/2-12,s,0x0088A8CCu,0); fb_present(1); if (!g_headless){(void)system("systemctl suspend >/dev/null 2>&1 || echo mem > /sys/power/state 2>/dev/null"); g_in_sleep=0; battery_poll(); play_sound_async("connect"); g_need_redraw=1;} }
static void do_reboot(void)   { vpn_disconnect(); show_power_screen("\317\345\360\345\347\340\343\360\363\347\352\340 KOS27..."); play_sound_sync("shutdown"); if (!g_headless){sync();(void)system("reboot -f");} exit(0); }
static void do_poweroff(void) { vpn_disconnect(); show_power_screen("\307\340\342\345\360\370\345\355\350\345 \360\340\341\356\362\373 KOS27..."); play_sound_sync("shutdown"); if (!g_headless){sync();(void)system("poweroff -f");} exit(0); }

/* ---------------- Wallpapers, Tray Icons & Popups ---------------- */
static const char* WALLPAPER_NAMES[6] = { "\301\350\360\376\347\356\342\340\377 \352\353\340\361\361\350\352\340","\302\345\367\345\360\355\345\345 \355\345\341\356","\325\342\356\351\355\373\351 \353\345\361","\321\345\360\373\351 \343\360\340\364\350\362","\312\353\340\361\361\350\367\345\361\352\340\377 \361\345\362\352\340","\315\356\367\355\356\345 \355\345\341\356" };
static uint32_t wp_px(int wp, int x, int y) {
    if (wp == 0) return rgb_lerp(0x00246E75u, 0x00124248u, y, g_scr_h);
    if (wp == 1) return rgb_lerp(0x001D3D70u, 0x005B86B8u, y, g_scr_h);
    if (wp == 2) return rgb_lerp(0x001C4A38u, 0x000F2C22u, y, g_scr_h);
    if (wp == 3) return rgb_lerp(0x00464E58u, 0x002B3038u, y, g_scr_h);
    if (wp == 4) return ((x & 15) == 0 || (y & 15) == 0) ? 0x00345668u : 0x00274454u;
    uint32_t h = ((uint32_t)x*374761393u)^((uint32_t)y*668265263u); h=(h^(h>>13))*1274126177u;
    return ((h&1023u)==0) ? C_WHITE : rgb_lerp(0x000B1226u, 0x0018294Du, y, g_scr_h);
}
static void draw_wp_rect(int x, int y, int w, int h, int wp) {
    for (int r=y;r<y+h;r++) { if ((uint32_t)r>=(uint32_t)g_scr_h) continue; uint32_t* row=g_backbuf+r*g_scr_w+x; if (wp<=3){uint32_t c=wp_px(wp,0,r); for (int i=0;i<w;i++) if ((uint32_t)(x+i)<(uint32_t)g_scr_w) row[i]=c;} else { for (int i=0;i<w;i++) if ((uint32_t)(x+i)<(uint32_t)g_scr_w) row[i]=wp_px(wp,x+i,r);} }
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
#define SM_W     276
#define SM_ROW_H 24
#define SM_PWR_H 40
static int sm_h(void) { return 18 + SM_CNT * SM_ROW_H + 4 * 7 + SM_PWR_H; }
static int sm_y(void) { return g_scr_h - 34 - sm_h(); }
static int sm_item_y(int i) { int y = sm_y() + 8; for (int k = 0; k < i; k++) { y += SM_ROW_H; if (SM_ITEMS[k+1].sep) y += 7; } return y; }
static void draw_start_menu(void) {
    int y = sm_y(), h = sm_h(); draw_soft_shadow(SM_X, y, SM_W, h); draw_bevel_box(SM_X, y, SM_W, h, C_FACE, 0);
    for (int r = 0; r < h - 6; r++) fill_rect(SM_X+3, y+3+r, 24, 1, rgb_lerp(C_NAVY, C_BLUE, r, h));
    static const char* side = "KOS27"; for (int i = 0; side[i]; i++) { char ch[2]={side[i],0}; draw_text_bold(SM_X+10, y+h-150+i*22, ch, C_WHITE, 0); }
    for (int i = 0; i < SM_CNT; i++) {
        int iy = sm_item_y(i); if (SM_ITEMS[i].sep) { fill_rect(SM_X+32, iy-4, SM_W-38, 1, C_DARK); fill_rect(SM_X+32, iy-3, SM_W-38, 1, C_WHITE); }
        int sel = (i == g_start_sel); if (sel) fill_rect(SM_X+30, iy, SM_W-34, SM_ROW_H-1, C_NAVY);
        fill_rect(SM_X+36, iy+5, 12, 12, SM_ITEMS[i].col); draw_rect_outline(SM_X+36, iy+5, 12, 12, sel ? C_WHITE : C_BLACK);
        draw_text(SM_X+56, iy+4, SM_ITEMS[i].label, sel ? C_WHITE : C_INK, 0);
    }
    int py = y + h - SM_PWR_H; fill_rect(SM_X+30, py, SM_W-34, 1, C_DARK); fill_rect(SM_X+30, py+1, SM_W-34, 1, C_WHITE);
    draw_button(SM_X+32, py+7, 56, 26, "\321\356\355"); draw_button(SM_X+92, py+7, 92, 26, "\317\345\360\345\347\340\343\360."); draw_button(SM_X+188, py+7, 82, 26, "\302\373\352\353.");
}

/* ---------------- Per-Window Renderer ---------------- */
static void draw_single_window(int app, int active) {
    KosWin* wn = &g_wins[app]; int wx = wn->x, wy = wn->y, ww = wn->w, wh = wn->h;
    draw_window_frame(wx, wy, ww, wh, APP_TITLES[app], active);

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
        snprintf(l1, sizeof(l1), "%.64s%s", g_vpn_link, (ll <= 64) ? "_" : "");
        if (ll > 64) snprintf(l2, sizeof(l2), "%.64s_", g_vpn_link + 64);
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

        draw_button(wx+16, wy+wh-38, 174, 26, "\316\362\352\360\373\362\374 YouTube (\301\360\340\363\347\345\360)");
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
        char ml_s[24]; snprintf(ml_s, sizeof(ml_s), "\303\360\356\354\352\356\361\362\374 \342\365\356\344\340: %d%%", ml);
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

        char st[128]; snprintf(st, sizeof(st), "\321\353\340\351\344 %d/%d  |  %s", g_ppt.cur + 1, g_ppt.cnt, g_ppt.status);
        draw_text(wx+14, wy+wh-28, st, C_NAVY, 0);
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
        draw_button(wx + ww - 104, wy + wh - 38, 86, 26, "\307\340\352\360\373\362\374");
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
            char sp[10]; snprintf(sp, sizeof(sp), "%d%%", sig); draw_text(bx+30, ry, sp, sel ? C_WHITE : C_MUTED, 0);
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
        draw_toggle_btn(wx+20, wy+282, 260, 28, g_vsync_on?"\302\345\360\362\350\352\340\353\374\355\340\377 \361\350\355\365\360\356\355\350\347\340\366\350\377: \302\312\313":"\302\345\360\362\350\352\340\353\374\355\340\377 \361\350\355\365\360\356\355\350\347\340\366\350\377: \302\333\312\313", g_vsync_on);
        draw_button(wx+292, wy+282, 130, 28, "\322\345\361\362 \347\342\363\352\340"); draw_button(wx+430, wy+282, 130, 28, "VPN-\352\353\350\345\355\362");
        draw_bevel_box(wx+20, wy+322, ww-40, 92, C_WHITE, 1);
        char ln[88]; snprintf(ln, sizeof(ln), "\335\352\360\340\355: %dx%d | \337\360\352\356\361\362\374: %d%% | \303\360\356\354\352\356\361\362\374: %d%%", g_scr_w, g_scr_h, g_brightness, g_volume_pct); draw_text(wx+30, wy+334, ln, C_INK, 0);
        draw_text(wx+30, wy+358, g_cpu_brand, C_MUTED, 0); if (g_settings_msg[0]) draw_text_bold(wx+30, wy+384, g_settings_msg, C_GREEN, 0);
        draw_button(wx+20, wy+wh-42, 174, 28, "\321\356\365\360\340\355\350\362\374 \355\340 \344\350\361\352"); draw_button(wx+ww-104, wy+wh-42, 84, 28, "\303\356\362\356\342\356");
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
        if (g_ext_cnt == 0) draw_text(wx+30, wy+204, "\302\361\362\340\342\374\362\345 USB-\364\353\345\370\352\363 \350\353\350 \342\355\345\370\355\350\351 \344\350\361\352 \350 \355\340\346\354\350\362\345 \253\316\341\355\356\342\350\362\374 \344\350\361\352\350\273.", C_MUTED, 0);
        else for (int i = 0; i < g_ext_cnt && i < 3; i++) {
            char sz[24], dl[84]; fmt_mb_ru(g_ext_drives[i].size_mb, sz, sizeof(sz));
            snprintf(dl, sizeof(dl), "\304\350\361\352 (%c:)  %.22s  (%s)", g_ext_drives[i].letter, g_ext_drives[i].label, sz);
            draw_text(wx+30, wy+204+i*24, dl, C_INK, 0);
        }
        draw_text(wx+20, wy+292, g_cpu_brand, C_MUTED, 0);
        draw_text(wx+20, wy+314, g_wifi_hw, C_BLUE, 0);

        draw_button(wx+20,  wy+wh-42, 178, 28, "\323\361\362\340\355\356\342\350\362\374 \355\340 HDD/SSD");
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
        int col=0, row=0; for (int i=0;i<g_note_len&&row<15;i++){uint8_t ch=(uint8_t)g_note_buf[i]; if (ch=='\n'){row++;col=0;continue;} if (ch>=32){char t[2]={(char)ch,0}; draw_text(wx+22+col*8,wy+44+row*18,t,C_INK,1); if (++col>=63){col=0;row++;}}}
        draw_text(wx+14, wy+wh-68, g_note_st, C_NAVY, 0); draw_button(wx+14, wy+wh-40, 100, 28, "\321\356\365\360\340\355\350\362\374"); draw_button(wx+ww-100, wy+wh-40, 86, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_PAINT) {
        for (int i=0;i<16;i++) draw_bevel_box(wx+14+(i%2)*28, wy+38+(i/2)*28, 24, 24, ICON_PAL32[i], g_paint_col==ICON_PAL32[i]);
        int cx=wx+80, cy=wy+38; draw_rect_outline(cx-1, cy-1, PAINT_W+2, PAINT_H+2, C_BLACK);
        for (int r=0;r<PAINT_H;r++) if ((uint32_t)(cy+r)<(uint32_t)g_scr_h) for (int c=0;c<PAINT_W;c++) if ((uint32_t)(cx+c)<(uint32_t)g_scr_w) g_backbuf[(cy+r)*g_scr_w+cx+c]=g_paint_buf[r*PAINT_W+c];
        draw_button(wx+14, wy+wh-40, 60, 28, "2 \357\352\361"); draw_button(wx+80, wy+wh-40, 60, 28, "5 \357\352\361"); draw_button(wx+148, wy+wh-40, 96, 28, "\316\367\350\361\362\350\362\374"); draw_button(wx+ww-100, wy+wh-40, 86, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_CALC) {
        draw_bevel_box(wx+18, wy+38, ww-36, 40, C_WHITE, 1); char d[32]; if (g_calc_err) strcpy(d,"\316\370\350\341\352\340"); else snprintf(d,sizeof(d),"%d",g_calc_cur); draw_text_bold(wx+ww-28-text_width(d,1), wy+50, d, C_INK, 1);
        static const char* L[5][4]={{"C","CE","+/-","/"},{"7","8","9","*"},{"4","5","6","-"},{"1","2","3","+"},{"0",".","=","="}};
        for (int r=0;r<5;r++) for (int c=0;c<4;c++) draw_button(wx+18+c*67, wy+92+r*48, 60, 40, L[r][c]);
    } else if (app == APP_CALENDAR) {
        time_t now=time(NULL); struct tm* tm=localtime(&now); char dt[64]; snprintf(dt,sizeof(dt),"\302\360\345\354\377: %02d:%02d:%02d  \304\340\362\340: %02d.%02d.%04d",tm->tm_hour,tm->tm_min,tm->tm_sec,tm->tm_mday,tm->tm_mon+1,tm->tm_year+1900);
        draw_text_bold(wx+24, wy+46, dt, C_NAVY, 0); draw_bevel_box(wx+24, wy+78, ww-48, 204, C_WHITE, 1);
        static const char* D[7]={"\317\355","\302\362","\321\360","\327\362","\317\362","\321\341","\302\361"}; for (int i=0;i<7;i++) draw_text_bold(wx+38+i*56, wy+88, D[i], i>=5?C_RED:C_NAVY, 0);
        int day=1; for (int r=0;r<5&&day<=31;r++) for (int c=0;c<7&&day<=31;c++) { int bx=wx+32+c*56,by=wy+114+r*30,td=(day==tm->tm_mday); if (td) fill_rect(bx,by,44,24,C_NAVY); char ds[16]; snprintf(ds,sizeof(ds),"%2d",day); draw_text_bold(bx+12,by+5,ds,td?C_WHITE:(c>=5?C_RED:C_INK),1); day++; }
        draw_button(wx+ww-104, wy+wh-40, 84, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_FILEMGR) {
        /* Top Drive Selector Bar: [C:] [\307\340\343\360\363\347\352\350] [D:] [E:] [\316\341\355\356\342\350\362\374] */
        draw_toggle_btn(wx+16,  wy+34, 66, 26, "\304\350\361\352 C:", g_fm_drive_idx == -1);
        draw_toggle_btn(wx+86,  wy+34, 88, 26, "\307\340\343\360\363\347\352\350", g_fm_drive_idx == -2);
        for (int d = 0; d < g_ext_cnt && d < 3; d++) {
            char dl[16]; snprintf(dl, sizeof(dl), "\304\350\361\352 %c:", g_ext_drives[d].letter);
            draw_toggle_btn(wx+178+d*74, wy+34, 70, 26, dl, g_fm_drive_idx == d);
        }
        if (g_fm_drive_idx >= 0 && g_fm_drive_idx < g_ext_cnt) draw_button(wx+ww-106, wy+34, 90, 26, "\310\347\342\353\345\367\374");
        else draw_button(wx+ww-106, wy+34, 90, 26, "\316\341\355\356\342\350\362\374");

        draw_bevel_box(wx+16, wy+68, ww-32, wh-156, C_WHITE, 1);
        for (int i = 0; i < g_fm_ecnt && i < 11; i++) {
            int ry = wy + 76 + i * 22, sel = (i == g_fm_sel);
            if (sel) fill_rect(wx+19, ry-2, ww-38, 20, C_NAVY);
            char sz[24]; if (g_fm_entries[i].is_dir) strcpy(sz, "<\317\340\357\352\340>"); else fmt_bytes_ru(g_fm_entries[i].size, sz, sizeof(sz));
            draw_text(wx+28, ry, g_fm_entries[i].name, sel ? C_WHITE : (g_fm_entries[i].is_dir ? C_NAVY : C_INK), 0);
            draw_text(wx+ww-112, ry, sz, sel ? C_YELLOW : C_MUTED, 0);
        }
        draw_text(wx+16, wy+wh-76, g_fm_status, C_NAVY, 0);
        draw_button(wx+16,  wy+wh-42, 82, 28, "\316\362\352\360\373\362\374");
        draw_button(wx+102, wy+wh-42, 92, 28, "+ \324\340\351\353");
        draw_button(wx+198, wy+wh-42, 96, 28, "\312\356\357\350\360\356\342\340\362\374");
        draw_button(wx+298, wy+wh-42, 88, 28, "\302\361\362\340\342\350\362\374");
        draw_button(wx+390, wy+wh-42, 98, 28, "\302 \352\356\360\347\350\355\363");
        draw_button(wx+ww-96, wy+wh-42, 80, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_CMD) {
        fill_rect(wx+8, wy+32, ww-16, wh-40, C_BLACK);
        for (int i=0;i<g_cmd_cnt;i++) draw_text(wx+16, wy+40+i*19, g_cmd_lines[i], C_FACE, 1);
        char pr[80]; snprintf(pr,sizeof(pr),"C:\\>%s_",g_cmd_in); draw_text(wx+16, wy+40+g_cmd_cnt*19, pr, C_WHITE, 1);
    } else if (app == APP_TRASH) {
        draw_icon(wx+18, wy+38, g_trash_cnt > 0 ? ICON_TRASH_FULL : ICON_TRASH_EMPTY);
        char th[48]; snprintf(th, sizeof(th), "\324\340\351\353\356\342 \342 \352\356\360\347\350\355\345: %d", g_trash_cnt);
        draw_text_bold(wx+60, wy+48, th, C_NAVY, 0);
        draw_bevel_box(wx+18, wy+80, ww-36, wh-164, C_WHITE, 1);
        if (g_trash_cnt == 0) draw_text(wx+32, wy+112, "\312\356\360\347\350\355\340 \357\363\361\362\340.", C_MUTED, 0);
        else for (int i = 0; i < g_trash_cnt && i < 8; i++) {
            int ry = wy + 88 + i * 22, sel = (i == g_trash_sel);
            if (sel) fill_rect(wx+21, ry-2, ww-42, 20, C_NAVY);
            draw_text(wx+28, ry, g_trash_items[i], sel ? C_WHITE : C_INK, 0);
        }
        draw_text(wx+18, wy+wh-74, g_trash_status, C_NAVY, 0);
        draw_button(wx+18,  wy+wh-42, 114, 28, "\302\356\361\361\362\340\355\356\342\350\362\374");
        draw_button(wx+138, wy+wh-42, 128, 28, "\316\367\350\361\362\350\362\374 \342\361\270");
        draw_button(wx+272, wy+wh-42, 92,  28, "\323\344\340\353\350\362\374");
        draw_button(wx+ww-102, wy+wh-42, 84, 28, "\307\340\352\360\373\362\374");
    } else if (app == APP_TASKMGR) {
        draw_text_bold(wx+18, wy+36, "\317\360\356\350\347\342\356\344\350\362\345\353\374\355\356\361\362\374 \361\350\361\362\345\354\373 (HP ProBook 420 G2)", C_NAVY, 0);
        char s1[80], s2[80], s3[96], u1[24], u2[24];
        snprintf(s1, sizeof(s1), "\317\360\356\366\345\361\361\356\360 (CPU): %d%%   %s", g_sys.cpu_pct, g_sys.cpu_temp_c > 0 ? "" : "");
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

        draw_text_bold(wx+18, wy+186, "\316\362\352\360\373\362\373\345 \357\360\350\353\356\346\345\355\350\377 (\354\355\356\343\356\347\340\344\340\367\355\356\361\362\374):", C_NAVY, 0);
        draw_bevel_box(wx+18, wy+206, ww-36, wh-258, C_WHITE, 1);
        int row = 0;
        for (int a = 0; a < APP_COUNT && row < 8; a++) {
            if (!g_wins[a].open) continue;
            int ry = wy + 214 + row * 22;
            int sel = (row == g_tm_sel);
            if (sel) fill_rect(wx+21, ry-2, ww-42, 20, C_NAVY);
            char rl[64]; snprintf(rl, sizeof(rl), "%s   [%s]", APP_TITLES[a], g_wins[a].minimized ? "\321\342\270\360\355\363\362\356" : "\320\340\341\356\362\340\345\362");
            draw_text(wx+28, ry, rl, sel ? C_WHITE : C_INK, 0);
            row++;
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
        for (int i = 0; i < g_med_cnt && i < 10; i++) {
            int ry = wy + 100 + i * 22, sel = (i == g_med_sel);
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
    }
}

static void draw_cursor(void) {
    static const char* BMP[16] = { "K...........","KK..........","KWK.........","KWWK........","KWWWK.......","KWWWWK......","KWWWWWK.....","KWWWWWWK....","KWWWWWWWK...","KWWWWWWWWK..","KWWWWWKKKKK.","KWWKWWK.....","KWK.KWWK....","KK..KWWK....",".....KWWK...","......KK...." };
    for (int r=0;r<16;r++) for (int c=0;c<12;c++) { if (BMP[r][c]=='K') put_px(g_cur_x+c,g_cur_y+r,C_BLACK); else if (BMP[r][c]=='W') put_px(g_cur_x+c,g_cur_y+r,C_WHITE); }
}

static void render_all(void) {
    if (g_in_sleep) return;

    /* Fullscreen PowerPoint F5 Slideshow! */
    if (g_ppt.presenting) {
        ppt_draw_slide(0, 0, g_scr_w, g_scr_h - 30, &g_ppt.slides[g_ppt.cur], 1, -1);
        fill_rect(0, g_scr_h - 30, g_scr_w, 30, C_FACE);
        char bar[160]; snprintf(bar, sizeof(bar), "\317\356\352\340\347 \361\353\340\351\344\356\342  |  \321\353\340\351\344 %d \350\347 %d  |  \317\360\356\341\345\353 / \312\353\350\352 - \344\340\353\345\345, \321\362\360\345\353\352\340 \342\353\345\342\356 - \355\340\347\340\344, Esc - \342\373\365\356\344", g_ppt.cur + 1, g_ppt.cnt);
        draw_text(14, g_scr_h - 22, bar, C_INK, 0);
        draw_cursor(); fb_present(1); return;
    }

    if (g_in_setup) {
        for (int y=0;y<g_scr_h;y++) fill_rect(0,y,g_scr_w,1,rgb_lerp(0x00133466u,0x0008162Eu,y,g_scr_h));
        int ww=560, wh=400, wx=(g_scr_w-ww)/2, wy=(g_scr_h-wh)/2;
        if (g_setup_step == 0) {
            draw_window_frame(wx,wy,ww,wh,"\323\361\362\340\355\356\342\352\340 KOS27 - \317\360\350\342\345\362\361\362\342\350\345 (\370\340\343 1 \350\347 3)",1);
            draw_icon(wx+24,wy+48,ICON_FLAG); draw_text_bold(wx+70,wy+48,"\304\356\341\360\356 \357\356\346\340\353\356\342\340\362\374 \342 KOS27",C_NAVY,0);
            draw_text(wx+70,wy+70,"\315\340\361\362\360\356\351\352\340 \342\373\357\356\353\355\377\345\362\361\377 \362\356\353\374\352\356 \356\344\350\355 \360\340\347 \357\360\350 \357\345\360\342\356\354 \347\340\357\363\361\352\345.",C_MUTED,0);
            char res[68]; snprintf(res,sizeof(res),"\335\352\360\340\355: %dx%d (32-\341\350\362, VSync, \354\355\356\343\356\347\340\344\340\367\355\356\361\362\374)",g_scr_w,g_scr_h);
            draw_text(wx+24,wy+134,res,C_GREEN,0); draw_text(wx+24,wy+160,g_cpu_brand,C_INK,0); draw_text(wx+24,wy+186,g_wifi_hw,C_BLUE,0);
            draw_button(wx+ww-116,wy+wh-42,96,28,"\304\340\353\345\345 >");
        } else if (g_setup_step == 1) {
            draw_window_frame(wx,wy,ww,wh,"\323\361\362\340\355\356\342\352\340 KOS27 - \312\353\376\367 \357\360\356\344\363\352\362\340 (\370\340\343 2 \350\347 3)",1);
            draw_icon(wx+24,wy+48,ICON_FLAG); draw_text_bold(wx+70,wy+52,"\302\342\345\344\350\362\345 \352\353\376\367 \357\360\356\344\363\352\362\340 KOS27",C_NAVY,0);
            draw_bevel_box(wx+24,wy+140,ww-48,30,C_WHITE,1); char d[32]; snprintf(d,sizeof(d),"%s_",g_key_buf); draw_text_bold(wx+34,wy+148,d,C_NAVY,1);
            if (g_key_msg[0]) draw_text_bold(wx+24,wy+184,g_key_msg,g_key_ok?C_GREEN:C_RED,0);
            draw_button(wx+20,wy+wh-42,96,28,"< \315\340\347\340\344"); draw_button(wx+ww-146,wy+wh-42,126,28,"\317\360\356\342\345\360\350\362\374 >");
        } else {
            draw_window_frame(wx,wy,ww,wh,"\323\361\362\340\355\356\342\352\340 KOS27 - \317\356\353\374\347\356\342\340\362\345\353\374 \350 \356\364\356\360\354\353\345\355\350\345 (\370\340\343 3 \350\347 3)",1);
            draw_text_bold(wx+20,wy+44,"\310\354\377 \357\356\353\374\347\356\342\340\362\345\353\377:",C_NAVY,0); draw_bevel_box(wx+160,wy+38,240,26,C_WHITE,1);
            char u[32]; snprintf(u,sizeof(u),"%s_",g_username); draw_text(wx+168,wy+44,u,C_INK,0);
            for (int i=0;i<6;i++) { int bx=wx+20+(i%3)*176, by=wy+96+(i/3)*54; draw_bevel_box(bx,by,168,46,C_FACE,g_wallpaper==i); draw_wp_rect(bx+5,by+5,158,18,i); draw_rect_outline(bx+5,by+5,158,18,C_BLACK); draw_text(bx+6,by+27,WALLPAPER_NAMES[i],g_wallpaper==i?C_NAVY:C_INK,0); }
            draw_button(wx+20,wy+wh-42,96,28,"< \315\340\347\340\344"); draw_button(wx+ww-146,wy+wh-42,126,28,"\307\340\342\345\360\370\350\362\374 >");
        }
        draw_cursor(); fb_present(1); return;
    }

    draw_wp_rect(0, 0, g_scr_w, g_scr_h - 32, g_wallpaper);
    int top_app = wm_top_visible();
    for (int i = 0; i < 3; i++) {
        int ix = 36, iy = 28 + i * 94; draw_icon(ix, iy, (i==0)?ICON_MYPC:((i==1)?(g_trash_cnt>0?ICON_TRASH_FULL:ICON_TRASH_EMPTY):ICON_SETTINGS));
        int tw = text_width(DESK_LABELS[i], 0), lx = ix + 16 - tw/2, ly = iy + 36; if (lx < 4) lx = 4;
        if (top_app < 0 && !g_start_open && g_desk_sel == i) { fill_rect(lx-4,ly-1,tw+8,17,C_NAVY); draw_text(lx,ly,DESK_LABELS[i],C_WHITE,0); }
        else { draw_text(lx+1,ly+1,DESK_LABELS[i],C_BLACK,0); draw_text(lx,ly,DESK_LABELS[i],C_WHITE,0); }
    }

    for (int i = 0; i < g_zcnt; i++) { int a = g_zorder[i]; if (g_wins[a].open && !g_wins[a].minimized) draw_single_window(a, a == top_app); }

    /* Taskbar + Multi-Window Tabs + Tray ([VPN] | [Wi-Fi] | [Bat %] | [Sun] | [Vol] | [\320\323\321] | [Clock]) */
    int ty = g_scr_h - 32; fill_rect(0, ty, g_scr_w, 32, C_FACE); fill_rect(0, ty, g_scr_w, 1, C_WHITE);
    draw_bevel_box(4, ty+4, 84, 24, C_FACE, g_start_open);
    fill_rect(11,ty+9,5,5,C_BRED); fill_rect(17,ty+9,5,5,C_BGREEN); fill_rect(11,ty+15,5,5,C_BLUE); fill_rect(17,ty+15,5,5,C_YELLOW);
    draw_text_bold(30, ty+8, "\317\363\361\352", C_INK, 0);

    int tr_w = 382, tr_x = g_scr_w - tr_w - 4;
    int open_cnt = 0; for (int a = 0; a < APP_COUNT; a++) if (g_wins[a].open) open_cnt++;
    if (open_cnt > 0 && tr_x > 140) {
        int tw = (tr_x - 102) / open_cnt - 4; if (tw > 156) tw = 156; if (tw < 54) tw = 54;
        int tx = 96;
        for (int a = 0; a < APP_COUNT; a++) {
            if (!g_wins[a].open) continue;
            if (tx + tw > tr_x - 4) break;
            int act = (a == top_app); draw_bevel_box(tx, ty+4, tw, 24, act ? C_LIGHT : C_FACE, act);
            char lbl[20]; snprintf(lbl, sizeof(lbl), "%.15s", APP_TITLES[a]);
            draw_text_bold(tx + 8, ty + 8, lbl, act ? C_NAVY : (g_wins[a].minimized ? C_MUTED : C_INK), 0);
            tx += tw + 4;
        }
    }

    draw_bevel_box(tr_x, ty+4, tr_w, 24, C_FACE, 1);
    /* 0. Screenshot quick icon (0..28) */
    draw_rect_outline(tr_x+6, ty+10, 14, 10, C_INK); fill_rect(tr_x+9, ty+8, 6, 2, C_INK); fill_rect(tr_x+11, ty+13, 4, 4, C_BLUE);
    fill_rect(tr_x+28, ty+7, 1, 18, C_DARK);
    /* 1. BT badge (28..58) */
    if (g_bt_connected) fill_rect(tr_x+30, ty+6, 26, 20, C_BLUE);
    draw_text_bold(tr_x+35, ty+8, "BT", g_bt_connected ? C_WHITE : C_NAVY, 0);
    fill_rect(tr_x+58, ty+7, 1, 18, C_DARK);
    /* 2. VPN badge (58..98) */
    if (g_vpn_connected) fill_rect(tr_x+60, ty+6, 36, 20, C_GREEN);
    draw_text_bold(tr_x+64, ty+8, "VPN", g_vpn_connected ? C_WHITE : C_MUTED, 0);
    fill_rect(tr_x+98, ty+7, 1, 18, C_DARK);
    /* 3. Wi-Fi (98..126) */
    draw_tray_wifi(tr_x+104, ty+8); fill_rect(tr_x+126, ty+7, 1, 18, C_DARK);
    /* 4. Battery % (126..198) */
    draw_tray_battery(tr_x+132, ty+8);
    char bp[16]; if (g_bat.pct >= 0) snprintf(bp, sizeof(bp), "%d%%", g_bat.pct); else strcpy(bp, "\321\345\362\374");
    draw_text(tr_x+157, ty+8, bp, C_INK, 0); fill_rect(tr_x+198, ty+7, 1, 18, C_DARK);
    /* 5. Brightness Sun (198..228) */
    if (g_brt_open) fill_rect(tr_x+200, ty+6, 26, 20, C_LIGHT);
    draw_tray_sun(tr_x+205, ty+8); fill_rect(tr_x+228, ty+7, 1, 18, C_DARK);
    /* 6. Volume Speaker (228..258) */
    if (g_vol_open) fill_rect(tr_x+230, ty+6, 26, 20, C_LIGHT);
    draw_tray_speaker(tr_x+233, ty+8); fill_rect(tr_x+258, ty+7, 1, 18, C_DARK);
    /* 7. Language (258..302) */
    draw_text_bold(tr_x+265, ty+8, g_kbd_ru ? "\320\323\321" : "ENG", C_NAVY, 0); fill_rect(tr_x+302, ty+7, 1, 18, C_DARK);
    /* 8. Clock (302..382) */
    time_t now = time(NULL); struct tm* tm = localtime(&now); char clk[10]; snprintf(clk,sizeof(clk),"%02d:%02d",tm->tm_hour,tm->tm_min);
    draw_text_bold(tr_x+318, ty+8, clk, C_INK, 1);

    /* Brief toast banner (e.g. screenshot saved) */
    if (g_toast_msg[0] && now <= g_toast_until) {
        int tw = text_width(g_toast_msg, 0) + 32; int tx = g_scr_w - tw - 16, toy = 16;
        draw_soft_shadow(tx, toy, tw, 32); draw_bevel_box(tx, toy, tw, 32, C_NAVY, 0);
        draw_text_bold(tx + 16, toy + 9, g_toast_msg, C_WHITE, 0);
    }

    if (g_start_open) draw_start_menu();
    if (g_brt_open)   draw_brt_popup();
    if (g_vol_open)   draw_vol_popup();
    draw_cursor(); fb_present(1);
}

/* ---------------- Mouse & Keyboard Handling ---------------- */
static void handle_window_click(int app, int mx, int my, int is_right) {
    if (app < 0 || app >= APP_COUNT) return;
    KosWin* wn = &g_wins[app]; int wx = wn->x, wy = wn->y, ww = wn->w, wh = wn->h;
    if (is_right) { if (app==APP_MINES && in_rect(mx,my,wx+32,wy+78,MN_W*28,MN_H*28)){mines_flag((my-(wy+78))/28,(mx-(wx+32))/28);g_need_redraw=1;} return; }
    if (hit_close_btn(mx,my,wx,wy,ww)) { wm_close(app); return; }
    if (hit_min_btn  (mx,my,wx,wy,ww)) { wm_minimize(app); return; }
    if (hit_titlebar (mx,my,wx,wy,ww)) { g_drag_app = app; g_drag_ox = mx - wx; g_drag_oy = my - wy; return; }

    if (app == APP_VPN) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-38,88,26)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+16,wy+186,152,30)) { vpn_start_connect(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+176,wy+186,118,30)) { vpn_disconnect(); return; }
        if (in_rect(mx,my,wx+302,wy+186,150,30)) { vpn_load_saved_link(); play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+460,wy+186,124,30)) { g_vpn_link[0]=0; play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+16,wy+wh-38,174,26)) { launch_real_browser("https://www.youtube.com"); return; }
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
        if (in_rect(mx,my,wx+418,wy+34,118,26)) { g_ppt.slides[g_ppt.cur].theme = (uint8_t)((g_ppt.slides[g_ppt.cur].theme+1)%6); play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+540,wy+34,128,26)) { g_ppt.slides[g_ppt.cur].layout = (uint8_t)((g_ppt.slides[g_ppt.cur].layout+1)%3); play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+672,wy+34,96,26))  { ppt_save_file(); g_need_redraw=1; return; }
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
        for (int i=0;i<6;i++) if (in_rect(mx,my,wx+20+(i%3)*182,wy+56+(i/3)*50,174,44)) { g_wallpaper=i; g_need_redraw=1; return; }
        for (int i=0;i<5;i++) if (in_rect(mx,my,wx+20+i*110,wy+184,100,26)) { g_mouse_sens=i; play_sound_async("click"); g_need_redraw=1; return; }
        static const int bp[5]={20,40,60,80,100};
        for (int i=0;i<5;i++) if (in_rect(mx,my,wx+20+i*110,wy+240,100,26)) { g_brightness=bp[i]; backlight_apply(); play_sound_async("click"); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+20,wy+282,260,28)) { g_vsync_on=!g_vsync_on; g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+292,wy+282,130,28)) { play_sound_async("notify"); return; }
        if (in_rect(mx,my,wx+430,wy+282,130,28)) { open_app(APP_VPN); return; }
        if (in_rect(mx,my,wx+20,wy+wh-42,174,28)) { strcpy(g_settings_msg, config_save()?"\315\340\361\362\360\356\351\352\350 \361\356\365\360\340\355\345\355\373!":"\316\370\350\341\352\340 \347\340\357\350\361\350."); play_sound_async("notify"); g_need_redraw=1; return; }
    } else if (app == APP_MYPC) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-42,84,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+ww-142,wy+116,114,28)) { fm_select_drive(-1); open_app(APP_FILEMGR); return; }
        if (in_rect(mx,my,wx+20,wy+wh-42,178,28)) { open_app(APP_INSTALLER); return; }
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
        if (in_rect(mx,my,wx+14,wy+wh-40,100,28)) { notepad_save(); g_need_redraw=1; return; }
    } else if (app == APP_PAINT) {
        if (in_rect(mx,my,wx+ww-100,wy+wh-40,86,28)) { wm_close(app); return; }
        for (int i=0;i<16;i++) if (in_rect(mx,my,wx+14+(i%2)*28,wy+38+(i/2)*28,24,24)) { g_paint_col=ICON_PAL32[i]; g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+14,wy+wh-40,60,28)) g_paint_sz=2; else if (in_rect(mx,my,wx+80,wy+wh-40,60,28)) g_paint_sz=5;
        else if (in_rect(mx,my,wx+148,wy+wh-40,96,28)) { paint_clear(); g_need_redraw=1; }
        else if (in_rect(mx,my,wx+80,wy+38,PAINT_W,PAINT_H)) { paint_stamp(mx-(wx+80),my-(wy+38)); g_need_redraw=1; }
    } else if (app == APP_CALC) {
        static const char K[5][4]={{'C','E','C','/'},{'7','8','9','*'},{'4','5','6','-'},{'1','2','3','+'},{'0','0','=','='}};
        for (int r=0;r<5;r++) for (int c=0;c<4;c++) if (in_rect(mx,my,wx+18+c*67,wy+92+r*48,60,40)) { calc_press(K[r][c]); g_need_redraw=1; return; }
    } else if (app == APP_FILEMGR) {
        if (in_rect(mx,my,wx+ww-96,wy+wh-42,80,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+16,wy+34,66,26)) { fm_select_drive(-1); fm_refresh(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+86,wy+34,88,26)) { fm_select_drive(-2); fm_refresh(); g_need_redraw=1; return; }
        for (int d=0;d<g_ext_cnt&&d<3;d++) if (in_rect(mx,my,wx+178+d*74,wy+34,70,26)) { fm_select_drive(d); fm_refresh(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+ww-106,wy+34,90,26)) {
            if (g_fm_drive_idx >= 0) { ext_drive_eject(g_fm_drive_idx); fm_select_drive(-1); }
            else ext_drives_scan();
            fm_refresh(); g_need_redraw=1; return;
        }
        if (in_rect(mx,my,wx+102,wy+wh-42,92,28)) { fm_new_txt_file(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+198,wy+wh-42,96,28)) { fm_copy_selected(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+298,wy+wh-42,88,28)) { fm_paste_here(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+390,wy+wh-42,98,28)) { fm_delete_selected_to_trash(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+16,wy+wh-42,82,28) && g_fm_ecnt > 0 && g_fm_sel < g_fm_ecnt) {
            FmEntry* fe = &g_fm_entries[g_fm_sel];
            if (fe->is_dir) { char nd[256]; snprintf(nd, sizeof(nd), "%.175s/%.50s", g_fm_cur_dir, fe->name); snprintf(g_fm_cur_dir, sizeof(g_fm_cur_dir), "%.178s", nd); fm_refresh(); g_need_redraw=1; return; }
            size_t l = strlen(fe->name); char fp[256]; snprintf(fp, sizeof(fp), "%.175s/%.50s", g_fm_cur_dir, fe->name);
            if (l > 4 && strcasecmp(fe->name+l-4, ".bmp") == 0) { if (imgv_load_bmp(fe->name)) open_app(APP_PHOTO); }
            else if (is_video_ext(fe->name)) { launch_fullscreen_video(fp); }
            else if (is_audio_ext(fe->name)) { open_app(APP_MEDIA); }
            else if (l > 4 && strcasecmp(fe->name+l-4, ".kpt") == 0) { open_app(APP_PPT); }
            else { notepad_open_path(g_fm_cur_dir, fe->name); open_app(APP_NOTEPAD); }
            return;
        }
        for (int i=0;i<g_fm_ecnt&&i<11;i++) if (in_rect(mx,my,wx+19,wy+74+i*22,ww-38,20)) { g_fm_sel=i; g_need_redraw=1; return; }
    } else if (app == APP_TRASH) {
        if (in_rect(mx,my,wx+ww-102,wy+wh-42,84,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+18,wy+wh-42,114,28)) { trash_restore_sel(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+138,wy+wh-42,128,28)) { trash_empty_all(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+272,wy+wh-42,92,28)) { trash_delete_sel(); g_need_redraw=1; return; }
        for (int i=0;i<g_trash_cnt&&i<8;i++) if (in_rect(mx,my,wx+21,wy+86+i*22,ww-42,20)) { g_trash_sel=i; g_need_redraw=1; return; }
    } else if (app == APP_TASKMGR) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-40,86,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+294,wy+wh-40,102,28)) { sys_poll_stats(); play_sound_async("click"); g_need_redraw=1; return; }
        int chosen = -1, row = 0;
        for (int a = 0; a < APP_COUNT && row < 8; a++) {
            if (!g_wins[a].open) continue;
            if (row == g_tm_sel) chosen = a;
            if (in_rect(mx,my,wx+21,wy+212+row*22,ww-42,20)) { g_tm_sel = row; g_need_redraw=1; return; }
            row++;
        }
        if (in_rect(mx,my,wx+18,wy+wh-40,134,28) && chosen >= 0) { wm_focus(chosen); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+158,wy+wh-40,130,28) && chosen >= 0) { wm_close(chosen); return; }
    } else if (app == APP_MEDIA) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-42,88,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+16,wy+wh-42,118,28)) { media_play_selected(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+140,wy+wh-42,96,28)) { media_stop(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+242,wy+wh-42,114,28)) { ext_drives_scan(); media_refresh(); play_sound_async("click"); g_need_redraw=1; return; }
        for (int i=0;i<g_med_cnt&&i<10;i++) if (in_rect(mx,my,wx+19,wy+98+i*22,ww-38,20)) { g_med_sel=i; g_need_redraw=1; return; }
    } else if (app == APP_INSTALLER) {
        if (in_rect(mx,my,wx+ww-104,wy+wh-42,88,28)) { wm_close(app); return; }
        if (in_rect(mx,my,wx+16,wy+wh-42,198,28)) { inst_start_install(); g_need_redraw=1; return; }
        if (in_rect(mx,my,wx+222,wy+wh-42,118,28)) { do_reboot(); return; }
        for (int i=0;i<g_inst_cnt&&i<6;i++) if (in_rect(mx,my,wx+19,wy+122+i*24,ww-38,22)) { g_inst_sel=i; g_inst_confirm=0; g_need_redraw=1; return; }
    } else if (in_rect(mx,my,wx+ww-104,wy+wh-40,86,28)) { wm_close(app); }
}

static void handle_click(int mx, int my, int is_right) {
    if (g_ppt.presenting) { if (g_ppt.cur + 1 < g_ppt.cnt) g_ppt.cur++; else g_ppt.presenting = 0; g_need_redraw = 1; return; }
    if (g_in_setup) {
        if (is_right) return;
        int ww=560, wh=400, wx=(g_scr_w-ww)/2, wy=(g_scr_h-wh)/2;
        if (g_setup_step == 0 && in_rect(mx,my,wx+ww-116,wy+wh-42,96,28)) { g_setup_step=1; play_sound_async("click"); }
        else if (g_setup_step == 1) { if (in_rect(mx,my,wx+20,wy+wh-42,96,28)) g_setup_step=0; else if (in_rect(mx,my,wx+ww-146,wy+wh-42,126,28)) { if (validate_key_div7(g_key_buf)==0){g_key_ok=1;g_setup_step=2;play_sound_async("ding");} else {g_key_ok=0;strcpy(g_key_msg,"\315\345\342\345\360\355\373\351 \352\353\376\367.");play_sound_async("error");} } }
        else if (g_setup_step == 2) { if (in_rect(mx,my,wx+20,wy+wh-42,96,28)) g_setup_step=1; else if (in_rect(mx,my,wx+ww-146,wy+wh-42,126,28)) { ensure_drive_c(); config_save(); g_in_setup=0; play_sound_async("startup"); } else for (int i=0;i<6;i++) if (in_rect(mx,my,wx+20+(i%3)*176,wy+96+(i/3)*54,168,46)) g_wallpaper=i; }
        g_need_redraw = 1; return;
    }
    if (g_brt_open && !is_right) {
        int bx,by,bw,bh; brt_popup_rect(&bx,&by,&bw,&bh);
        if (in_rect(mx,my,bx,by,bw,bh)) {
            int sx=bx+14, sw=bw-28;
            if (in_rect(mx,my,sx,by+38,sw,18)) { g_brightness=((mx-sx)*100)/sw; backlight_apply(); play_sound_async("click"); }
            else if (in_rect(mx,my,bx+14,by+68,50,24)) { g_brightness-=10; backlight_apply(); play_sound_async("click"); }
            else if (in_rect(mx,my,bx+70,by+68,54,24)) { g_brightness=80; backlight_apply(); play_sound_async("click"); }
            else if (in_rect(mx,my,bx+130,by+68,50,24)) { g_brightness+=10; backlight_apply(); play_sound_async("click"); }
            else if (in_rect(mx,my,bx+14,by+100,bw-28,26)) { g_night_light=!g_night_light; play_sound_async("click"); }
            g_need_redraw=1; return;
        }
        g_brt_open=0; g_need_redraw=1; return;
    }
    if (g_vol_open && !is_right) {
        int vx,vy,vw,vh; vol_popup_rect(&vx,&vy,&vw,&vh);
        if (in_rect(mx,my,vx,vy,vw,vh)) {
            int sx=vx+14, sw=vw-28;
            if (in_rect(mx,my,sx,vy+38,sw,18)) { g_volume_pct=((mx-sx)*100)/sw; g_sound_muted=0; audio_apply_volume(); play_sound_async("ding"); }
            else if (in_rect(mx,my,vx+14,vy+66,46,24)) { g_volume_pct=g_volume_pct>=10?g_volume_pct-10:0; g_sound_muted=0; audio_apply_volume(); play_sound_async("ding"); }
            else if (in_rect(mx,my,vx+66,vy+66,62,24)) { play_sound_async("notify"); }
            else if (in_rect(mx,my,vx+134,vy+66,46,24)) { g_volume_pct=g_volume_pct<=90?g_volume_pct+10:100; g_sound_muted=0; audio_apply_volume(); play_sound_async("ding"); }
            else if (in_rect(mx,my,vx+14,vy+100,vw-28,26)) { g_sound_muted=!g_sound_muted; audio_apply_volume(); }
            g_need_redraw=1; return;
        }
        g_vol_open=0; g_need_redraw=1; return;
    }
    int ty = g_scr_h - 32;
    if (!is_right && in_rect(mx,my,4,ty+4,84,24)) { g_start_open=!g_start_open; g_vol_open=0; g_brt_open=0; play_sound_async("click"); g_need_redraw=1; return; }
    if (g_start_open && !is_right) {
        int y=sm_y(), h=sm_h();
        if (in_rect(mx,my,SM_X,y,SM_W,h)) {
            int py=y+h-SM_PWR_H;
            if (in_rect(mx,my,SM_X+32,py+7,56,26)) { do_sleep(); return; }
            if (in_rect(mx,my,SM_X+92,py+7,92,26)) { do_reboot(); return; }
            if (in_rect(mx,my,SM_X+188,py+7,82,26)) { do_poweroff(); return; }
            for (int i=0;i<SM_CNT;i++) if (in_rect(mx,my,SM_X+28,sm_item_y(i),SM_W-32,SM_ROW_H)) { open_app(SM_ITEMS[i].app_id); return; }
            return;
        }
        g_start_open=0; g_need_redraw=1; return;
    }
    if (!is_right && my >= ty) {
        int tr_w=382, tr_x=g_scr_w-tr_w-4;
        if (mx >= tr_x) {
            if (in_rect(mx,my,tr_x,      ty+4,28,24)) { open_app(ACT_SCREENSHOT); return; }
            if (in_rect(mx,my,tr_x+28,   ty+4,30,24)) { open_app(APP_BT); return; }
            if (in_rect(mx,my,tr_x+58,   ty+4,40,24)) { open_app(APP_VPN); return; }
            if (in_rect(mx,my,tr_x+98,   ty+4,28,24)) { open_app(APP_WIFI); return; }
            if (in_rect(mx,my,tr_x+126,  ty+4,72,24)) { open_app(APP_BATTERY); return; }
            if (in_rect(mx,my,tr_x+198,  ty+4,30,24)) { g_brt_open=!g_brt_open; g_vol_open=0; g_start_open=0; play_sound_async("click"); g_need_redraw=1; return; }
            if (in_rect(mx,my,tr_x+228,  ty+4,30,24)) { g_vol_open=!g_vol_open; g_brt_open=0; g_start_open=0; play_sound_async("click"); g_need_redraw=1; return; }
            if (in_rect(mx,my,tr_x+258,  ty+4,44,24)) { g_kbd_ru=!g_kbd_ru; play_sound_async("click"); g_need_redraw=1; return; }
            if (in_rect(mx,my,tr_x+302,  ty+4,80,24)) { open_app(APP_CALENDAR); return; }
            return;
        }
        int open_cnt=0; for (int a=0;a<APP_COUNT;a++) if (g_wins[a].open) open_cnt++;
        if (open_cnt > 0) {
            int tw=(tr_x-102)/open_cnt-4; if (tw>156) tw=156; if (tw<54) tw=54;
            int tx=96, top=wm_top_visible();
            for (int a=0;a<APP_COUNT;a++) { if (!g_wins[a].open) continue; if (in_rect(mx,my,tx,ty+4,tw,24)) { if (a==top) wm_minimize(a); else { wm_focus(a); play_sound_async("click"); g_need_redraw=1; } return; } tx+=tw+4; }
        }
        return;
    }
    for (int i = g_zcnt - 1; i >= 0; i--) {
        int app = g_zorder[i]; if (!g_wins[app].open || g_wins[app].minimized) continue;
        if (in_rect(mx,my,g_wins[app].x,g_wins[app].y,g_wins[app].w,g_wins[app].h)) { wm_focus(app); g_need_redraw=1; handle_window_click(app,mx,my,is_right); return; }
    }
    if (!is_right) for (int i=0;i<3;i++) if (in_rect(mx,my,10,24+i*94,88,60)) { if (g_desk_sel==i) open_app(i); else { g_desk_sel=i; play_sound_async("click"); g_need_redraw=1; } return; }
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

static void handle_evkey(int code, int shift, int alt, int ctrl) {
    if (code == KEY_BRIGHTNESSDOWN) { g_brightness -= 10; backlight_apply(); g_need_redraw = 1; return; }
    if (code == KEY_BRIGHTNESSUP)   { g_brightness += 10; backlight_apply(); g_need_redraw = 1; return; }
    if (code == KEY_VOLUMEDOWN)     { g_volume_pct = g_volume_pct>=10?g_volume_pct-10:0; g_sound_muted=0; audio_apply_volume(); g_need_redraw = 1; return; }
    if (code == KEY_VOLUMEUP)       { g_volume_pct = g_volume_pct<=90?g_volume_pct+10:100; g_sound_muted=0; audio_apply_volume(); g_need_redraw = 1; return; }
    if (code == KEY_MUTE)           { g_sound_muted = !g_sound_muted; audio_apply_volume(); g_need_redraw = 1; return; }
    if (code == KEY_SYSRQ)          { take_screenshot_bmp(); return; }
    if (ctrl && shift && code == KEY_ESC) { open_app(APP_TASKMGR); return; }

    if (g_ppt.presenting) {
        if (code == KEY_ESC) g_ppt.presenting = 0;
        else if (code == KEY_SPACE || code == KEY_RIGHT || code == KEY_ENTER) { if (g_ppt.cur + 1 < g_ppt.cnt) g_ppt.cur++; else g_ppt.presenting = 0; }
        else if (code == KEY_LEFT && g_ppt.cur > 0) g_ppt.cur--;
        g_need_redraw = 1; return;
    }

    if (alt && code == KEY_TAB && g_zcnt >= 2) { wm_focus(g_zorder[0]); play_sound_async("click"); g_need_redraw = 1; return; }
    if (code == KEY_LEFTMETA || code == KEY_RIGHTMETA) { g_start_open=!g_start_open; g_vol_open=0; g_brt_open=0; g_need_redraw=1; return; }

    int top = wm_top_visible();
    if (code == KEY_ESC) { if (g_start_open||g_vol_open||g_brt_open){g_start_open=0;g_vol_open=0;g_brt_open=0;} else if (top>=0) wm_close(top); g_need_redraw=1; return; }

    /* Global Ctrl+C / Ctrl+V Clipboard Support! */
    if (ctrl && code == KEY_C) {
        if (top == APP_VPN) snprintf(g_clipboard, sizeof(g_clipboard), "%.500s", g_vpn_link);
        else if (top == APP_IE) snprintf(g_clipboard, sizeof(g_clipboard), "%.95s", g_br_url);
        else if (top == APP_NOTEPAD) snprintf(g_clipboard, sizeof(g_clipboard), "%.500s", g_note_buf);
        else if (top == APP_PPT) snprintf(g_clipboard, sizeof(g_clipboard), "%.75s", g_ppt.slides[g_ppt.cur].f[g_ppt.edit_f % 5]);
        play_sound_async("click"); return;
    }
    if (ctrl && code == KEY_V && g_clipboard[0]) {
        if (top == APP_VPN) append_str_capped(g_vpn_link, sizeof(g_vpn_link), g_clipboard);
        else if (top == APP_IE) append_str_capped(g_br_url, sizeof(g_br_url), g_clipboard);
        else if (top == APP_NOTEPAD) { append_str_capped(g_note_buf, sizeof(g_note_buf), g_clipboard); g_note_len = (int)strlen(g_note_buf); }
        else if (top == APP_PPT) append_str_capped(g_ppt.slides[g_ppt.cur].f[g_ppt.edit_f % 5], 76, g_clipboard);
        play_sound_async("click"); g_need_redraw = 1; return;
    }

    if (top == APP_PPT && code == KEY_F5) { g_ppt.presenting = 1; g_need_redraw = 1; return; }
    if (top == APP_SNAKE) {
        if (code == KEY_RIGHT || code == KEY_D) snake_dir(0);
        else if (code == KEY_DOWN || code == KEY_S) snake_dir(1);
        else if (code == KEY_LEFT || code == KEY_A) snake_dir(2);
        else if (code == KEY_UP || code == KEY_W) snake_dir(3);
        else if (code == KEY_SPACE) { if (g_snake.over) snake_new(); else g_snake.paused = !g_snake.paused; g_need_redraw = 1; }
        return;
    }

    uint8_t ch = 0;
    if (code < 64) {
        /* VPN & URL fields always prefer ASCII Latin unless user switched */
        int use_ru = (top == APP_VPN) ? 0 : g_kbd_ru;
        ch = use_ru ? (shift ? EV_RU_S[code] : EV_RU_N[code]) : (shift ? EV_EN_S[code] : EV_EN_N[code]);
    }
    if (!ch) return;

    if (g_in_setup) {
        if (g_setup_step == 0 && ch == '\n') g_setup_step = 1;
        else if (g_setup_step == 1) { size_t l=strlen(g_key_buf); if (ch=='\n'){if (validate_key_div7(g_key_buf)==0){g_key_ok=1;g_setup_step=2;play_sound_async("ding");} else {strcpy(g_key_msg,"\315\345\342\345\360\355\373\351 \352\353\376\367.");play_sound_async("error");}} else if (ch=='\b'&&l>0) g_key_buf[l-1]=0; else if (((ch>='0'&&ch<='9')||ch=='-')&&l<18){g_key_buf[l]=(char)ch;g_key_buf[l+1]=0;} }
        else if (g_setup_step == 2) { size_t l=strlen(g_username); if (ch=='\n'){ensure_drive_c();config_save();g_in_setup=0;play_sound_async("startup");} else if (ch=='\b'&&l>0) g_username[l-1]=0; else if (ch>=32&&l<20){g_username[l]=(char)ch;g_username[l+1]=0;} }
        g_need_redraw = 1; return;
    }

    if (top == APP_VPN) {
        size_t l = strlen(g_vpn_link);
        if (ch == '\n') vpn_start_connect();
        else if (ch == '\b' && l > 0) g_vpn_link[l - 1] = 0;
        else if (ch >= 32 && l < sizeof(g_vpn_link) - 2) { g_vpn_link[l] = (char)ch; g_vpn_link[l + 1] = 0; }
        g_need_redraw = 1;
    } else if (top == APP_PPT) {
        char* f = g_ppt.slides[g_ppt.cur].f[g_ppt.edit_f % 5]; size_t l = strlen(f);
        if (ch == '\n' || ch == '\t') { g_ppt.edit_f = (g_ppt.edit_f + 1) % 5; }
        else if (ch == '\b' && l > 0) f[l - 1] = 0;
        else if (ch >= 32 && l < 72) { f[l] = (char)ch; f[l + 1] = 0; }
        g_need_redraw = 1;
    } else if (top == APP_WIFI) {
        size_t l = strlen(g_wifi_pass);
        if (ch == '\n') wifi_start_connect(); else if (ch == '\b' && l > 0) g_wifi_pass[l-1]=0; else if (ch>=32 && l<44){g_wifi_pass[l]=(char)ch;g_wifi_pass[l+1]=0;}
        g_need_redraw = 1;
    } else if (top == APP_IE) {
        size_t l = strlen(g_br_url);
        if (ch == '\n') browser_go(g_br_url); else if (ch == '\b' && l > 0) g_br_url[l-1]=0; else if (ch>=32 && l<90){g_br_url[l]=(char)ch;g_br_url[l+1]=0;}
        g_need_redraw = 1;
    } else if (top == APP_NOTEPAD) {
        if (ch == '\b' && g_note_len > 0) g_note_buf[--g_note_len] = 0;
        else if ((ch == '\n' || ch >= 32) && g_note_len < (int)sizeof(g_note_buf) - 2) { g_note_buf[g_note_len++] = (char)ch; g_note_buf[g_note_len] = 0; }
        g_need_redraw = 1;
    } else if (top == APP_CALC) { calc_press((char)ch); g_need_redraw = 1; }
    else if (top == APP_CMD) {
        size_t l = strlen(g_cmd_in);
        if (ch == '\n') {
            if (g_cmd_cnt >= 14) { memmove(g_cmd_lines[0], g_cmd_lines[1], 13*sizeof(g_cmd_lines[0])); g_cmd_cnt=13; }
            snprintf(g_cmd_lines[g_cmd_cnt++], 76, "C:\\>%s", g_cmd_in);
            if (strcmp(g_cmd_in,"cls")==0) g_cmd_cnt=0;
            else if (strcmp(g_cmd_in,"vpn")==0) open_app(APP_VPN);
            else if (strcmp(g_cmd_in,"bt")==0) open_app(APP_BT);
            else if (strcmp(g_cmd_in,"youtube")==0) open_app(ACT_YOUTUBE);
            else if (strcmp(g_cmd_in,"browser")==0) open_app(ACT_CHROMIUM);
            else if (strcmp(g_cmd_in,"screen")==0) open_app(ACT_SCREENSHOT);
            else if (strcmp(g_cmd_in,"cam")==0) open_app(APP_CAMERA);
            else if (strcmp(g_cmd_in,"ppt")==0) open_app(APP_PPT);
            else if (strcmp(g_cmd_in,"wifi")==0) open_app(APP_WIFI);
            else if (strcmp(g_cmd_in,"bat")==0) open_app(APP_BATTERY);
            else if (strcmp(g_cmd_in,"sleep")==0) do_sleep();
            else if (strcmp(g_cmd_in,"reboot")==0) do_reboot();
            else if (strcmp(g_cmd_in,"off")==0) do_poweroff();
            else if (strcmp(g_cmd_in,"help")==0 && g_cmd_cnt<15) strcpy(g_cmd_lines[g_cmd_cnt++],"\312\356\354\340\355\344\373: vpn, cam, ppt, wifi, bat, sleep, reboot, off, cls");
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
        backlight_init();
        backlight_apply();
        g_need_redraw = 1;
    }
}

int main(int argc, char** argv) {
    atexit(kos27_cleanup_atexit);
    signal(SIGTERM, kos27_term_signal);
    signal(SIGINT,  kos27_term_signal);
    if (argc >= 3 && strcmp(argv[1], "--test-render") == 0) {
        g_headless = 1; fb_init(); wm_init_defaults(); battery_poll();
        open_app(APP_PPT);    g_wins[APP_PPT].x = 40;    g_wins[APP_PPT].y = 30;
        open_app(APP_CAMERA); g_wins[APP_CAMERA].x = 700; g_wins[APP_CAMERA].y = 40;
        open_app(APP_MYPC);      g_wins[APP_MYPC].x = 60;      g_wins[APP_MYPC].y = 30;
        open_app(APP_TASKMGR);   g_wins[APP_TASKMGR].x = 670;  g_wins[APP_TASKMGR].y = 30;
        open_app(APP_INSTALLER); g_wins[APP_INSTALLER].x = 340; g_wins[APP_INSTALLER].y = 340;
        usleep(60000);
        render_all();
        /* Verify full-screen 1366x768 screenshot BMP save & readback! */
        write_rgb32_bmp("/tmp/kos27_v15_screen.bmp", g_backbuf, g_scr_w, g_scr_h);
        save_ppm(argv[2]);
        return 0;
    }

    fb_init(); wm_init_defaults(); backlight_init(); detect_cpu(); wifi_detect_hw(); battery_poll(); sys_poll_stats(); trash_refresh(); ext_drives_scan();
    if (config_load()) { g_in_setup = 0; ensure_drive_c(); vpn_load_saved_link(); audio_apply_volume(); backlight_apply(); render_all(); play_sound_async("startup"); }
    else { g_in_setup = 1; g_setup_step = 0; audio_apply_volume(); backlight_apply(); render_all(); }

    input_open_all();

    int shift = 0, alt = 0, ctrl = 0, btn_l = 0, m_ax = 0, m_ay = 0;
    struct timespec last_snk, last_bat; clock_gettime(CLOCK_MONOTONIC, &last_snk); clock_gettime(CLOCK_MONOTONIC, &last_bat);

    for (;;) {
        struct input_event ev;
        for (int i = 0; i < g_ev_cnt; i++) {
            while (read(g_ev_fds[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
                if (ev.type == EV_REL) {
                    int mult = MOUSE_SENS_NUM[g_mouse_sens % 5];
                    if (ev.code == REL_X) { m_ax += ev.value * mult; int d = m_ax/2; m_ax -= d*2; g_cur_x += d; }
                    else if (ev.code == REL_Y) { m_ay += ev.value * mult; int d = m_ay/2; m_ay -= d*2; g_cur_y += d; }
                    if (g_cur_x < 0) g_cur_x = 0;
                    if (g_cur_y < 0) g_cur_y = 0;
                    if (g_cur_x > g_scr_w-12) g_cur_x = g_scr_w-12;
                    if (g_cur_y > g_scr_h-16) g_cur_y = g_scr_h-16;
                    if (btn_l && g_drag_app >= 0) { g_wins[g_drag_app].x = g_cur_x - g_drag_ox; g_wins[g_drag_app].y = g_cur_y - g_drag_oy; if (g_wins[g_drag_app].y < 0) g_wins[g_drag_app].y = 0; if (g_wins[g_drag_app].y > g_scr_h-60) g_wins[g_drag_app].y = g_scr_h-60; }
                    else if (btn_l && wm_top_visible() == APP_PAINT) { int wx=g_wins[APP_PAINT].x, wy=g_wins[APP_PAINT].y; if (in_rect(g_cur_x,g_cur_y,wx+80,wy+38,PAINT_W,PAINT_H)) paint_stamp(g_cur_x-(wx+80),g_cur_y-(wy+38)); }
                    g_need_redraw = 1;
                } else if (ev.type == EV_ABS) {
                    int mult = MOUSE_SENS_NUM[g_mouse_sens % 5];
                    if (ev.code == ABS_X || ev.code == ABS_MT_POSITION_X) { if (g_abs_t[i] && g_abs_px[i]>=0){int d=((ev.value-g_abs_px[i])*mult)/14; if (abs(d)<80){g_cur_x+=d;g_need_redraw=1;}} g_abs_px[i]=ev.value; }
                    else if (ev.code == ABS_Y || ev.code == ABS_MT_POSITION_Y) { if (g_abs_t[i] && g_abs_py[i]>=0){int d=((ev.value-g_abs_py[i])*mult)/14; if (abs(d)<80){g_cur_y+=d;g_need_redraw=1;}} g_abs_py[i]=ev.value; }
                    if (g_cur_x < 0) g_cur_x = 0;
                    if (g_cur_y < 0) g_cur_y = 0;
                    if (g_cur_x > g_scr_w-12) g_cur_x = g_scr_w-12;
                    if (g_cur_y > g_scr_h-16) g_cur_y = g_scr_h-16;
                    if (btn_l && g_drag_app >= 0) { g_wins[g_drag_app].x = g_cur_x - g_drag_ox; g_wins[g_drag_app].y = g_cur_y - g_drag_oy; if (g_wins[g_drag_app].y < 0) g_wins[g_drag_app].y = 0; }
                } else if (ev.type == EV_KEY) {
                    if (ev.code == BTN_TOUCH) { g_abs_t[i]=(ev.value!=0); if (!g_abs_t[i]){g_abs_px[i]=-1;g_abs_py[i]=-1;} }
                    else if (ev.code == BTN_LEFT) { btn_l=(ev.value!=0); if (ev.value==1) handle_click(g_cur_x,g_cur_y,0); else g_drag_app=-1; }
                    else if (ev.code == BTN_RIGHT) { if (ev.value==1) handle_click(g_cur_x,g_cur_y,1); }
                    else if (ev.code == KEY_LEFTSHIFT || ev.code == KEY_RIGHTSHIFT) { shift=(ev.value!=0); if (shift&&alt){g_kbd_ru=!g_kbd_ru;g_need_redraw=1;} }
                    else if (ev.code == KEY_LEFTALT || ev.code == KEY_RIGHTALT) { alt=(ev.value!=0); if (shift&&alt){g_kbd_ru=!g_kbd_ru;g_need_redraw=1;} }
                    else if (ev.code == KEY_LEFTCTRL || ev.code == KEY_RIGHTCTRL) { ctrl=(ev.value!=0); }
                    else if (ev.value == 1 || ev.value == 2) handle_evkey(ev.code, shift, alt, ctrl);
                }
            }
        }
        struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
        if (g_wins[APP_SNAKE].open && !g_wins[APP_SNAKE].minimized && !g_snake.over && !g_snake.paused) {
            long ms = (now.tv_sec - last_snk.tv_sec)*1000L + (now.tv_nsec - last_snk.tv_nsec)/1000000L;
            static const long sp[3] = { 210, 125, 70 };
            if (ms >= sp[g_snake.spd % 3]) { last_snk = now; if (snake_step()) g_need_redraw = 1; }
        }
        if (g_toast_msg[0] && time(NULL) > g_toast_until) { g_toast_msg[0] = 0; g_need_redraw = 1; }
        if (now.tv_sec - last_bat.tv_sec >= 3) { last_bat = now; fb_check_reopen(); if (g_med_pid > 0 && waitpid(g_med_pid, NULL, WNOHANG) > 0) { g_med_pid = -1; g_med_playing = 0; } battery_poll(); sys_poll_stats(); g_need_redraw = 1; }
        if (g_need_redraw) { g_need_redraw = 0; render_all(); }
        usleep(6000);
    }
    return 0;
}
