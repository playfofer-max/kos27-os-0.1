
#ifndef KOS27_DAILY_H
#define KOS27_DAILY_H
#include <sys/statvfs.h>

/* ---------------- 1. Disk Space & System Telemetry (Task Manager) ---------------- */
typedef struct {
    uint64_t c_total_mb, c_free_mb, c_used_mb;
    int      cpu_pct;
    int      ram_used_mb, ram_total_mb;
    int      cpu_temp_c;
    unsigned long long prev_idle, prev_total;
    int      cpu_inited;
} SysStats;

static SysStats g_sys;

static void fmt_mb_ru(uint64_t mb, char* out, size_t n) {
    if (mb >= 1024ULL) {
        uint64_t gb10 = (mb * 10ULL) / 1024ULL;
        snprintf(out, n, "%llu.%llu \303\301", (unsigned long long)(gb10 / 10ULL), (unsigned long long)(gb10 % 10ULL));
    } else {
        snprintf(out, n, "%llu \314\301", (unsigned long long)mb);
    }
}

static void fmt_bytes_ru(uint64_t bytes, char* out, size_t n) {
    if (bytes >= 1024ULL * 1024ULL * 1024ULL) fmt_mb_ru(bytes / (1024ULL * 1024ULL), out, n);
    else if (bytes >= 1024ULL * 1024ULL) snprintf(out, n, "%llu \314\301", (unsigned long long)(bytes / (1024ULL * 1024ULL)));
    else if (bytes >= 1024ULL) snprintf(out, n, "%llu \312\301", (unsigned long long)(bytes / 1024ULL));
    else snprintf(out, n, "%llu \301", (unsigned long long)bytes);
}

static void sys_poll_stats(void) {
    /* Disk C: capacity via statvfs (accurately handles 500 GB / 1 TB / 2 TB+!) */
    if (g_headless) {
        g_sys.c_total_mb = 500 * 1024ULL; g_sys.c_used_mb = 3100ULL; g_sys.c_free_mb = g_sys.c_total_mb - g_sys.c_used_mb;
        g_sys.cpu_pct = 9; g_sys.ram_used_mb = 340; g_sys.ram_total_mb = 8192; g_sys.cpu_temp_c = 46;
        return;
    }
    struct statvfs st;
    if (statvfs(KOS_DRIVE_C, &st) == 0 || statvfs("/", &st) == 0) {
        uint64_t fr = (uint64_t)st.f_frsize ? (uint64_t)st.f_frsize : (uint64_t)st.f_bsize;
        g_sys.c_total_mb = ((uint64_t)st.f_blocks * fr) / (1024ULL * 1024ULL);
        g_sys.c_free_mb  = ((uint64_t)st.f_bavail * fr) / (1024ULL * 1024ULL);
        g_sys.c_used_mb  = (g_sys.c_total_mb > g_sys.c_free_mb) ? (g_sys.c_total_mb - g_sys.c_free_mb) : 0;
    }
    /* RAM from /proc/meminfo */
    FILE* fm = fopen("/proc/meminfo", "r");
    if (fm) {
        long tot_kb = 0, avail_kb = 0; char ln[128];
        while (fgets(ln, sizeof(ln), fm)) {
            if (strncmp(ln, "MemTotal:", 9) == 0) tot_kb = atol(ln + 9);
            else if (strncmp(ln, "MemAvailable:", 13) == 0) avail_kb = atol(ln + 13);
        }
        fclose(fm);
        if (tot_kb > 0) {
            g_sys.ram_total_mb = (int)(tot_kb / 1024L);
            g_sys.ram_used_mb  = (int)((tot_kb - avail_kb) / 1024L);
            if (g_sys.ram_used_mb < 0) g_sys.ram_used_mb = 0;
        }
    }
    /* CPU % from /proc/stat */
    FILE* fc = fopen("/proc/stat", "r");
    if (fc) {
        unsigned long long u=0,n=0,s=0,id=0,io=0,iq=0,sq=0,st0=0;
        if (fscanf(fc, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &u,&n,&s,&id,&io,&iq,&sq,&st0) >= 4) {
            unsigned long long idle = id + io, tot = u + n + s + idle + iq + sq + st0;
            if (g_sys.cpu_inited && tot > g_sys.prev_total) {
                unsigned long long dt = tot - g_sys.prev_total;
                unsigned long long di = (idle >= g_sys.prev_idle) ? (idle - g_sys.prev_idle) : 0;
                int pct = (int)(((dt - di) * 100ULL) / dt);
                g_sys.cpu_pct = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
            }
            g_sys.prev_idle = idle; g_sys.prev_total = tot; g_sys.cpu_inited = 1;
        }
        fclose(fc);
    }
    /* CPU Temperature (prefer x86_pkg_temp on Intel Core i5-5200U, fallback to zone0) */
    long tmc = -1;
    for (int z = 0; z < 8; z++) {
        char tp[96], ty[32];
        snprintf(tp, sizeof(tp), "/sys/class/thermal/thermal_zone%d/type", z);
        read_sysfs_str(tp, ty, sizeof(ty));
        if (strcmp(ty, "x86_pkg_temp") == 0) {
            snprintf(tp, sizeof(tp), "/sys/class/thermal/thermal_zone%d/temp", z);
            tmc = read_sysfs_long(tp, -1);
            break;
        }
    }
    if (tmc < 0) tmc = read_sysfs_long("/sys/class/thermal/thermal_zone0/temp", -1);
    if (tmc > 1000) g_sys.cpu_temp_c = (int)(tmc / 1000L);
    else if (tmc > 0) g_sys.cpu_temp_c = (int)tmc;
    else g_sys.cpu_temp_c = 0;
}

/* ---------------- 2. External USB & HDD Drives (D:, E:, F:) ---------------- */
#define EXT_MAX_DRIVES 4
typedef struct {
    char letter;      /* 'D', 'E', 'F', 'G' */
    char dev[32];     /* /dev/sdb1 */
    char mount[64];   /* /media/kos27/D */
    char label[32];
    uint64_t size_mb;
} ExtDrive;

static pthread_mutex_t g_ext_mtx = PTHREAD_MUTEX_INITIALIZER;
static ExtDrive g_ext_drives[EXT_MAX_DRIVES];
static int      g_ext_cnt = 0;
static int      g_ext_scanning = 0;

static void av_on_drives_updated(const ExtDrive* drives, int cnt);
static void* ext_drives_scan_thread(void* arg) {
    (void)arg;
    ExtDrive tmp[EXT_MAX_DRIVES];
    int cnt = 0;
    memset(tmp, 0, sizeof(tmp));
    FILE* fp = popen("/usr/local/bin/kos27-disks.sh scan 2>/dev/null", "re");
    if (fp) {
        char ln[256];
        while (fgets(ln, sizeof(ln), fp) && cnt < EXT_MAX_DRIVES) {
            size_t l = strlen(ln); while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l]=0;
            char* p1 = strchr(ln, '|'); if (!p1) continue; *p1++ = 0;
            char* p2 = strchr(p1, '|'); if (!p2) continue; *p2++ = 0;
            char* p3 = strchr(p2, '|'); if (!p3) continue; *p3++ = 0;
            char* p4 = strchr(p3, '|'); if (!p4) continue; *p4++ = 0;
            ExtDrive* d = &tmp[cnt++];
            d->letter = ln[0] ? ln[0] : (char)('D' + cnt - 1);
            snprintf(d->dev, sizeof(d->dev), "%.30s", p1);
            snprintf(d->mount, sizeof(d->mount), "%.62s", p2);
            d->size_mb = (uint64_t)strtoull(p3, NULL, 10);
            utf8_to_cp1251(p4[0] ? p4 : "\304\350\361\352", d->label, sizeof(d->label));
        }
        pclose(fp);
    }
    pthread_mutex_lock(&g_ext_mtx);
    memcpy(g_ext_drives, tmp, sizeof(tmp));
    g_ext_cnt = cnt;
    g_ext_scanning = 0;
    kos_request_redraw();
    pthread_mutex_unlock(&g_ext_mtx);
    av_on_drives_updated(tmp, cnt);
    return NULL;
}

static void ext_drives_scan(void) {
    pthread_mutex_lock(&g_ext_mtx);
    if (g_headless) {
        g_ext_cnt = 1;
        g_ext_drives[0].letter = 'D';
        strcpy(g_ext_drives[0].dev, "/dev/sdb1");
        strcpy(g_ext_drives[0].mount, KOS_DRIVE_C);
        strcpy(g_ext_drives[0].label, "USB_500GB");
        g_ext_drives[0].size_mb = 500 * 1024ULL;
        pthread_mutex_unlock(&g_ext_mtx);
        return;
    }
    if (g_ext_scanning) { pthread_mutex_unlock(&g_ext_mtx); return; }
    g_ext_scanning = 1;
    pthread_mutex_unlock(&g_ext_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, ext_drives_scan_thread, NULL) == 0) pthread_detach(th);
    else { pthread_mutex_lock(&g_ext_mtx); g_ext_scanning = 0; pthread_mutex_unlock(&g_ext_mtx); }
}

typedef struct { char mount[64]; char letter; } EjectArgs;
static void* ext_eject_thread(void* varg) {
    EjectArgs* a = (EjectArgs*)varg;
    int ok = 0;
    char out[160] = "";
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
            int dn = open("/dev/null", O_RDWR | O_CLOEXEC); if (dn >= 0) { dup2(dn,0); dup2(dn,2); close(dn); }
            execl("/usr/local/bin/kos27-disks.sh", "kos27-disks.sh", "eject", a->mount, (char*)NULL);
            _exit(127);
        } else if (pid > 0) {
            close(pfd[1]);
            ssize_t nr = read(pfd[0], out, sizeof(out) - 1);
            if (nr > 0) out[nr] = 0;
            close(pfd[0]);
            int st = 0;
            if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
        } else { close(pfd[0]); close(pfd[1]); }
    }
    char lt = a->letter;
    free(a);
    size_t ol = strlen(out); while (ol > 0 && (out[ol-1]=='\n'||out[ol-1]=='\r')) out[--ol] = 0;
    char msg[96];
    if (ok) {
        snprintf(msg, sizeof(msg), "\304\350\361\352 %c: \341\345\347\356\357\340\361\355\356 \350\347\342\353\345\367\270\355 - \354\356\346\355\356 \342\373\355\350\354\340\362\374 USB.", lt);
        show_toast(msg, 4);
        play_sound_async("ding");
    } else {
        const char* err = (strncmp(out, "ERR|", 4) == 0) ? (out + 4) : "";
        if (err[0]) utf8_to_cp1251(err, msg, (int)sizeof(msg));
        else snprintf(msg, sizeof(msg), "\304\350\361\352 %c: \347\340\355\377\362! \307\340\352\360\356\351\362\345 \364\340\351\353\373 \355\340 \364\353\345\370\352\345.", lt);
        show_toast(msg, 4);
        play_sound_async("error");
    }
    ext_drives_scan();
    return NULL;
}

static void ext_drive_eject(int idx) {
    pthread_mutex_lock(&g_ext_mtx);
    if (idx < 0 || idx >= g_ext_cnt) { pthread_mutex_unlock(&g_ext_mtx); return; }
    if (g_headless) {
        char lt = g_ext_drives[idx].letter;
        pthread_mutex_unlock(&g_ext_mtx);
        char msg[80]; snprintf(msg, sizeof(msg), "\304\350\361\352 %c: \341\345\347\356\357\340\361\355\356 \350\347\342\353\345\367\270\355.", lt);
        show_toast(msg, 3); play_sound_async("ding");
        return;
    }
    EjectArgs* a = (EjectArgs*)calloc(1, sizeof(EjectArgs));
    if (!a) { pthread_mutex_unlock(&g_ext_mtx); return; }
    snprintf(a->mount, sizeof(a->mount), "%.62s", g_ext_drives[idx].mount);
    a->letter = g_ext_drives[idx].letter;
    pthread_mutex_unlock(&g_ext_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, ext_eject_thread, a) == 0) pthread_detach(th);
    else free(a);
}

/* ---------------- 3. Real Trash (\312\356\360\347\350\355\340) ---------------- */
#define TRASH_MAX 32
static char g_trash_items[TRASH_MAX][128];
static char g_trash_disp[TRASH_MAX][64];
static int  g_trash_cnt = 0, g_trash_sel = 0;
static char g_trash_status[80] = "\302\373\341\345\360\350\362\345 \364\340\351\353 \344\353\377 \342\356\361\361\362\340\355\356\342\353\345\355\350\377 \350\353\350 \356\367\350\361\362\352\350 \352\356\360\347\350\355\373.";

static void trash_refresh(void) {
    g_trash_cnt = 0;
    DIR* d = opendir(KOS_TRASH_DIR); if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) != NULL && g_trash_cnt < TRASH_MAX) {
        if (e->d_name[0] == '.') continue;
        snprintf(g_trash_items[g_trash_cnt], 128, "%.126s", e->d_name);
        utf8_to_cp1251(e->d_name, g_trash_disp[g_trash_cnt], 64);
        g_trash_cnt++;
    }
    closedir(d);
    if (g_trash_sel >= g_trash_cnt) g_trash_sel = g_trash_cnt > 0 ? (g_trash_cnt - 1) : 0;
}

/* Shared safe exclusive file copy (64 KiB buffer, O_EXCL prevents clobber, ALWAYS closes both FILE* + fsync!)
 * Returns: 1 = OK, -1 = destination already exists (EEXIST, untouched), 0 = I/O error (partial copy removed). */
static int kos27_copy_file_excl(const char* src_path, const char* dst_path) {
    int ifd = open(src_path, O_RDONLY | O_CLOEXEC);
    if (ifd < 0) return 0;
    FILE* fi = fdopen(ifd, "rb");
    if (!fi) { close(ifd); return 0; }

    int ofd = open(dst_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (ofd < 0) {
        int err = errno;
        fclose(fi);
        return (err == EEXIST) ? -1 : 0;
    }
    FILE* fo = fdopen(ofd, "wb");
    if (!fo) {
        close(ofd);
        unlink(dst_path);
        fclose(fi);
        return 0;
    }

    char* buf = (char*)malloc(65536);
    int ok = (buf != NULL);
    size_t n;
    while (ok && (n = fread(buf, 1, 65536, fi)) > 0) {
        if (fwrite(buf, 1, n, fo) != n) { ok = 0; break; }
    }
    free(buf);
    if (ferror(fi)) ok = 0;

    int fl_rc = fflush(fo);
    int sy_rc = (fl_rc == 0) ? fsync(fileno(fo)) : -1;
    int cl_o  = fclose(fo);
    int cl_i  = fclose(fi);
    if (fl_rc != 0 || sy_rc != 0 || cl_o != 0 || cl_i != 0) ok = 0;

    if (!ok) {
        unlink(dst_path);
        return 0;
    }
    return 1;
}

static int trash_move_file(const char* src_path, const char* base_name) {
    mkdir(KOS_TRASH_DIR, 0755);
    char dst[320];
    int renamed = 0;
    int need_xdev = 0;

    /* Try atomic RENAME_NOREPLACE with unique suffix so existing trash files are NEVER overwritten! */
    for (int attempt = 0; attempt < 100; attempt++) {
        if (attempt == 0) snprintf(dst, sizeof(dst), "%s/%.126s", KOS_TRASH_DIR, base_name);
        else              snprintf(dst, sizeof(dst), "%s/%d_%.118s", KOS_TRASH_DIR, attempt, base_name);
        if (renameat2(AT_FDCWD, src_path, AT_FDCWD, dst, RENAME_NOREPLACE) == 0) {
            renamed = 1;
            break;
        }
        if (errno == EEXIST) continue;
        if (errno == EXDEV) { need_xdev = 1; break; }
        return 0;
    }
    if (renamed) { trash_refresh(); return 1; }
    if (!need_xdev) return 0;

    /* Cross-filesystem move (ONLY on EXDEV, e.g. from D: USB stick -> exclusive copy + fsync + checked unlink!) */
    int copied = 0;
    for (int attempt = 0; attempt < 100; attempt++) {
        if (attempt == 0) snprintf(dst, sizeof(dst), "%s/%.126s", KOS_TRASH_DIR, base_name);
        else              snprintf(dst, sizeof(dst), "%s/%d_%.118s", KOS_TRASH_DIR, attempt, base_name);
        int rc = kos27_copy_file_excl(src_path, dst);
        if (rc == 1) { copied = 1; break; }
        if (rc == -1) continue; /* EEXIST -> try next unique name */
        return 0;
    }
    if (!copied) return 0;
    if (unlink(src_path) != 0) {
        /* Could not delete original -> remove duplicate copy in trash and report failure! */
        unlink(dst);
        return 0;
    }
    trash_refresh();
    return 1;
}

static void trash_restore_sel(void) {
    if (g_trash_cnt <= 0 || g_trash_sel >= g_trash_cnt) return;
    char src[320], dst[320];
    snprintf(src, sizeof(src), "%s/%s", KOS_TRASH_DIR, g_trash_items[g_trash_sel]);
    int ok = 0;
    for (int attempt = 0; attempt < 100; attempt++) {
        if (attempt == 0) snprintf(dst, sizeof(dst), "%s/%.126s", KOS_DRIVE_C, g_trash_items[g_trash_sel]);
        else              snprintf(dst, sizeof(dst), "%s/Restored_%d_%.106s", KOS_DRIVE_C, attempt, g_trash_items[g_trash_sel]);
        if (renameat2(AT_FDCWD, src, AT_FDCWD, dst, RENAME_NOREPLACE) == 0) {
            ok = 1;
            break;
        }
        if (errno == EEXIST) continue;
        if (errno == EXDEV) {
            int cr = kos27_copy_file_excl(src, dst);
            if (cr == -1) continue;
            if (cr == 1) {
                if (unlink(src) == 0) ok = 1;
                else unlink(dst);
            }
            break;
        }
        break;
    }
    if (ok) {
        const char* rbase = strrchr(dst, '/'); rbase = rbase ? (rbase + 1) : dst;
        char rcp[56]; utf8_to_cp1251(rbase, rcp, sizeof(rcp)); snprintf(g_trash_status, sizeof(g_trash_status), "\302\356\361\361\362\340\355\356\342\353\345\355\356 \342 C:\\%.40s", rcp);
        trash_refresh(); play_sound_async("ding");
    } else {
        strcpy(g_trash_status, "\316\370\350\341\352\340 \342\356\361\361\362\340\355\356\342\353\345\355\350\377 \364\340\351\353\340 (\350\354\377 \347\340\355\377\362\356 \350\353\350 \355\345\362 \357\360\340\342).");
        play_sound_async("error");
    }
}

static void trash_delete_sel(void) {
    if (g_trash_cnt <= 0 || g_trash_sel >= g_trash_cnt) return;
    char src[256]; snprintf(src, sizeof(src), "%s/%s", KOS_TRASH_DIR, g_trash_items[g_trash_sel]);
    unlink(src); strcpy(g_trash_status, "\324\340\351\353 \363\344\340\353\270\355 \341\345\347\342\356\347\342\360\340\362\355\356."); trash_refresh(); play_sound_async("click");
}

static void trash_empty_all(void) {
    for (int i = 0; i < g_trash_cnt; i++) {
        char src[256]; snprintf(src, sizeof(src), "%s/%.126s", KOS_TRASH_DIR, g_trash_items[i]);
        unlink(src);
    }
    trash_refresh(); strcpy(g_trash_status, "\312\356\360\347\350\355\340 \357\356\353\355\356\361\362\374\376 \356\367\350\371\345\355\340."); play_sound_async("ding");
}

/* ---------------- 4. Media Player (MP3 / WAV / OGG / FLAC / MP4 / MKV via mpv) ---------------- */
#define MED_MAX 24
typedef struct { char name[52], full[256]; int is_video; } MediaTrack;
static MediaTrack g_med_list[MED_MAX];
static int   g_med_cnt = 0, g_med_sel = 0, g_med_scroll = 0, g_med_playing = 0;
static _Atomic pid_t g_med_pid = -1;
static char  g_med_status[88] = "\302\373\341\345\360\350\362\345 \354\363\347\373\352\363 (.mp3/.wav) \350\353\350 \342\350\344\345\356 (.mp4/.mkv) \350 \355\340\346\354\350\362\345 \253\310\343\360\340\362\374\273.";

static int is_audio_ext(const char* fn) {
    size_t l = strlen(fn); if (l < 5) return 0;
    const char* e = fn + l - 4;
    if (strcasecmp(e,".mp3")==0 || strcasecmp(e,".wav")==0 || strcasecmp(e,".ogg")==0 ||
        strcasecmp(e,".m4a")==0 || strcasecmp(e,".aac")==0 || strcasecmp(e,".wma")==0) return 1;
    if (l >= 6 && (strcasecmp(fn + l - 5, ".flac") == 0 || strcasecmp(fn + l - 5, ".opus") == 0)) return 1;
    return 0;
}
static int is_video_ext(const char* fn) {
    size_t l = strlen(fn); if (l < 4) return 0;
    if (l < 5) return 0;
    const char* e = fn + l - 4;
    return (strcasecmp(e,".mp4")==0 || strcasecmp(e,".mkv")==0 || strcasecmp(e,".avi")==0 ||
            strcasecmp(e,".mov")==0 || strcasecmp(e,".wmv")==0 || strcasecmp(e,".flv")==0 ||
            strcasecmp(e,".m4v")==0 || strcasecmp(e,".3gp")==0 ||
            (l>=6 && strcasecmp(fn+l-5,".webm")==0));
}

static void media_scan_dir(const char* dir) {
    DIR* d = opendir(dir); if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) != NULL && g_med_cnt < MED_MAX) {
        if (e->d_name[0] == '.') continue;
        int av = is_audio_ext(e->d_name), vv = is_video_ext(e->d_name);
        if (!av && !vv) continue;
        MediaTrack* t = &g_med_list[g_med_cnt++];
        utf8_to_cp1251(e->d_name, t->name, (int)sizeof(t->name));
        snprintf(t->full, sizeof(t->full), "%.120s/%.130s", dir, e->d_name);
        t->is_video = vv ? 1 : 0;
    }
    closedir(d);
}

static void media_refresh(void) {
    g_med_cnt = 0;
    media_scan_dir(KOS_DRIVE_C);
    char dl[180]; snprintf(dl, sizeof(dl), "%s/Zagruzki", KOS_DRIVE_C);
    media_scan_dir(dl);
    pthread_mutex_lock(&g_ext_mtx);
    for (int i = 0; i < g_ext_cnt && g_med_cnt < MED_MAX; i++) media_scan_dir(g_ext_drives[i].mount);
    pthread_mutex_unlock(&g_ext_mtx);
    /* Also include built-in demo studio sounds so player is immediately testable! */
    if (g_med_cnt == 0) {
        snprintf(g_med_list[0].name, 52, "\314\363\347\373\352\340 \363\361\362\340\355\356\342\352\350 (setup_music.m4a)");
        snprintf(g_med_list[0].full, 200, "%s/setup_music.m4a", KOS_SOUNDS_DIR);
        g_med_list[0].is_video = 0;
        snprintf(g_med_list[1].name, 52, "\317\360\350\342\345\362\361\362\342\350\345 KOS27 (startup.wav)");
        snprintf(g_med_list[1].full, 200, "%s/startup.wav", KOS_SOUNDS_DIR);
        g_med_list[1].is_video = 0;
        snprintf(g_med_list[2].name, 52, "\307\340\342\345\360\370\345\355\350\345 KOS27 (shutdown.wav)");
        snprintf(g_med_list[2].full, 200, "%s/shutdown.wav", KOS_SOUNDS_DIR);
        g_med_list[2].is_video = 0;
        g_med_cnt = 3;
    }
    if (g_med_sel >= g_med_cnt) g_med_sel = 0;
}

static void media_stop(void) {
    if (g_med_pid > 0) {
        pid_t p = g_med_pid;
        g_med_pid = -1;
        kill(p, SIGTERM);
        int st = 0;
        for (int k = 0; k < 12; k++) {
            if (waitpid(p, &st, WNOHANG) != 0) { p = -1; break; }
            usleep(10000);
        }
        if (p > 0) { kill(p, SIGKILL); waitpid(p, &st, 0); }
    }
    g_med_playing = 0;
    strcpy(g_med_status, "\302\356\361\357\360\356\350\347\342\345\344\345\355\350\345 \356\361\362\340\355\356\342\353\345\355\356.");
}

static void launch_fullscreen_video(const char* full_path);

static void media_spawn_audio_player(const char* full_path) {
    if (g_headless || !full_path || !full_path[0]) return;
    size_t l = strlen(full_path);
    int is_wav = (l > 4 && strcasecmp(full_path + l - 4, ".wav") == 0);

    char backend[16] = "pulse", card[16] = "0";
    read_sysfs_str("/tmp/kos27_audio_backend", backend, sizeof(backend));
    audio_get_card(card, sizeof(card));
    int use_alsa = (strcmp(backend, "alsa") == 0);
    char alsa_dev[64];
    snprintf(alsa_dev, sizeof(alsa_dev), "--audio-device=alsa/plughw:%s,0", card);

    pid_t pid = fork();
    if (pid == 0) {
        int dn = open("/dev/null", O_RDWR | O_CLOEXEC);
        int lf = open("/var/log/kos27-media.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); close(dn); }
        if (lf >= 0) { dup2(lf, 2); close(lf); }
        if (use_alsa) {
            if (is_wav) execlp("env", "env", "-u", "PULSE_SERVER", "aplay", "-q", full_path, (char*)NULL);
            execlp("env", "env", "-u", "PULSE_SERVER", "mpv", "--no-video", "--no-terminal",
                   "--cache=yes", "--audio-buffer=0.5", "--ao=alsa", alsa_dev, "--volume=95", full_path, (char*)NULL);
        } else {
            if (is_wav) execlp("aplay", "aplay", "-q", full_path, (char*)NULL);
            execlp("mpv", "mpv", "--no-video", "--no-terminal",
                   "--cache=yes", "--audio-buffer=0.5", "--ao=pulse,alsa", "--volume=95", full_path, (char*)NULL);
        }
        execlp("aplay", "aplay", "-q", full_path, (char*)NULL);
        _exit(127);
    } else if (pid > 0) {
        g_med_pid = pid;
    }
}

static void media_play_selected(void) {
    if (g_med_cnt <= 0 || g_med_sel >= g_med_cnt) return;
    media_stop();
    MediaTrack* t = &g_med_list[g_med_sel];
    if (t->is_video) {
        launch_fullscreen_video(t->full);
        snprintf(g_med_status, sizeof(g_med_status), "\302\350\344\345\356 \357\360\356\361\354\356\362\360\345\355\356: %.42s", t->name);
        return;
    }
    media_spawn_audio_player(t->full);
    g_med_playing = 1;
    snprintf(g_med_status, sizeof(g_med_status), "\310\343\360\340\345\362: %.56s", t->name);
}

static void media_play_direct(const char* full_path, const char* display_name) {
    if (!full_path || !full_path[0]) return;
    media_stop();
    media_spawn_audio_player(full_path);
    g_med_playing = 1;
    char nm_cp[64]; utf8_to_cp1251(display_name ? display_name : full_path, nm_cp, (int)sizeof(nm_cp));
    snprintf(g_med_status, sizeof(g_med_status), "\310\343\360\340\345\362: %.56s", nm_cp);
}

/* ---------------- 5. Internal HDD/SSD Installer (Supports 500 GB / 1 TB / 2 TB Disks!) ---------------- */
#define INST_MAX_DISKS 6
typedef struct { char dev[32], model[44]; uint64_t size_mb; } PhysDisk;
static pthread_mutex_t g_inst_mtx = PTHREAD_MUTEX_INITIALIZER;
static PhysDisk g_inst_disks[INST_MAX_DISKS];
static int  g_inst_cnt = 0, g_inst_sel = 0, g_inst_confirm = 0, g_inst_busy = 0, g_inst_done = 0;
static char g_inst_status[96] = "\302\373\341\345\360\350\362\345 \342\355\363\362\360\345\355\355\350\351 \346\270\361\362\352\350\351 \344\350\361\352 (\355\340\357\360\350\354\345\360 500 \303\301) \344\353\377 \363\361\362\340\355\356\342\352\350 KOS27.";

static int g_inst_scanning = 0;

static void* inst_scan_thread(void* arg) {
    (void)arg;
    PhysDisk tmp[INST_MAX_DISKS];
    int cnt = 0;
    memset(tmp, 0, sizeof(tmp));
    FILE* fp = popen("/usr/local/bin/kos27-install-disk.sh list 2>/dev/null", "re");
    if (fp) {
        char ln[256];
        while (fgets(ln, sizeof(ln), fp) && cnt < INST_MAX_DISKS) {
            size_t l = strlen(ln); while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l]=0;
            char* p1 = strchr(ln, '|'); if (!p1) continue; *p1++ = 0;
            char* p2 = strchr(p1, '|'); if (!p2) continue; *p2++ = 0;
            PhysDisk* d = &tmp[cnt++];
            snprintf(d->dev, sizeof(d->dev), "%.30s", ln);
            d->size_mb = (uint64_t)strtoull(p1, NULL, 10);
            utf8_to_cp1251(p2[0] ? p2 : "\306\270\361\362\352\350\351 \344\350\361\352", d->model, sizeof(d->model));
        }
        pclose(fp);
    }
    pthread_mutex_lock(&g_inst_mtx);
    memcpy(g_inst_disks, tmp, sizeof(tmp));
    g_inst_cnt = cnt; g_inst_sel = 0; g_inst_confirm = 0; g_inst_done = 0; g_inst_scanning = 0;
    if (g_inst_cnt == 0) strcpy(g_inst_status, "\304\360\363\343\350\345 \346\270\361\362\352\350\345 \344\350\361\352\350 \355\345 \355\340\351\344\345\355\373 (\361\350\361\362\345\354\340 \363\346\345 \355\340 \345\344\350\355\361\362\342\345\355\355\356\354 \344\350\361\352\345).");
    else strcpy(g_inst_status, "\302\373\341\345\360\350\362\345 \344\350\361\352 (\344\356 500 \303\301 / 2 \322\301) - \342\361\345 \344\340\355\355\373\345 \355\340 \342\373\341\360\340\355\355\356\354 \344\350\361\352\345 \341\363\344\363\362 \363\344\340\353\345\355\373!");
    kos_request_redraw();
    pthread_mutex_unlock(&g_inst_mtx);
    return NULL;
}

static void inst_scan_disks(void) {
    pthread_mutex_lock(&g_inst_mtx);
    if (g_headless) {
        g_inst_cnt = 1; g_inst_sel = 0; g_inst_confirm = 0; g_inst_done = 0;
        strcpy(g_inst_disks[0].dev, "/dev/sda");
        strcpy(g_inst_disks[0].model, "WDC WD5000LPVX (SATA HDD)");
        g_inst_disks[0].size_mb = 500 * 1024ULL;
        pthread_mutex_unlock(&g_inst_mtx);
        return;
    }
    if (g_inst_scanning || g_inst_busy) { pthread_mutex_unlock(&g_inst_mtx); return; }
    g_inst_scanning = 1;
    strcpy(g_inst_status, "\317\356\350\361\352 \342\355\363\362\360\345\355\355\350\365 \344\350\361\352\356\342...");
    pthread_mutex_unlock(&g_inst_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, inst_scan_thread, NULL) == 0) pthread_detach(th);
    else { pthread_mutex_lock(&g_inst_mtx); g_inst_scanning = 0; pthread_mutex_unlock(&g_inst_mtx); }
}

static void* inst_run_thread(void* varg) {
    char* dev = (char*)varg;
    int ok = 0; char out[160] = "OK";
    if (!g_headless) {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); dup2(pfd[1], 2); close(pfd[1]);
                execl("/usr/local/bin/kos27-install-disk.sh", "kos27-install-disk.sh", "install", dev, (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                out[0] = 0;
                if (fp) {
                    char ln[160];
                    while (fgets(ln, sizeof(ln), fp)) {
                        size_t l = strlen(ln);
                        while (l > 0 && (ln[l-1] == '\n' || ln[l-1] == '\r')) ln[--l] = 0;
                        if (l > 0) snprintf(out, sizeof(out), "%.156s", ln);
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0;
                if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0 && strncmp(out, "OK", 2) == 0) ok = 1;
            } else {
                close(pfd[0]); close(pfd[1]);
            }
        }
    } else { usleep(40000); ok = 1; }
    free(dev);
    pthread_mutex_lock(&g_inst_mtx);
    g_inst_busy = 0; g_inst_confirm = 0;
    if (ok) {
        g_inst_done = 1;
        strcpy(g_inst_status, "\303\316\322\316\302\316! KOS27 \363\361\362\340\355\356\342\353\345\355\340 \355\340 \342\345\361\374 \344\350\361\352. \302\373\362\340\371\350\362\345 \364\353\345\370\352\363 \350 \357\345\360\345\347\340\343\360\363\347\350\362\345 \317\312!");
        play_sound_async("notify");
    } else {
        char cp[160]; utf8_to_cp1251(out, cp, sizeof(cp));
        snprintf(g_inst_status, sizeof(g_inst_status), "\316\370\350\341\352\340 \363\361\362\340\355\356\342\352\350: %.72s", cp[0] ? cp : "\361\341\356\351 \347\340\357\350\361\350");
        play_sound_async("error");
    }
    kos_request_redraw();
    pthread_mutex_unlock(&g_inst_mtx);
    return NULL;
}

static void inst_start_install(void) {
    pthread_mutex_lock(&g_inst_mtx);
    if (g_inst_busy || g_inst_cnt <= 0 || g_inst_sel >= g_inst_cnt) { pthread_mutex_unlock(&g_inst_mtx); return; }
    if (!g_inst_confirm) {
        g_inst_confirm = 1;
        snprintf(g_inst_status, sizeof(g_inst_status), "\302\315\310\314\300\315\310\305! \315\340\346\354\350\362\345 \345\371\270 \360\340\347, \367\362\356\341\373 \361\362\345\360\345\362\374 %s \350 \363\361\362\340\355\356\342\350\362\374 KOS27!", g_inst_disks[g_inst_sel].dev);
        pthread_mutex_unlock(&g_inst_mtx);
        play_sound_async("error"); kos_request_redraw(); return;
    }
    g_inst_busy = 1;
    strcpy(g_inst_status, "\310\344\270\362 \363\361\362\340\355\356\342\352\340 KOS27 \355\340 \342\345\361\374 \344\350\361\352 (2-4 \354\350\355)... \315\345 \342\373\352\353\376\367\340\351\362\345 \355\356\363\362\341\363\352!");
    char* dev = strdup(g_inst_disks[g_inst_sel].dev);
    if (!dev) { g_inst_busy = 0; pthread_mutex_unlock(&g_inst_mtx); return; }
    pthread_mutex_unlock(&g_inst_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, inst_run_thread, dev) == 0) pthread_detach(th);
    else { free(dev); pthread_mutex_lock(&g_inst_mtx); g_inst_busy = 0; pthread_mutex_unlock(&g_inst_mtx); }
}

#endif
