
#ifndef KOS27_MEDIA_H
#define KOS27_MEDIA_H
#include <linux/videodev2.h>

#define CAM_W 320
#define CAM_H 240
#define IMGV_W 560
#define IMGV_H 340

static pthread_mutex_t g_cam_mtx = PTHREAD_MUTEX_INITIALIZER;
static uint32_t g_cam_rgb[CAM_W * CAM_H];
static int      g_cam_running = 0, g_cam_ok = 0;
static _Atomic int g_cam_stop     = 0;
static _Atomic int g_cam_visible  = 1;
static char     g_cam_name[56]   = "\302\345\341-\352\340\354\345\360\340 \355\345 \340\352\362\350\342\355\340";
static char     g_cam_status[76] = "\315\340\346\354\350\362\345 \253\302\352\353. \352\340\354\345\360\363\273 \344\353\377 \347\340\357\363\361\352\340.";
static int      g_photo_seq      = 1;
static int      g_screen_seq     = 1;

/* Toast notification banner (e.g. "\321\352\360\350\355\370\356\362 \361\356\365\360\340\355\270\355: C:\Screen_001.bmp") */
static pthread_mutex_t g_toast_mtx = PTHREAD_MUTEX_INITIALIZER;
static char     g_toast_msg[88]  = "";
static time_t   g_toast_until    = 0;

static void show_toast(const char* msg, int seconds) {
    pthread_mutex_lock(&g_toast_mtx);
    snprintf(g_toast_msg, sizeof(g_toast_msg), "%.84s", msg);
    g_toast_until = time(NULL) + seconds;
    pthread_mutex_unlock(&g_toast_mtx);
    kos_request_redraw();
}

/* Microphone live meter + WAV voice recorder */
static _Atomic int g_mic_level    = 0;
static _Atomic int g_mic_monitor  = 0;
static int      g_mic_rec_active  = 0;
static pid_t    g_mic_rec_pid     = -1;
static char     g_mic_last_wav[48]= "";
static char     g_mic_status[96]  = "\314\350\352\360\356\364\356\355 \343\356\362\356\342 (Intel HDA Capture).";
static int      g_voice_seq       = 1;

static inline uint8_t clamp_u8(int v) { return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v)); }

static void yuyv_to_rgb32(const uint8_t* __restrict__ src, uint32_t* __restrict__ dst, int src_w, int src_h, int stride) {
    if (src_w < 2 || src_h < 1) return;
    if (stride < src_w * 2) stride = src_w * 2;
    uint32_t step_x = ((uint32_t)src_w << 16) / (uint32_t)CAM_W;
    uint32_t step_y = ((uint32_t)src_h << 16) / (uint32_t)CAM_H;
    uint32_t fy = 0;
    for (int y = 0; y < CAM_H; y++, fy += step_y) {
        const uint8_t* __restrict__ row = src + (size_t)(fy >> 16) * (size_t)stride;
        uint32_t* __restrict__ drow = dst + (size_t)y * (size_t)CAM_W;
        uint32_t fx = 0;
        for (int x = 0; x < CAM_W; x += 2, fx += (step_x << 1)) {
            int sx = (int)((fx >> 16) & ~1u);
            int y0 = row[sx*2], u = row[sx*2+1]-128, y1 = row[sx*2+2], v = row[sx*2+3]-128;
            int rv = (359 * v) >> 8, guv = (88 * u + 183 * v) >> 8, bu = (454 * u) >> 8;
            drow[x]   = ((uint32_t)clamp_u8(y0 + rv) << 16) | ((uint32_t)clamp_u8(y0 - guv) << 8) | clamp_u8(y0 + bu);
            drow[x+1] = ((uint32_t)clamp_u8(y1 + rv) << 16) | ((uint32_t)clamp_u8(y1 - guv) << 8) | clamp_u8(y1 + bu);
        }
    }
}

static void cam_draw_test_pattern(void) {
    for (int y = 0; y < CAM_H; y++) for (int x = 0; x < CAM_W; x++)
        g_cam_rgb[y*CAM_W+x] = ((uint32_t)(30+(x*160)/CAM_W)<<16)|((uint32_t)(60+(y*150)/CAM_H)<<8)|140u;
}

static void* cam_capture_thread(void* arg) {
    (void)arg;
    if (g_headless) {
        pthread_mutex_lock(&g_cam_mtx); cam_draw_test_pattern(); g_cam_ok = 1;
        strcpy(g_cam_name, "HP TrueVision HD (\322\345\361\362)"); strcpy(g_cam_status, "\312\340\354\345\360\340 \340\352\362\350\342\355\340 (320x240 V4L2).");
        kos_request_redraw(); pthread_mutex_unlock(&g_cam_mtx); return NULL;
    }
    int fd = -1;
    for (int idx = 0; idx < 4; idx++) {
        char dev[32]; snprintf(dev, sizeof(dev), "/dev/video%d", idx);
        int tfd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC); if (tfd < 0) continue;
        struct v4l2_capability cap; memset(&cap, 0, sizeof(cap));
        if (ioctl(tfd, VIDIOC_QUERYCAP, &cap) == 0 && (cap.capabilities & V4L2_CAP_VIDEO_CAPTURE)) {
            fd = tfd; pthread_mutex_lock(&g_cam_mtx); utf8_to_cp1251((const char*)cap.card, g_cam_name, sizeof(g_cam_name)); pthread_mutex_unlock(&g_cam_mtx); break;
        }
        close(tfd);
    }
    if (fd < 0) {
        pthread_mutex_lock(&g_cam_mtx); g_cam_ok = 0; g_cam_running = 0;
        strcpy(g_cam_name, "\312\340\354\345\360\340 \355\345 \355\340\351\344\345\355\340"); strcpy(g_cam_status, "\315\345\362 \344\356\361\362\363\357\340 \352 \342\345\341-\352\340\354\345\360\345 (/dev/video0).");
        kos_request_redraw(); pthread_mutex_unlock(&g_cam_mtx); return NULL;
    }
    struct v4l2_format fmt; memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; fmt.fmt.pix.width = CAM_W; fmt.fmt.pix.height = CAM_H;
    fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV; fmt.fmt.pix.field = V4L2_FIELD_ANY;
    if (ioctl(fd, VIDIOC_S_FMT, &fmt) < 0 || fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_YUYV) {
        close(fd);
        pthread_mutex_lock(&g_cam_mtx);
        g_cam_ok = 0; g_cam_running = 0;
        strcpy(g_cam_status, "\312\340\354\345\360\340 \355\345 \357\356\344\344\345\360\346\350\342\340\345\362 \364\356\360\354\340\362 YUYV.");
        pthread_mutex_unlock(&g_cam_mtx);
        kos_request_redraw();
        return NULL;
    }
    int fw = (int)fmt.fmt.pix.width, fh = (int)fmt.fmt.pix.height, fstride = (int)fmt.fmt.pix.bytesperline;
    struct v4l2_requestbuffers req; memset(&req, 0, sizeof(req));
    req.count = 2; req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; req.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &req) < 0 || req.count < 1) {
        close(fd);
        pthread_mutex_lock(&g_cam_mtx);
        g_cam_ok = 0; g_cam_running = 0;
        strcpy(g_cam_status, "\315\345 \363\344\340\353\356\361\374 \342\373\344\345\353\350\362\374 \341\363\364\345\360 \342\350\344\345\356\347\340\365\342\340\362\340.");
        pthread_mutex_unlock(&g_cam_mtx);
        kos_request_redraw();
        return NULL;
    }
    void* bufs[2] = {NULL, NULL}; size_t blens[2] = {0, 0};
    for (unsigned i = 0; i < req.count && i < 2; i++) {
        struct v4l2_buffer vb; memset(&vb, 0, sizeof(vb)); vb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; vb.memory = V4L2_MEMORY_MMAP; vb.index = i;
        if (ioctl(fd, VIDIOC_QUERYBUF, &vb) == 0) { blens[i] = vb.length; bufs[i] = mmap(NULL, vb.length, PROT_READ|PROT_WRITE, MAP_SHARED, fd, vb.m.offset); (void)ioctl(fd, VIDIOC_QBUF, &vb); }
    }
    enum v4l2_buf_type bt = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (ioctl(fd, VIDIOC_STREAMON, &bt) == 0) {
        pthread_mutex_lock(&g_cam_mtx); g_cam_ok = 1; snprintf(g_cam_status, sizeof(g_cam_status), "\312\340\354\345\360\340 \360\340\341\356\362\340\345\362 (%dx%d).", fw, fh); kos_request_redraw(); pthread_mutex_unlock(&g_cam_mtx);
        while (!g_cam_stop) {
            if (!g_cam_visible) { usleep(150000); continue; }
            struct v4l2_buffer vb; memset(&vb, 0, sizeof(vb)); vb.type = V4L2_BUF_TYPE_VIDEO_CAPTURE; vb.memory = V4L2_MEMORY_MMAP;
            if (ioctl(fd, VIDIOC_DQBUF, &vb) == 0) {
                if (vb.index < 2 && bufs[vb.index] && bufs[vb.index] != MAP_FAILED) {
                    pthread_mutex_lock(&g_cam_mtx);
                    yuyv_to_rgb32((const uint8_t*)bufs[vb.index], g_cam_rgb, fw, fh, fstride);
                    pthread_mutex_unlock(&g_cam_mtx);
                    kos_request_redraw();
                }
                (void)ioctl(fd, VIDIOC_QBUF, &vb); usleep(60000);
            } else usleep(25000);
        }
        (void)ioctl(fd, VIDIOC_STREAMOFF, &bt);
    }
    for (int i = 0; i < 2; i++) if (bufs[i] && bufs[i] != MAP_FAILED) munmap(bufs[i], blens[i]);
    close(fd); pthread_mutex_lock(&g_cam_mtx); g_cam_ok = 0; g_cam_running = 0; kos_request_redraw(); pthread_mutex_unlock(&g_cam_mtx); return NULL;
}

static void cam_start(void) {
    pthread_mutex_lock(&g_cam_mtx);
    if (g_cam_running) { pthread_mutex_unlock(&g_cam_mtx); return; }
    g_cam_running = 1;
    g_cam_stop = 0;
    g_cam_visible = 1;
    strcpy(g_cam_status, "\307\340\357\363\361\352 \352\340\354\345\360\373...");
    pthread_mutex_unlock(&g_cam_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, cam_capture_thread, NULL) == 0) pthread_detach(th);
    else { pthread_mutex_lock(&g_cam_mtx); g_cam_running = 0; pthread_mutex_unlock(&g_cam_mtx); }
}
static void cam_stop(void)  { g_cam_stop = 1; }

/* Generic 24-bit BMP writer (used for both Webcam photos and Full-Screen Screenshots!) */
static int write_rgb32_bmp(const char* full_path, const uint32_t* rgb, int w, int h) {
    int bfd = open(full_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (bfd < 0) return 0;
    FILE* f = fdopen(bfd, "wb"); if (!f) { close(bfd); unlink(full_path); return 0; }
    uint32_t stride = ((uint32_t)w * 3u + 3u) & ~3u;
    uint32_t img_bytes = stride * (uint32_t)h, file_bytes = 54u + img_bytes;
    uint8_t hdr[54]; memset(hdr, 0, sizeof(hdr));
    hdr[0]='B'; hdr[1]='M';
    uint32_t off = 54u, ih = 40u, uw = (uint32_t)w, uh = (uint32_t)h; uint16_t pl = 1u, bpp = 24u;
    memcpy(hdr+2, &file_bytes, 4); memcpy(hdr+10, &off, 4); memcpy(hdr+14, &ih, 4);
    memcpy(hdr+18, &uw, 4); memcpy(hdr+22, &uh, 4); memcpy(hdr+26, &pl, 2); memcpy(hdr+28, &bpp, 2); memcpy(hdr+34, &img_bytes, 4);
    int ok = (fwrite(hdr, 1, 54, f) == 54);
    uint8_t* row = (uint8_t*)calloc(1, stride);
    if (!row) ok = 0;
    if (ok) {
        for (int y = h - 1; y >= 0; y--) {
            const uint32_t* sr = rgb + (size_t)y * (size_t)w;
            for (int x = 0; x < w; x++) { uint32_t c = sr[x]; row[x*3+0]=(uint8_t)(c&0xFFu); row[x*3+1]=(uint8_t)((c>>8)&0xFFu); row[x*3+2]=(uint8_t)((c>>16)&0xFFu); }
            if (fwrite(row, 1, stride, f) != stride) { ok = 0; break; }
        }
    }
    free(row);
    if (fflush(f) != 0) ok = 0;
    if (fclose(f) != 0) ok = 0;
    return ok;
}

static void cam_save_photo_bmp(void) {
    if (!g_cam_ok) { strcpy(g_cam_status, "\321\355\340\367\340\353\340 \342\352\353\376\367\350\362\345 \352\340\354\345\360\363."); play_sound_async("error"); return; }
    char fname[32], full[160];
    do {
        snprintf(fname, sizeof(fname), "Foto_%03d.bmp", g_photo_seq++);
        snprintf(full, sizeof(full), "%s/%s", KOS_DRIVE_C, fname);
    } while (access(full, F_OK) == 0 && g_photo_seq < 999);
    pthread_mutex_lock(&g_cam_mtx);
    int ok = write_rgb32_bmp(full, g_cam_rgb, CAM_W, CAM_H);
    pthread_mutex_unlock(&g_cam_mtx);
    if (ok) { g_need_fm_refresh = 1; snprintf(g_cam_status, sizeof(g_cam_status), "\324\356\362\356 \361\356\365\360\340\355\345\355\356: C:\\%s", fname); play_sound_async("ding"); }
    else { strcpy(g_cam_status, "\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 \364\356\362\356 (\344\350\361\352 \357\356\353\356\355?)."); play_sound_async("error"); }
}

/* Full-Screen Screenshot Capture (PrintScreen or Tray/Start button -> C:\Screen_001.bmp!) */
static void take_screenshot_bmp(void) {
    mkdir(KOS_DRIVE_C, 0755);
    char fname[32], full[160];
    /* Find next unused filename so screenshots never overwrite old ones after reboot */
    do {
        snprintf(fname, sizeof(fname), "Screen_%03d.bmp", g_screen_seq++);
        snprintf(full, sizeof(full), "%s/%s", KOS_DRIVE_C, fname);
    } while (access(full, F_OK) == 0 && g_screen_seq < 999);

    uint32_t* xbuf = NULL; int xw = 0, xh = 0;
    int saved = 0;
    if (g_x11_mode && !g_headless && x11_capture_root_rgb32(&xbuf, &xw, &xh)) {
        saved = write_rgb32_bmp(full, xbuf, xw, xh);
        free(xbuf);
    } else {
        saved = write_rgb32_bmp(full, g_backbuf, g_scr_w, g_scr_h);
    }
    if (saved) {
        g_need_fm_refresh = 1;
        char msg[88]; snprintf(msg, sizeof(msg), "\321\352\360\350\355\370\356\362 \361\356\365\360\340\355\270\355: C:\\%s", fname);
        show_toast(msg, 4);
        play_sound_async("ding");
    } else {
        show_toast("\316\370\350\341\352\340 \361\356\365\360\340\355\345\355\350\377 \361\352\360\350\355\370\356\362\340.", 3);
        play_sound_async("error");
    }
}

/* Live Microphone Meter + Recorder (Zero orphan processes, zero EOF spin, smart delta-redraw!) */
static _Atomic pid_t g_mic_mon_pid = -1;
static void* mic_meter_thread(void* arg) {
    (void)arg; if (g_headless) { g_mic_level = 42; return NULL; }
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0) { g_mic_monitor = 0; return NULL; }
    pid_t pid = fork();
    if (pid == 0) {
        close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
        int dn = open("/dev/null", O_RDWR | O_CLOEXEC); if (dn >= 0) { dup2(dn, 0); dup2(dn, 2); close(dn); }
        execlp("arecord", "arecord", "-q", "-f", "S16_LE", "-r", "16000", "-c", "1", "-t", "raw", (char*)NULL);
        _exit(127);
    }
    if (pid < 0) { close(pfd[0]); close(pfd[1]); g_mic_monitor = 0; return NULL; }
    close(pfd[1]);
    g_mic_mon_pid = pid;
    int16_t buf[1024];
    int last_drawn_lvl = -10;
    while (g_mic_monitor) {
        ssize_t nb = read(pfd[0], buf, sizeof(buf));
        if (nb <= 0) break; /* EOF or killed -> exit cleanly, NEVER spin! */
        size_t n = (size_t)nb / sizeof(int16_t);
        int peak = 0;
        for (size_t i = 0; i < n; i++) { int a = abs((int)buf[i]); if (a > peak) peak = a; }
        int lvl = (peak * 100) / 18000; if (lvl > 100) lvl = 100;
        g_mic_level = lvl;
        if (g_cam_visible && abs(lvl - last_drawn_lvl) >= 3) {
            last_drawn_lvl = lvl;
            kos_request_redraw();
        }
    }
    close(pfd[0]);
    if (pid > 0) { kill(pid, SIGTERM); int st = 0; waitpid(pid, &st, 0); }
    g_mic_mon_pid = -1;
    g_mic_monitor = 0;
    g_mic_level = 0;
    return NULL;
}
static void mic_monitor_start(void) {
    if (g_mic_monitor) return;
    g_mic_monitor = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, mic_meter_thread, NULL) == 0) pthread_detach(th);
    else g_mic_monitor = 0;
}
static void mic_monitor_stop(void) {
    g_mic_monitor = 0;
    pid_t p = g_mic_mon_pid;
    if (p > 0) kill(p, SIGTERM);
}
static void mic_rec_stop(void) {
    if (g_mic_rec_pid > 0) {
        kill(g_mic_rec_pid, SIGINT);
        waitpid(g_mic_rec_pid, NULL, 0);
        g_mic_rec_pid = -1;
    }
    g_mic_rec_active = 0;
}
static void mic_toggle_record(void) {
    if (g_mic_rec_active) {
        mic_rec_stop();
        g_need_fm_refresh = 1; g_need_med_refresh = 1;
        snprintf(g_mic_status, sizeof(g_mic_status), "\307\340\357\350\361\374 \361\356\365\360\340\355\345\355\340: C:\\%s", g_mic_last_wav);
        play_sound_async("ding"); if (!g_headless) mic_monitor_start(); return;
    }
    mic_monitor_stop();
    for (int mw = 0; mw < 4 && g_mic_mon_pid > 0; mw++) usleep(5000);
    char full[160];
    do {
        snprintf(g_mic_last_wav, sizeof(g_mic_last_wav), "Golos_%03d.wav", g_voice_seq++);
        snprintf(full, sizeof(full), "%s/%s", KOS_DRIVE_C, g_mic_last_wav);
    } while (access(full, F_OK) == 0 && g_voice_seq < 999);
    if (!g_headless) {
        pid_t pid = fork();
        if (pid == 0) { int dn = open("/dev/null", O_RDWR | O_CLOEXEC); if (dn>=0){dup2(dn,0);dup2(dn,1);dup2(dn,2);close(dn);} execlp("arecord","arecord","-q","-f","cd","-t","wav",full,(char*)NULL); _exit(127); }
        if (pid < 0) { strcpy(g_mic_status, "\316\370\350\341\352\340 \347\340\357\363\361\352\340 \347\340\357\350\361\350 \354\350\352\360\356\364\356\355\340."); play_sound_async("error"); return; }
        g_mic_rec_pid = pid;
    }
    g_mic_rec_active = 1; snprintf(g_mic_status, sizeof(g_mic_status), "\310\344\270\362 \347\340\357\350\361\374 \343\356\353\356\361\340 -> C:\\%s ...", g_mic_last_wav);
}
static void mic_play_last(void) {
    if (!g_mic_last_wav[0]) { strcpy(g_mic_status, "\321\355\340\367\340\353\340 \347\340\357\350\370\350\362\345 \343\356\353\356\361."); play_sound_async("error"); return; }
    char full[160]; snprintf(full, sizeof(full), "%s/%s", KOS_DRIVE_C, g_mic_last_wav);
    if (!g_headless) { char* av[] = {"aplay", "-q", full, NULL}; spawn_detached(av); }
    snprintf(g_mic_status, sizeof(g_mic_status), "\302\356\361\357\360\356\350\347\342\345\344\345\355\350\345: C:\\%s", g_mic_last_wav);
}

/* Universal Photo & Screenshot Viewer (handles ANY 24-bit BMP: 320x240 webcam OR 1366x768 screenshot!) */
static uint32_t g_imgv_buf[IMGV_W * IMGV_H];
static int      g_imgv_loaded = 0, g_imgv_orig_w = 0, g_imgv_orig_h = 0;
static char     g_imgv_name[48] = "";

static int imgv_load_bmp_path(const char* full_path, const char* display_name) {
    FILE* f = fopen(full_path, "rb"); if (!f) return 0;
    uint8_t hdr[54]; if (fread(hdr, 1, 54, f) != 54 || hdr[0]!='B' || hdr[1]!='M') { fclose(f); return 0; }
    uint32_t w = 0, h = 0, off = 54, comp = 0; uint16_t bpp = 0;
    memcpy(&off, hdr+10, 4); memcpy(&w, hdr+18, 4); memcpy(&h, hdr+22, 4); memcpy(&bpp, hdr+28, 2); memcpy(&comp, hdr+30, 4);
    if (bpp != 24 || comp != 0 || w < 2 || h < 2 || w > 4096 || h > 4096) { fclose(f); return 0; }
    uint32_t stride = (w * 3u + 3u) & ~3u;
    uint8_t* raw = (uint8_t*)malloc((size_t)stride * (size_t)h);
    if (!raw) { fclose(f); return 0; }
    fseek(f, (long)off, SEEK_SET);
    size_t got = fread(raw, 1, (size_t)stride * (size_t)h, f);
    fclose(f);
    if (got < (size_t)stride * (size_t)h) { free(raw); return 0; }

    /* Scale cleanly into IMGV_W x IMGV_H preserving aspect ratio */
    for (int i = 0; i < IMGV_W * IMGV_H; i++) g_imgv_buf[i] = 0x00181C24u;
    int dw = IMGV_W, dh = (int)((uint64_t)h * (uint64_t)IMGV_W / w);
    if (dh > IMGV_H) { dh = IMGV_H; dw = (int)((uint64_t)w * (uint64_t)IMGV_H / h); }
    int ox = (IMGV_W - dw) / 2, oy = (IMGV_H - dh) / 2;
    for (int dy = 0; dy < dh; dy++) {
        uint32_t sy = (uint32_t)h - 1u - (uint32_t)(((uint64_t)dy * h) / (uint64_t)dh);
        const uint8_t* srow = raw + (size_t)sy * (size_t)stride;
        for (int dx = 0; dx < dw; dx++) {
            uint32_t sx = (uint32_t)(((uint64_t)dx * w) / (uint64_t)dw);
            g_imgv_buf[(oy + dy) * IMGV_W + (ox + dx)] = ((uint32_t)srow[sx*3+2] << 16) | ((uint32_t)srow[sx*3+1] << 8) | srow[sx*3+0];
        }
    }
    free(raw);
    g_imgv_loaded = 1; g_imgv_orig_w = (int)w; g_imgv_orig_h = (int)h;
    utf8_to_cp1251(display_name, g_imgv_name, (int)sizeof(g_imgv_name));
    return 1;
}

static int imgv_load_any_path(const char* full_path, const char* display_name) {
    size_t l = strlen(full_path);
    if (l > 4 && strcasecmp(full_path + l - 4, ".bmp") == 0) {
        if (imgv_load_bmp_path(full_path, display_name)) return 1;
        /* Fall back to Pillow for 32-bit, 16-bit, 8-bit or RLE-compressed BMP files! */
    }
    if (g_headless) {
        for (int i = 0; i < IMGV_W * IMGV_H; i++) g_imgv_buf[i] = 0x001E4278u;
        g_imgv_loaded = 1; g_imgv_orig_w = 1280; g_imgv_orig_h = 720;
        utf8_to_cp1251(display_name, g_imgv_name, (int)sizeof(g_imgv_name));
        return 1;
    }
    const char* tmp_bmp = "/tmp/kos27_img_conv.bmp";
    unlink(tmp_bmp);
    pid_t pid = fork();
    if (pid == 0) {
        int dn = open("/dev/null", O_RDWR | O_CLOEXEC); if (dn >= 0) { dup2(dn,0); dup2(dn,1); dup2(dn,2); close(dn); }
        execlp("python3", "python3", "/usr/local/bin/kos27-img2rgb.py", full_path, tmp_bmp, (char*)NULL);
        _exit(127);
    } else if (pid > 0) {
        int st = 0; waitpid(pid, &st, 0);
        if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
            return imgv_load_bmp_path(tmp_bmp, display_name);
        }
    }
    return 0;
}
#endif
