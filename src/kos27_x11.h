#ifndef KOS27_X11_H
#define KOS27_X11_H

#include <sys/ipc.h>
#include <sys/shm.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/XKBlib.h>
#include <X11/cursorfont.h>
#include <X11/extensions/XShm.h>

static int             g_x11_mode        = 0;
static Display*        g_x11_dpy         = NULL;
static int             g_x11_scr         = 0;
static Window          g_x11_win         = 0;
static Window          g_x11_ov_win      = 0;
static int             g_x11_ov_active   = 0;
static GC              g_x11_gc          = NULL;
static GC              g_x11_ov_gc       = NULL;
static XImage*         g_x11_img         = NULL;
static int             g_x11_shm_ok      = 0;
static int             g_x11_shm_pending = 0;
static XShmSegmentInfo g_x11_shminfo;
static uint32_t*       g_x11_shm_buf     = NULL;
static size_t          g_x11_shm_px      = 0;
static uint32_t*       g_x11_tintbuf     = NULL;
static size_t          g_x11_tintcap     = 0;
static int             g_x11_has_xkb     = 0;
static volatile int    g_x11_err_flag    = 0;
static Cursor          g_x11_cursors[7];
static int             g_x11_cur_shape   = 0;

#define XWIN_MAX 16
typedef struct {
    Window xid;
    pid_t  pid;
    int    hidden;
    int    active;
    int    x, y, w, h;
    char   title[48];
} XExtWin;

static XExtWin g_xwins[XWIN_MAX];
static int     g_xwin_cnt = 0;

static Atom g_a_client_list   = 0;
static Atom g_a_active_win    = 0;
static Atom g_a_wm_name       = 0;
static Atom g_a_wm_state      = 0;
static Atom g_a_state_hidden  = 0;
static Atom g_a_state_skip    = 0;
static Atom g_a_win_type      = 0;
static Atom g_a_type_desktop  = 0;
static Atom g_a_type_dock     = 0;
static Atom g_a_wm_pid        = 0;
static Atom g_a_close_win     = 0;
static Atom g_a_wm_protocols  = 0;
static Atom g_a_wm_del_win    = 0;
static Window g_sd_xids[XWIN_MAX];
static int    g_sd_xcnt = 0;
static Window    g_kill_pend_xid = 0;
static pid_t     g_kill_pend_pid = 0;
static long long g_kill_pend_ms  = 0;

static int kos27_x11_err_handler(Display* d, XErrorEvent* ev) {
    (void)d;
    g_x11_err_flag = 1;
    if (ev) {
        fprintf(stderr, "KOS27 X11 non-fatal error: code=%u req=%u\n",
                (unsigned)ev->error_code, (unsigned)ev->request_code);
    }
    return 0;
}

/* Sets cursor shape on desktop window: mask bits 1=R, 2=B, 4=L, 8=T */
static void x11_set_cursor_for_mask(int mask) {
    if (!g_x11_mode || !g_x11_dpy || !g_x11_win) return;
    int idx = 0;
    if      ((mask & (1 | 2)) == (1 | 2)) idx = 3; /* BR corner */
    else if ((mask & (4 | 8)) == (4 | 8)) idx = 4; /* TL corner */
    else if ((mask & (1 | 8)) == (1 | 8)) idx = 5; /* TR corner */
    else if ((mask & (4 | 2)) == (4 | 2)) idx = 6; /* BL corner */
    else if (mask & (1 | 4))              idx = 1; /* H resize */
    else if (mask & (2 | 8))              idx = 2; /* V resize */
    if (idx == g_x11_cur_shape) return;
    g_x11_cur_shape = idx;
    if (g_x11_cursors[idx]) {
        XDefineCursor(g_x11_dpy, g_x11_win, g_x11_cursors[idx]);
        XFlush(g_x11_dpy);
    }
}

static void x11_destroy_image(void) {
    if (g_x11_shm_ok && g_x11_dpy) {
        XShmDetach(g_x11_dpy, &g_x11_shminfo);
        XSync(g_x11_dpy, False);
        if (g_x11_img) {
            /* CRITICAL: clear data pointer so XDestroyImage NEVER calls free() on shmat() memory! */
            g_x11_img->data = NULL;
            XDestroyImage(g_x11_img);
            g_x11_img = NULL;
        }
        if (g_x11_shminfo.shmaddr && g_x11_shminfo.shmaddr != (char*)-1) {
            shmdt(g_x11_shminfo.shmaddr);
        }
        g_x11_shm_ok = 0;
        g_x11_shm_pending = 0;
        g_x11_shm_buf = NULL;
        g_x11_shm_px = 0;
        memset(&g_x11_shminfo, 0, sizeof(g_x11_shminfo));
        return;
    }
    if (g_x11_img) {
        g_x11_img->data = NULL;
        XDestroyImage(g_x11_img);
        g_x11_img = NULL;
    }
}

static void x11_recreate_image(void) {
    if (!g_x11_dpy || !g_backbuf || g_scr_w < 320 || g_scr_h < 200) return;
    x11_destroy_image();
    Visual* vis = DefaultVisual(g_x11_dpy, g_x11_scr);
    int depth   = DefaultDepth(g_x11_dpy, g_x11_scr);

    if (XShmQueryExtension(g_x11_dpy)) {
        memset(&g_x11_shminfo, 0, sizeof(g_x11_shminfo));
        XImage* simg = XShmCreateImage(g_x11_dpy, vis, (unsigned int)depth, ZPixmap, NULL,
                                       &g_x11_shminfo, (unsigned int)g_scr_w, (unsigned int)g_scr_h);
        if (simg) {
            size_t bytes = (size_t)simg->bytes_per_line * (size_t)simg->height;
            int shmid = shmget(IPC_PRIVATE, bytes, IPC_CREAT | 0600);
            if (shmid >= 0) {
                char* addr = (char*)shmat(shmid, NULL, 0);
                if (addr && addr != (char*)-1) {
                    g_x11_shminfo.shmid = shmid;
                    g_x11_shminfo.shmaddr = addr;
                    g_x11_shminfo.readOnly = False;
                    simg->data = addr;
                    g_x11_err_flag = 0;
                    Bool attached = XShmAttach(g_x11_dpy, &g_x11_shminfo);
                    XSync(g_x11_dpy, False);
                    shmctl(shmid, IPC_RMID, NULL);
                    if (attached && !g_x11_err_flag && simg->bytes_per_line == g_scr_w * 4) {
                        g_x11_img = simg;
                        g_x11_shm_buf = (uint32_t*)addr;
                        g_x11_shm_px = (size_t)g_scr_w * (size_t)g_scr_h;
                        g_x11_shm_ok = 1;
                        g_x11_shm_pending = 0;
                        return;
                    }
                    if (attached) { XShmDetach(g_x11_dpy, &g_x11_shminfo); XSync(g_x11_dpy, False); }
                    shmdt(addr);
                } else {
                    shmctl(shmid, IPC_RMID, NULL);
                }
            }
            simg->data = NULL;
            XDestroyImage(simg);
        }
    }

    g_x11_img = XCreateImage(g_x11_dpy, vis, (unsigned int)depth, ZPixmap, 0,
                             (char*)g_backbuf, (unsigned int)g_scr_w, (unsigned int)g_scr_h,
                             32, g_scr_w * 4);
}

static int x11_realloc_buffers(int nw, int nh) {
    size_t need = (size_t)nw * (size_t)nh;
    if (need <= g_backbuf_cap && g_backbuf && g_prevbuf) return 1;
    uint32_t* nb = (uint32_t*)calloc(need, 4);
    uint32_t* np = (uint32_t*)calloc(need, 4);
    if (!nb || !np) {
        free(nb);
        free(np);
        return 0;
    }
    free(g_backbuf);
    free(g_prevbuf);
    g_backbuf = nb;
    g_prevbuf = np;
    g_backbuf_cap = need;
    return 1;
}

static void x11_sync_kbd_from_xkb(int* kbd_ru) {
    if (!g_x11_mode || !g_x11_dpy || !g_x11_has_xkb || !kbd_ru) return;
    XkbStateRec st;
    if (XkbGetState(g_x11_dpy, XkbUseCoreKbd, &st) == Success) {
        *kbd_ru = (st.group == 1) ? 1 : 0;
    }
}

static void x11_set_xkb_group(int ru) {
    if (!g_x11_mode || !g_x11_dpy || !g_x11_has_xkb) return;
    XkbLockGroup(g_x11_dpy, XkbUseCoreKbd, (unsigned int)(ru ? 1 : 0));
    XFlush(g_x11_dpy);
}

static int x11_init_desktop(void) {
    g_x11_dpy = XOpenDisplay(NULL);
    if (!g_x11_dpy) return 0;
    XSetErrorHandler(kos27_x11_err_handler);
    g_x11_scr = DefaultScreen(g_x11_dpy);
    int depth = DefaultDepth(g_x11_dpy, g_x11_scr);
    if (depth != 24 && depth != 32) {
        XCloseDisplay(g_x11_dpy);
        g_x11_dpy = NULL;
        return 0;
    }

    int xkb_ev = 0, xkb_err = 0, xkb_maj = XkbMajorVersion, xkb_min = XkbMinorVersion;
    g_x11_has_xkb = XkbQueryExtension(g_x11_dpy, NULL, &xkb_ev, &xkb_err, &xkb_maj, &xkb_min) ? 1 : 0;

    Window root = RootWindow(g_x11_dpy, g_x11_scr);
    XWindowAttributes ra;
    memset(&ra, 0, sizeof(ra));
    if (XGetWindowAttributes(g_x11_dpy, root, &ra) && ra.width >= 320 && ra.height >= 200) {
        g_scr_w = g_fb_w = ra.width;
        g_scr_h = g_fb_h = ra.height;
    } else {
        g_scr_w = g_fb_w = DisplayWidth(g_x11_dpy, g_x11_scr);
        g_scr_h = g_fb_h = DisplayHeight(g_x11_dpy, g_x11_scr);
    }
    if (g_scr_w < 320) g_scr_w = g_fb_w = 1024;
    if (g_scr_h < 200) g_scr_h = g_fb_h = 768;
    g_fb_bpp = 32;
    g_fb_pitch = g_scr_w * 4;

    if (!x11_realloc_buffers(g_scr_w, g_scr_h)) {
        XCloseDisplay(g_x11_dpy);
        g_x11_dpy = NULL;
        return 0;
    }

    XSelectInput(g_x11_dpy, root, StructureNotifyMask | PropertyChangeMask);
    g_a_client_list  = XInternAtom(g_x11_dpy, "_NET_CLIENT_LIST", False);
    g_a_active_win   = XInternAtom(g_x11_dpy, "_NET_ACTIVE_WINDOW", False);
    g_a_wm_name      = XInternAtom(g_x11_dpy, "_NET_WM_NAME", False);
    g_a_wm_state     = XInternAtom(g_x11_dpy, "_NET_WM_STATE", False);
    g_a_state_hidden = XInternAtom(g_x11_dpy, "_NET_WM_STATE_HIDDEN", False);
    g_a_state_skip   = XInternAtom(g_x11_dpy, "_NET_WM_STATE_SKIP_TASKBAR", False);
    g_a_win_type     = XInternAtom(g_x11_dpy, "_NET_WM_WINDOW_TYPE", False);
    g_a_type_desktop = XInternAtom(g_x11_dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    g_a_type_dock    = XInternAtom(g_x11_dpy, "_NET_WM_WINDOW_TYPE_DOCK", False);
    g_a_wm_pid       = XInternAtom(g_x11_dpy, "_NET_WM_PID", False);
    g_a_close_win    = XInternAtom(g_x11_dpy, "_NET_CLOSE_WINDOW", False);
    g_a_wm_protocols = XInternAtom(g_x11_dpy, "WM_PROTOCOLS", False);
    g_a_wm_del_win   = XInternAtom(g_x11_dpy, "WM_DELETE_WINDOW", False);

    XSetWindowAttributes swa;
    memset(&swa, 0, sizeof(swa));
    swa.background_pixel = BlackPixel(g_x11_dpy, g_x11_scr);
    swa.event_mask = ExposureMask | KeyPressMask | KeyReleaseMask |
                     ButtonPressMask | ButtonReleaseMask | PointerMotionMask |
                     StructureNotifyMask;

    g_x11_win = XCreateWindow(g_x11_dpy, root, 0, 0, (unsigned int)g_scr_w, (unsigned int)g_scr_h,
                              0, CopyFromParent, InputOutput, CopyFromParent,
                              CWBackPixel | CWEventMask, &swa);

    Atom a_type = XInternAtom(g_x11_dpy, "_NET_WM_WINDOW_TYPE", False);
    Atom a_desk = XInternAtom(g_x11_dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    XChangeProperty(g_x11_dpy, g_x11_win, a_type, XA_ATOM, 32, PropModeReplace, (unsigned char*)&a_desk, 1);

    Atom a_state = XInternAtom(g_x11_dpy, "_NET_WM_STATE", False);
    Atom states[2] = {
        XInternAtom(g_x11_dpy, "_NET_WM_STATE_BELOW", False),
        XInternAtom(g_x11_dpy, "_NET_WM_STATE_STICKY", False)
    };
    XChangeProperty(g_x11_dpy, g_x11_win, a_state, XA_ATOM, 32, PropModeReplace, (unsigned char*)states, 2);

    XStoreName(g_x11_dpy, g_x11_win, "KOS27 Desktop");
    if (g_a_wm_del_win) XSetWMProtocols(g_x11_dpy, g_x11_win, &g_a_wm_del_win, 1);
    g_x11_gc = XCreateGC(g_x11_dpy, g_x11_win, 0, NULL);

    /* Create native resize arrow cursors so KOS27 windows feel identical to Openbox/Windows! */
    g_x11_cursors[0] = XCreateFontCursor(g_x11_dpy, XC_left_ptr);
    g_x11_cursors[1] = XCreateFontCursor(g_x11_dpy, XC_sb_h_double_arrow);
    g_x11_cursors[2] = XCreateFontCursor(g_x11_dpy, XC_sb_v_double_arrow);
    g_x11_cursors[3] = XCreateFontCursor(g_x11_dpy, XC_bottom_right_corner);
    g_x11_cursors[4] = XCreateFontCursor(g_x11_dpy, XC_top_left_corner);
    g_x11_cursors[5] = XCreateFontCursor(g_x11_dpy, XC_top_right_corner);
    g_x11_cursors[6] = XCreateFontCursor(g_x11_dpy, XC_bottom_left_corner);
    g_x11_cur_shape = 0;
    if (g_x11_cursors[0]) XDefineCursor(g_x11_dpy, g_x11_win, g_x11_cursors[0]);

    XSetWindowAttributes ova;
    memset(&ova, 0, sizeof(ova));
    ova.background_pixel = BlackPixel(g_x11_dpy, g_x11_scr);
    ova.override_redirect = True;
    ova.event_mask = ExposureMask | KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    g_x11_ov_win = XCreateWindow(g_x11_dpy, root, 0, 0, (unsigned int)g_scr_w, (unsigned int)g_scr_h,
                                 0, CopyFromParent, InputOutput, CopyFromParent,
                                 CWBackPixel | CWOverrideRedirect | CWEventMask, &ova);
    g_x11_ov_gc = XCreateGC(g_x11_dpy, g_x11_ov_win, 0, NULL);
    g_x11_ov_active = 0;

    x11_recreate_image();

    XMapWindow(g_x11_dpy, g_x11_win);
    XLowerWindow(g_x11_dpy, g_x11_win);
    XFlush(g_x11_dpy);

    g_x11_mode = 1;
    g_fb_full_dirty = 1;
    return 1;
}

static void x11_close_desktop(void) {
    if (!g_x11_dpy) return;
    if (g_x11_ov_active) XUngrabKeyboard(g_x11_dpy, CurrentTime);
    x11_destroy_image();
    for (int i = 0; i < 7; i++) {
        if (g_x11_cursors[i]) { XFreeCursor(g_x11_dpy, g_x11_cursors[i]); g_x11_cursors[i] = 0; }
    }
    if (g_x11_ov_gc)  { XFreeGC(g_x11_dpy, g_x11_ov_gc); g_x11_ov_gc = NULL; }
    if (g_x11_ov_win) { XDestroyWindow(g_x11_dpy, g_x11_ov_win); g_x11_ov_win = 0; }
    if (g_x11_gc)     { XFreeGC(g_x11_dpy, g_x11_gc); g_x11_gc = NULL; }
    if (g_x11_win)    { XDestroyWindow(g_x11_dpy, g_x11_win); g_x11_win = 0; }
    XCloseDisplay(g_x11_dpy);
    g_x11_dpy = NULL;
    free(g_x11_tintbuf); g_x11_tintbuf = NULL; g_x11_tintcap = 0;
    g_x11_ov_active = 0;
    g_x11_mode = 0;
    g_xwin_cnt = 0;
    g_sd_xcnt = 0;
    g_kill_pend_xid = 0; g_kill_pend_pid = 0; g_kill_pend_ms = 0;
}

static void x11_blit_rect(int rx, int ry, int rw, int rh) {
    if (!g_x11_dpy || !g_x11_img || !g_backbuf) return;
    Window dst_win = g_x11_ov_active ? g_x11_ov_win : g_x11_win;
    GC     dst_gc  = g_x11_ov_active ? g_x11_ov_gc  : g_x11_gc;
    if (!dst_win || !dst_gc) return;

    if (rx < 0) { rw += rx; rx = 0; }
    if (ry < 0) { rh += ry; ry = 0; }
    if (rx + rw > g_scr_w) rw = g_scr_w - rx;
    if (ry + rh > g_scr_h) rh = g_scr_h - ry;
    if (rw <= 0 || rh <= 0) return;

    int sw_dim = (!g_bl_hw_ok && g_brightness < 100) ? g_brightness : 100;
    int need_tint = (sw_dim != 100 || g_night_light);
    uint32_t rm_k = (uint32_t)((sw_dim * 256) / 100);
    uint32_t gm_k = (uint32_t)(((g_night_light ? (sw_dim * 90) / 100 : sw_dim) * 256) / 100);
    uint32_t bm_k = (uint32_t)(((g_night_light ? (sw_dim * 68) / 100 : sw_dim) * 256) / 100);

    /* FAST ZERO-COPY MIT-SHM PATH (sync BEFORE overwrite so Xorg blits asynchronously!) */
    if (g_x11_shm_ok && g_x11_shm_buf && g_x11_shm_px >= (size_t)g_scr_w * (size_t)g_scr_h) {
        if (g_x11_shm_pending) {
            XSync(g_x11_dpy, False);
            g_x11_shm_pending = 0;
        }
        if (!need_tint) {
            if (rx == 0 && rw == g_scr_w) {
                memcpy(g_x11_shm_buf + (size_t)ry * (size_t)g_scr_w,
                       g_backbuf + (size_t)ry * (size_t)g_scr_w,
                       (size_t)rh * (size_t)g_scr_w * 4u);
            } else {
                size_t rb = (size_t)rw * 4u;
                for (int y = ry; y < ry + rh; y++) {
                    size_t off = (size_t)y * (size_t)g_scr_w + (size_t)rx;
                    memcpy(g_x11_shm_buf + off, g_backbuf + off, rb);
                }
            }
        } else {
            for (int y = ry; y < ry + rh; y++) {
                size_t off = (size_t)y * (size_t)g_scr_w + (size_t)rx;
                const uint32_t* __restrict__ s = g_backbuf + off;
                uint32_t* __restrict__ d = g_x11_shm_buf + off;
                for (int x = 0; x < rw; x++) {
                    uint32_t c = s[x];
                    uint32_t r = (((c >> 16) & 0xFFu) * rm_k) >> 8;
                    uint32_t g = (((c >> 8)  & 0xFFu) * gm_k) >> 8;
                    uint32_t b = ((c & 0xFFu) * bm_k) >> 8;
                    d[x] = (r << 16) | (g << 8) | b;
                }
            }
        }
        XShmPutImage(g_x11_dpy, dst_win, dst_gc, g_x11_img, rx, ry, rx, ry, (unsigned int)rw, (unsigned int)rh, False);
        XFlush(g_x11_dpy);
        g_x11_shm_pending = 1;
        return;
    }

    /* Standard XPutImage fallback */
    if (!need_tint) {
        XPutImage(g_x11_dpy, dst_win, dst_gc, g_x11_img, rx, ry, rx, ry, (unsigned int)rw, (unsigned int)rh);
        return;
    }
    size_t need = (size_t)rw * (size_t)rh;
    if (need > g_x11_tintcap) {
        uint32_t* nt = (uint32_t*)malloc(need * 4u);
        if (nt) { free(g_x11_tintbuf); g_x11_tintbuf = nt; g_x11_tintcap = need; }
    }
    if (!g_x11_tintbuf || need > g_x11_tintcap) {
        XPutImage(g_x11_dpy, dst_win, dst_gc, g_x11_img, rx, ry, rx, ry, (unsigned int)rw, (unsigned int)rh);
        return;
    }
    for (int y = 0; y < rh; y++) {
        const uint32_t* __restrict__ s = g_backbuf + (size_t)(ry + y) * (size_t)g_scr_w + rx;
        uint32_t* __restrict__ d = g_x11_tintbuf + (size_t)y * (size_t)rw;
        for (int x = 0; x < rw; x++) {
            uint32_t c = s[x];
            uint32_t r = (((c >> 16) & 0xFFu) * rm_k) >> 8;
            uint32_t g = (((c >> 8)  & 0xFFu) * gm_k) >> 8;
            uint32_t b = ((c & 0xFFu) * bm_k) >> 8;
            d[x] = (r << 16) | (g << 8) | b;
        }
    }
    Visual* vis = DefaultVisual(g_x11_dpy, g_x11_scr);
    int depth   = DefaultDepth(g_x11_dpy, g_x11_scr);
    XImage* timg = XCreateImage(g_x11_dpy, vis, (unsigned int)depth, ZPixmap, 0,
                                (char*)g_x11_tintbuf, (unsigned int)rw, (unsigned int)rh, 32, rw * 4);
    if (timg) {
        XPutImage(g_x11_dpy, dst_win, dst_gc, timg, 0, 0, rx, ry, (unsigned int)rw, (unsigned int)rh);
        timg->data = NULL;
        XDestroyImage(timg);
    }
}

static void x11_check_screen_resize(void) {
    if (!g_x11_dpy || !g_x11_win) return;
    XWindowAttributes ra;
    memset(&ra, 0, sizeof(ra));
    if (!XGetWindowAttributes(g_x11_dpy, RootWindow(g_x11_dpy, g_x11_scr), &ra)) return;
    int nw = ra.width, nh = ra.height;
    if (nw >= 320 && nh >= 200 && (nw != g_scr_w || nh != g_scr_h)) {
        if (!x11_realloc_buffers(nw, nh)) return;
        g_scr_w = g_fb_w = nw;
        g_scr_h = g_fb_h = nh;
        g_fb_pitch = g_scr_w * 4;
        XMoveResizeWindow(g_x11_dpy, g_x11_win, 0, 0, (unsigned int)nw, (unsigned int)nh);
        if (g_x11_ov_win) XMoveResizeWindow(g_x11_dpy, g_x11_ov_win, 0, 0, (unsigned int)nw, (unsigned int)nh);
        x11_recreate_image();
        g_wp_cache_id = -1;
        g_fb_full_dirty = 1;
        g_need_redraw = 1;
    }
}

static void x11_raise_fullscreen_overlay(int enable) {
    if (!g_x11_dpy || !g_x11_ov_win) return;
    if (enable) {
        if (!g_x11_ov_active) {
            XMoveResizeWindow(g_x11_dpy, g_x11_ov_win, 0, 0, (unsigned int)g_scr_w, (unsigned int)g_scr_h);
            XMapRaised(g_x11_dpy, g_x11_ov_win);
            g_x11_ov_active = 1;
        } else {
            XRaiseWindow(g_x11_dpy, g_x11_ov_win);
        }
        XSetInputFocus(g_x11_dpy, g_x11_ov_win, RevertToParent, CurrentTime);
        XFlush(g_x11_dpy);
    } else {
        if (g_x11_ov_active) {
            XUngrabKeyboard(g_x11_dpy, CurrentTime);
            XUnmapWindow(g_x11_dpy, g_x11_ov_win);
            g_x11_ov_active = 0;
        }
        if (g_x11_win) {
            XLowerWindow(g_x11_dpy, g_x11_win);
            XSetInputFocus(g_x11_dpy, g_x11_win, RevertToPointerRoot, CurrentTime);
        }
        g_fb_full_dirty = 1;
        XFlush(g_x11_dpy);
    }
}


static void x11_format_ext_title(const char* raw_cp, char* out, size_t n) {
    if (!raw_cp || !raw_cp[0]) { snprintf(out, n, "\316\352\355\356 X11"); return; }
    if (strstr(raw_cp, "Chromium")) {
        snprintf(out, n, "Chromium: %.34s", raw_cp);
    } else if (strstr(raw_cp, "Happ") || strstr(raw_cp, "happ")) {
        snprintf(out, n, "Happ VPN");
    } else if (strstr(raw_cp, "Steam")) {
        snprintf(out, n, "Steam: %.36s", raw_cp);
    } else {
        snprintf(out, n, "%.44s", raw_cp);
    }
}

static void x11_read_win_title(Window w, char* out, size_t n) {
    out[0] = 0;
    if (!g_x11_dpy || !w) return;
    Atom actual = 0; int fmt = 0; unsigned long cnt = 0, rem = 0; unsigned char* data = NULL;
    if (g_a_wm_name && XGetWindowProperty(g_x11_dpy, w, g_a_wm_name, 0, 64, False, AnyPropertyType,
                                          &actual, &fmt, &cnt, &rem, &data) == Success && data) {
        if (cnt > 0 && fmt == 8) {
            char tmp[128]; size_t cl = cnt < 127 ? (size_t)cnt : 127;
            memcpy(tmp, data, cl); tmp[cl] = 0;
            char cp_b[64]; utf8_to_cp1251(tmp, cp_b, (int)sizeof(cp_b));
            x11_format_ext_title(cp_b, out, n);
        }
        XFree(data);
        if (out[0]) return;
    }
    data = NULL;
    if (XGetWindowProperty(g_x11_dpy, w, XA_WM_NAME, 0, 64, False, AnyPropertyType,
                           &actual, &fmt, &cnt, &rem, &data) == Success && data) {
        if (cnt > 0 && fmt == 8) {
            char tmp[128]; size_t cl = cnt < 127 ? (size_t)cnt : 127;
            memcpy(tmp, data, cl); tmp[cl] = 0;
            char cp_b[64]; utf8_to_cp1251(tmp, cp_b, (int)sizeof(cp_b));
            x11_format_ext_title(cp_b, out, n);
        }
        XFree(data);
        if (out[0]) return;
    }
    XClassHint ch;
    memset(&ch, 0, sizeof(ch));
    if (XGetClassHint(g_x11_dpy, w, &ch)) {
        const char* nm = (ch.res_class && ch.res_class[0]) ? ch.res_class : (ch.res_name ? ch.res_name : "");
        if (nm[0]) {
            char cp_b[64]; utf8_to_cp1251(nm, cp_b, (int)sizeof(cp_b));
            x11_format_ext_title(cp_b, out, n);
        }
        if (ch.res_name) XFree(ch.res_name);
        if (ch.res_class) XFree(ch.res_class);
    }
    if (!out[0]) snprintf(out, n, "\316\352\355\356 X11");
}

static int x11_refresh_clients(void) {
    if (!g_x11_mode || !g_x11_dpy || !g_a_client_list) return 0;
    Window root = RootWindow(g_x11_dpy, g_x11_scr);
    Atom actual = 0; int fmt = 0; unsigned long cnt = 0, rem = 0; unsigned char* data = NULL;

    Window active_w = 0;
    if (g_a_active_win && XGetWindowProperty(g_x11_dpy, root, g_a_active_win, 0, 1, False, XA_WINDOW,
                                             &actual, &fmt, &cnt, &rem, &data) == Success && data) {
        if (cnt >= 1 && fmt == 32) active_w = *(Window*)data;
        XFree(data);
    }

    XExtWin next[XWIN_MAX];
    memset(next, 0, sizeof(next));
    int ncnt = 0;

    data = NULL;
    if (XGetWindowProperty(g_x11_dpy, root, g_a_client_list, 0, 128, False, XA_WINDOW,
                           &actual, &fmt, &cnt, &rem, &data) == Success && data) {
        if (fmt == 32 && cnt > 0) {
            const Window* wlist = (const Window*)data;
            for (unsigned long i = 0; i < cnt && ncnt < XWIN_MAX; i++) {
                Window w = wlist[i];
                if (!w || w == g_x11_win || w == g_x11_ov_win || w == root) continue;
                int skip = 0;
                unsigned char* td = NULL; unsigned long tcnt = 0;
                if (g_a_win_type && XGetWindowProperty(g_x11_dpy, w, g_a_win_type, 0, 8, False, XA_ATOM,
                                                       &actual, &fmt, &tcnt, &rem, &td) == Success && td) {
                    const Atom* ta = (const Atom*)td;
                    for (unsigned long k = 0; k < tcnt; k++)
                        if (ta[k] == g_a_type_desktop || ta[k] == g_a_type_dock) { skip = 1; break; }
                    XFree(td);
                }
                if (skip) continue;

                int hidden = 0;
                unsigned char* sd = NULL; unsigned long scnt = 0;
                if (g_a_wm_state && XGetWindowProperty(g_x11_dpy, w, g_a_wm_state, 0, 16, False, XA_ATOM,
                                                       &actual, &fmt, &scnt, &rem, &sd) == Success && sd) {
                    const Atom* sa = (const Atom*)sd;
                    for (unsigned long k = 0; k < scnt; k++) {
                        if (sa[k] == g_a_state_skip)   { skip = 1; break; }
                        if (sa[k] == g_a_state_hidden) { hidden = 1; }
                    }
                    XFree(sd);
                }
                if (skip) continue;

                XWindowAttributes wa;
                memset(&wa, 0, sizeof(wa));
                if (XGetWindowAttributes(g_x11_dpy, w, &wa)) {
                    if (wa.map_state == IsUnmapped) hidden = 1;
                    next[ncnt].w = wa.width;
                    next[ncnt].h = wa.height;
                    Window child_ret = 0; int tx = 0, ty = 0;
                    if (XTranslateCoordinates(g_x11_dpy, w, root, 0, 0, &tx, &ty, &child_ret)) {
                        next[ncnt].x = tx; next[ncnt].y = ty;
                    } else { next[ncnt].x = wa.x; next[ncnt].y = wa.y; }
                } else continue;

                pid_t wpid = 0;
                unsigned char* pd = NULL; unsigned long pcnt = 0;
                if (g_a_wm_pid && XGetWindowProperty(g_x11_dpy, w, g_a_wm_pid, 0, 1, False, XA_CARDINAL,
                                                     &actual, &fmt, &pcnt, &rem, &pd) == Success && pd) {
                    if (pcnt >= 1 && fmt == 32) wpid = (pid_t)(*(unsigned long*)pd);
                    XFree(pd);
                }

                int known = 0;
                for (int oi = 0; oi < g_xwin_cnt; oi++) if (g_xwins[oi].xid == w) { known = 1; break; }
                if (!known) XSelectInput(g_x11_dpy, w, PropertyChangeMask);
                next[ncnt].xid = w; next[ncnt].pid = wpid; next[ncnt].hidden = hidden;
                next[ncnt].active = (!hidden && w == active_w) ? 1 : 0;
                x11_read_win_title(w, next[ncnt].title, sizeof(next[ncnt].title));
                ncnt++;
            }
        }
        XFree(data);
    }

    int changed = (ncnt != g_xwin_cnt) || (ncnt > 0 && memcmp(next, g_xwins, (size_t)ncnt * sizeof(XExtWin)) != 0);
    if (changed) {
        g_xwin_cnt = ncnt;
        if (ncnt > 0) memcpy(g_xwins, next, (size_t)ncnt * sizeof(XExtWin));
    }
    return changed;
}

static void x11_xwin_activate(Window xid) {
    if (!g_x11_mode || !g_x11_dpy || !xid) return;
    Window root = RootWindow(g_x11_dpy, g_x11_scr);
    XMapRaised(g_x11_dpy, xid);
    if (g_a_active_win) {
        XEvent ev; memset(&ev, 0, sizeof(ev));
        ev.xclient.type = ClientMessage; ev.xclient.window = xid;
        ev.xclient.message_type = g_a_active_win; ev.xclient.format = 32;
        ev.xclient.data.l[0] = 2; ev.xclient.data.l[1] = CurrentTime;
        XSendEvent(g_x11_dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    }
    XFlush(g_x11_dpy);
    for (int i = 0; i < g_xwin_cnt; i++) {
        if (g_xwins[i].xid == xid) { g_xwins[i].hidden = 0; g_xwins[i].active = 1; }
        else g_xwins[i].active = 0;
    }
}

static void x11_xwin_iconify(Window xid) {
    if (!g_x11_mode || !g_x11_dpy || !xid) return;
    XIconifyWindow(g_x11_dpy, xid, g_x11_scr);
    XFlush(g_x11_dpy);
    for (int i = 0; i < g_xwin_cnt; i++) {
        if (g_xwins[i].xid == xid) { g_xwins[i].hidden = 1; g_xwins[i].active = 0; }
    }
}

static void x11_xwin_close(Window xid, pid_t pid, int allow_sigterm) {
    if (!g_x11_mode || !g_x11_dpy || !xid) return;
    Window root = RootWindow(g_x11_dpy, g_x11_scr);
    if (g_a_close_win) {
        XEvent ev; memset(&ev, 0, sizeof(ev));
        ev.xclient.type = ClientMessage; ev.xclient.window = xid;
        ev.xclient.message_type = g_a_close_win; ev.xclient.format = 32;
        ev.xclient.data.l[0] = CurrentTime; ev.xclient.data.l[1] = 2;
        XSendEvent(g_x11_dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
    }
    XFlush(g_x11_dpy);
    if (allow_sigterm && pid > 1 && pid != getpid()) {
        struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
        g_kill_pend_xid = xid;
        g_kill_pend_pid = pid;
        g_kill_pend_ms  = (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL + 180LL;
    }
}

static int x11_poll_pending_kill(const struct timespec* now) {
    if (!g_kill_pend_xid || !g_x11_mode || !g_x11_dpy) return 0;
    long long nms = (long long)now->tv_sec * 1000LL + now->tv_nsec / 1000000LL;
    if (nms < g_kill_pend_ms) return 0;
    Window xid = g_kill_pend_xid;
    pid_t  pid = g_kill_pend_pid;
    g_kill_pend_xid = 0; g_kill_pend_pid = 0; g_kill_pend_ms = 0;
    int ch = x11_refresh_clients();
    int still_there = 0;
    for (int i = 0; i < g_xwin_cnt; i++) if (g_xwins[i].xid == xid) { still_there = 1; break; }
    if (still_there && pid > 1 && pid != getpid() && kill(pid, 0) == 0) {
        kill(pid, SIGTERM);
        ch = 1;
    }
    return ch;
}

static int x11_rect_overlaps_ext(int rx, int ry, int rw, int rh) {
    for (int i = 0; i < g_xwin_cnt; i++) {
        if (g_xwins[i].hidden) continue;
        int ex = g_xwins[i].x - 6, ey = g_xwins[i].y - 28;
        int ew = g_xwins[i].w + 12, eh = g_xwins[i].h + 34;
        if (rx < ex + ew && rx + rw > ex && ry < ey + eh && ry + rh > ey) return 1;
    }
    return 0;
}

static void x11_iconify_overlapping(int rx, int ry, int rw, int rh) {
    if (!g_x11_mode || !g_x11_dpy || g_xwin_cnt <= 0) return;
    int did = 0;
    for (int i = 0; i < g_xwin_cnt; i++) {
        if (g_xwins[i].hidden) continue;
        int ex = g_xwins[i].x - 6, ey = g_xwins[i].y - 28;
        int ew = g_xwins[i].w + 12, eh = g_xwins[i].h + 34;
        if (rx < ex + ew && rx + rw > ex && ry < ey + eh && ry + rh > ey) {
            XIconifyWindow(g_x11_dpy, g_xwins[i].xid, g_x11_scr);
            g_xwins[i].hidden = 1; g_xwins[i].active = 0; did = 1;
        }
    }
    if (did) XFlush(g_x11_dpy);
}

static void x11_iconify_all(void) {
    if (!g_x11_mode || !g_x11_dpy) return;
    g_sd_xcnt = 0;
    int did = 0;
    for (int i = 0; i < g_xwin_cnt; i++) {
        if (!g_xwins[i].hidden) {
            if (g_sd_xcnt < XWIN_MAX) g_sd_xids[g_sd_xcnt++] = g_xwins[i].xid;
            XIconifyWindow(g_x11_dpy, g_xwins[i].xid, g_x11_scr);
            g_xwins[i].hidden = 1; g_xwins[i].active = 0; did = 1;
        }
    }
    if (did) XFlush(g_x11_dpy);
}

static void x11_restore_saved_desktop(void) {
    if (!g_x11_mode || !g_x11_dpy || g_sd_xcnt <= 0) return;
    for (int k = 0; k < g_sd_xcnt; k++) {
        Window xid = g_sd_xids[k];
        for (int i = 0; i < g_xwin_cnt; i++) {
            if (g_xwins[i].xid == xid) {
                x11_xwin_activate(xid);
                break;
            }
        }
    }
    g_sd_xcnt = 0;
}


static int x11_capture_root_rgb32(uint32_t** out_buf, int* out_w, int* out_h) {
    if (!g_x11_mode || !g_x11_dpy || g_headless || g_scr_w <= 0 || g_scr_h <= 0) return 0;
    Window root = RootWindow(g_x11_dpy, g_x11_scr);
    XWindowAttributes ra;
    memset(&ra, 0, sizeof(ra));
    if (!XGetWindowAttributes(g_x11_dpy, root, &ra) || ra.width <= 0 || ra.height <= 0) return 0;
    int w = ra.width, h = ra.height;
    XImage* xi = XGetImage(g_x11_dpy, root, 0, 0, (unsigned int)w, (unsigned int)h, AllPlanes, ZPixmap);
    if (!xi) return 0;
    uint32_t* buf = (uint32_t*)malloc((size_t)w * (size_t)h * 4u);
    if (!buf) { XDestroyImage(xi); return 0; }
    unsigned long rm = xi->red_mask   ? xi->red_mask   : 0x00FF0000ul;
    unsigned long gm = xi->green_mask ? xi->green_mask : 0x0000FF00ul;
    unsigned long bm = xi->blue_mask  ? xi->blue_mask  : 0x000000FFul;
    int rs = __builtin_ctzl(rm), gs = __builtin_ctzl(gm), bs = __builtin_ctzl(bm);
    for (int y = 0; y < h; y++) {
        uint32_t* dst = buf + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            unsigned long px = XGetPixel(xi, x, y);
            uint32_t r = (uint32_t)((px & rm) >> rs) & 0xFFu;
            uint32_t g = (uint32_t)((px & gm) >> gs) & 0xFFu;
            uint32_t b = (uint32_t)((px & bm) >> bs) & 0xFFu;
            dst[x] = (r << 16) | (g << 8) | b;
        }
    }
    XDestroyImage(xi);
    *out_buf = buf; *out_w = w; *out_h = h;
    return 1;
}

#endif