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

    XSelectInput(g_x11_dpy, root, StructureNotifyMask);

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

#endif
