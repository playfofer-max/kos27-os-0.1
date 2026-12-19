#ifndef KOS27_SETUP98_H
#define KOS27_SETUP98_H

#define SETUP98_DURATION_SEC 180

/* Extended Setup State (saved to config.ini) */
static char g_setup_org[36]     = "\312\356\353\353\345\344\346 \310\322";
static char g_setup_pcname[24]  = "KOS27-PROBOOK";
static int  g_setup_eula_ok     = 0; /* 0 = not accepted (blocks Next!), 1 = accepted */
static int  g_setup_field       = 0; /* Step 3 active input: 0=user, 1=org, 2=pcname */
static int  g_setup_type        = 0; /* 0=Обычная, 1=Портативная, 2=Компактная, 3=Игровая 3D */
static int  g_setup_region      = 0; /* 0=Россия, 1=Беларусь, 2=Казахстан, 3=Другой */
static int  g_setup_tz          = 1; /* 0=UTC+2, 1=UTC+3, 2=UTC+4, 3=UTC+5, 4=UTC+7, 5=UTC+10 */
static int  g_setup_comp[5]     = { 1, 1, 1, 0, 1 }; /* Games, 3D, Sounds, NightLight, BSOD */
static char g_setup_err[80]     = "";
static struct timespec g_setup_start_ts;
static int  g_setup_started     = 0;
static int  g_setup_elapsed_ms  = 0;
static int  g_setup_saved_once  = 0;

/* Step 8: Real Hard Disk Selection, Formatting & Installation during Setup! */
static pthread_mutex_t g_s98_disk_mtx = PTHREAD_MUTEX_INITIALIZER;
static int  g_s98_target_idx   = 0; /* 0 = USB Live mode, 1..N = g_inst_disks[idx-1] */
static int  g_s98_fmt_confirm  = 0; /* Checkbox: confirm formatting target HDD */
static int  g_s98_formatted    = 0; /* 1 if user already formatted selected HDD */
static int  g_s98_fmt_busy     = 0;
static int  g_s98_hdd_active   = 0; /* 1 if real HDD install thread is running during Step 9 */
static int  g_s98_hdd_done     = 0; /* 1 = succeeded, -1 = failed */
static int  g_s98_hdd_installed= 0; /* 1 if installed to real HDD */
static char g_s98_hdd_dev[40]  = "";
static char g_s98_disk_msg[128]= "\302\373\341\345\360\350\362\345 \344\350\361\352 \344\353\377 \363\361\362\340\355\356\342\352\350 KOS27 (\350\353\350 \356\361\362\340\342\374\362\345 USB-\360\345\346\350\354).";
static char g_s98_hdd_prog[128]= "";

static void* setup98_format_thread(void* varg) {
    char* dev = (char*)varg;
    int ok = 0;
    char last_msg[128] = "";
    if (g_headless) {
        usleep(60000);
        ok = 1;
        snprintf(last_msg, sizeof(last_msg), "OK|\304\350\361\352 %s \356\362\364\356\360\354\340\362\350\360\356\342\340\355 (FAT32 + EXT4)!", dev);
    } else {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); dup2(pfd[1], 2); close(pfd[1]);
                execl("/usr/local/bin/kos27-install-disk.sh", "kos27-install-disk.sh", "format", dev, (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) {
                    char ln[256];
                    while (fgets(ln, sizeof(ln), fp)) {
                        size_t l = strlen(ln); while (l>0&&(ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l]=0;
                        if (strncmp(ln, "PROG|", 5) == 0) {
                            char* p2 = strchr(ln + 5, '|');
                            if (p2) {
                                pthread_mutex_lock(&g_s98_disk_mtx);
                                utf8_to_cp1251(p2 + 1, g_s98_disk_msg, (int)sizeof(g_s98_disk_msg));
                                pthread_mutex_unlock(&g_s98_disk_mtx);
                                kos_request_redraw();
                            }
                        } else if (l > 0) {
                            snprintf(last_msg, sizeof(last_msg), "%.120s", ln);
                        }
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0;
                if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
            } else { close(pfd[0]); close(pfd[1]); }
        }
    }
    char msg_cp[128]; utf8_to_cp1251(last_msg, msg_cp, (int)sizeof(msg_cp));
    pthread_mutex_lock(&g_s98_disk_mtx);
    g_s98_fmt_busy = 0;
    if (ok) {
        g_s98_formatted = 1;
        snprintf(g_s98_disk_msg, sizeof(g_s98_disk_msg), "\303\356\362\356\342\356! \304\350\361\352 %s \356\362\364\356\360\354\340\362\350\360\356\342\340\355 (FAT32 + EXT4).", dev);
        play_sound_async("notify");
    } else {
        g_s98_formatted = 0;
        const char* err = (strncmp(msg_cp, "ERR|", 4) == 0) ? (msg_cp + 4) : (msg_cp[0] ? msg_cp : "\316\370\350\341\352\340 \364\356\360\354\340\362\350\360\356\342\340\355\350\377 \344\350\361\352\340!");
        snprintf(g_s98_disk_msg, sizeof(g_s98_disk_msg), "\316\370\350\341\352\340: %.100s", err);
        play_sound_async("error");
    }
    pthread_mutex_unlock(&g_s98_disk_mtx);
    free(dev);
    kos_request_redraw();
    return NULL;
}

static void setup98_start_format(void) {
    pthread_mutex_lock(&g_s98_disk_mtx);
    if (g_s98_fmt_busy || g_s98_target_idx <= 0) { pthread_mutex_unlock(&g_s98_disk_mtx); return; }
    if (!g_s98_fmt_confirm) {
        strcpy(g_s98_disk_msg, "\317\356\361\362\340\342\374\362\345 \343\340\353\356\367\352\363 \357\356\344\362\342\345\360\346\344\345\355\350\377 \364\356\360\354\340\362\350\360\356\342\340\355\350\377!");
        pthread_mutex_unlock(&g_s98_disk_mtx);
        play_sound_async("error");
        return;
    }
    pthread_mutex_lock(&g_inst_mtx);
    int di = g_s98_target_idx - 1;
    char dev_buf[40] = "";
    if (di >= 0 && di < g_inst_cnt) snprintf(dev_buf, sizeof(dev_buf), "%.36s", g_inst_disks[di].dev);
    pthread_mutex_unlock(&g_inst_mtx);
    if (!dev_buf[0]) { pthread_mutex_unlock(&g_s98_disk_mtx); return; }
    char* copy = strdup(dev_buf);
    if (!copy) { pthread_mutex_unlock(&g_s98_disk_mtx); return; }
    g_s98_fmt_busy = 1;
    g_s98_formatted = 0;
    snprintf(g_s98_disk_msg, sizeof(g_s98_disk_msg), "\324\356\360\354\340\362\350\360\356\342\340\355\350\345 \344\350\361\352\340 %s (FAT32 + EXT4)...", dev_buf);
    pthread_mutex_unlock(&g_s98_disk_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, setup98_format_thread, copy) == 0) pthread_detach(th);
    else { free(copy); pthread_mutex_lock(&g_s98_disk_mtx); g_s98_fmt_busy = 0; pthread_mutex_unlock(&g_s98_disk_mtx); }
    kos_request_redraw();
}

typedef struct { char dev[40]; int skip_fmt; } SetupHddArgs;

static void* setup98_hdd_install_thread(void* varg) {
    SetupHddArgs* a = (SetupHddArgs*)varg;
    int ok = 0;
    char last_msg[128] = "";
    if (g_headless) {
        usleep(50000);
        ok = 1;
        snprintf(last_msg, sizeof(last_msg), "OK|KOS27 \363\361\362\340\355\356\342\353\345\355\340 \355\340 %s!", a->dev);
    } else {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); dup2(pfd[1], 2); close(pfd[1]);
                execl("/usr/local/bin/kos27-install-disk.sh", "kos27-install-disk.sh", "install",
                      a->dev, a->skip_fmt ? "1" : "0", (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) {
                    char ln[256];
                    while (fgets(ln, sizeof(ln), fp)) {
                        size_t l = strlen(ln); while (l>0&&(ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l]=0;
                        if (strncmp(ln, "PROG|", 5) == 0) {
                            char* p2 = strchr(ln + 5, '|');
                            if (p2) {
                                pthread_mutex_lock(&g_s98_disk_mtx);
                                utf8_to_cp1251(p2 + 1, g_s98_hdd_prog, (int)sizeof(g_s98_hdd_prog));
                                pthread_mutex_unlock(&g_s98_disk_mtx);
                                kos_request_redraw();
                            }
                        } else if (l > 0) {
                            snprintf(last_msg, sizeof(last_msg), "%.120s", ln);
                        }
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0;
                if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
            } else { close(pfd[0]); close(pfd[1]); }
        }
    }
    char msg_cp[128]; utf8_to_cp1251(last_msg, msg_cp, (int)sizeof(msg_cp));
    pthread_mutex_lock(&g_s98_disk_mtx);
    g_s98_hdd_active = 0;
    if (ok) {
        g_s98_hdd_done = 1;
        g_s98_hdd_installed = 1;
        snprintf(g_s98_hdd_prog, sizeof(g_s98_hdd_prog), "\316\321 KOS27 \350 \347\340\343\360\363\347\367\350\352 GRUB \347\340\357\350\361\340\355\373 \355\340 %s!", a->dev);
    } else {
        g_s98_hdd_done = -1;
        g_s98_hdd_installed = 0;
        const char* err = (strncmp(msg_cp, "ERR|", 4) == 0) ? (msg_cp + 4) : (msg_cp[0] ? msg_cp : "\316\370\350\341\352\340 \347\340\357\350\361\350 \355\340 \344\350\361\352");
        snprintf(g_s98_hdd_prog, sizeof(g_s98_hdd_prog), "\316\370\350\341\352\340 \344\350\361\352\340: %.90s", err);
    }
    pthread_mutex_unlock(&g_s98_disk_mtx);
    free(a);
    kos_request_redraw();
    return NULL;
}
static int  g_setup_music_muted = 0;
static int  g_setup_music_want  = 0;
static int  g_setup_music_tries = 0;
static time_t g_setup_music_try_after = 0;

static void setup98_music_stop(void) {
    g_setup_music_want = 0;
    pid_t p = g_setup_music_pid;
    if (p > 0) {
        g_setup_music_pid = -1;
        kill(p, SIGTERM);
        int st = 0;
        waitpid(p, &st, 0);
    }
}

static void setup98_music_spawn(void) {
    if (g_headless || g_setup_music_muted || g_setup_music_pid > 0) return;
    char path[160];
    if (access("/tmp/kos27_sounds/setup_music.m4a", R_OK) == 0)
        snprintf(path, sizeof(path), "/tmp/kos27_sounds/setup_music.m4a");
    else
        snprintf(path, sizeof(path), "%s/setup_music.m4a", KOS_SOUNDS_DIR);
    if (access(path, R_OK) != 0) return;

    char backend[16] = "pulse", card[16] = "0";
    read_sysfs_str("/tmp/kos27_audio_backend", backend, sizeof(backend));
    audio_get_card(card, sizeof(card));
    int force_direct_alsa = (strcmp(backend, "alsa") == 0 || g_setup_music_tries >= 2);
    char alsa_dev[64];
    snprintf(alsa_dev, sizeof(alsa_dev), "--audio-device=alsa/plughw:%s,0", card);

    g_setup_music_tries++;
    pid_t pid = fork();
    if (pid == 0) {
        int dn = open("/dev/null", O_RDWR | O_CLOEXEC);
        int lf = open("/var/log/kos27-setup-music.log", O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
        if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); close(dn); }
        if (lf >= 0) { dup2(lf, 2); close(lf); }
        if (force_direct_alsa) {
            if (g_setup_music_tries % 2 == 1) {
                execlp("env", "env", "-u", "PULSE_SERVER", "mpv", "--no-video", "--no-terminal",
                       "--cache=yes", "--audio-buffer=0.5", "--loop-file=inf",
                       "--ao=alsa", alsa_dev, "--volume=90", path, (char*)NULL);
            } else {
                execlp("env", "env", "-u", "PULSE_SERVER", "mpv", "--no-video", "--no-terminal",
                       "--cache=yes", "--audio-buffer=0.5", "--loop-file=inf",
                       "--ao=alsa", "--volume=90", path, (char*)NULL);
            }
        } else {
            execlp("mpv", "mpv", "--no-video", "--no-terminal",
                   "--cache=yes", "--audio-buffer=0.5", "--loop-file=inf",
                   "--ao=pulse,alsa", "--volume=90", path, (char*)NULL);
        }
        _exit(127);
    } else if (pid > 0) {
        g_setup_music_pid = pid;
    }
}

static void setup98_music_start(void) {
    g_setup_music_want = 1;
    g_setup_music_tries = 0;
    if (g_headless || g_setup_music_muted) return;
    if (g_setup_music_pid > 0) return;
    if (access("/tmp/kos27_audio_ready", F_OK) == 0) {
        g_setup_music_try_after = 0;
        setup98_music_spawn();
    } else {
        /* Wait cleanly for kos27-audio-init.sh (max 6s fallback) */
        g_setup_music_try_after = time(NULL) + 6;
    }
}

static void setup98_music_poll(void) {
    if (g_headless) return;
    if (g_setup_music_pid > 0) {
        int st = 0;
        if (waitpid(g_setup_music_pid, &st, WNOHANG) > 0) {
            g_setup_music_pid = -1;
            if (g_setup_music_want && !g_setup_music_muted && g_setup_music_tries < 8) {
                g_setup_music_try_after = time(NULL) + 2;
            }
        }
    }
    if (g_setup_music_want && !g_setup_music_muted && g_setup_music_pid <= 0 && g_setup_music_tries < 8) {
        int ready = (access("/tmp/kos27_audio_ready", F_OK) == 0);
        time_t now_t = time(NULL);
        if ((ready && (g_setup_music_tries == 0 || now_t >= g_setup_music_try_after)) ||
            (!ready && now_t >= g_setup_music_try_after)) {
            setup98_music_spawn();
            if (g_setup_music_pid <= 0) g_setup_music_try_after = now_t + 3;
        }
    }
}

static void setup98_music_toggle(void) {
    g_setup_music_muted = !g_setup_music_muted;
    if (g_setup_music_muted) {
        pid_t p = g_setup_music_pid;
        if (p > 0) {
            g_setup_music_pid = -1;
            kill(p, SIGTERM);
            int st = 0;
            waitpid(p, &st, 0);
        }
    } else {
        g_setup_music_want = 1;
        g_setup_music_tries = 0;
        g_setup_music_try_after = 0;
        setup98_music_spawn();
    }
    g_need_redraw = 1;
}

static void setup98_music_set_muted(int muted) {
    if (muted == g_setup_music_muted) return;
    setup98_music_toggle();
}

/* Classic Windows 98 16x16 pixel-art icons (scaled 3x = 48x48 or 2x = 32x32!) */
static uint32_t w98_pal(char ch) {
    switch (ch) {
        case 'K': return 0x00101010u;
        case 'W': return 0x00FFFFFFu;
        case 'G': return 0x00D4D0C8u;
        case 'D': return 0x00787878u;
        case 'N': return 0x000A246Au;
        case 'B': return 0x001E64D8u;
        case 'C': return 0x0048C8F0u;
        case 'T': return 0x001E7C84u;
        case 'R': return 0x00DC3030u;
        case 'Y': return 0x00F8D830u;
        case 'O': return 0x00C88218u;
        case 'E': return 0x0028A848u;
        case 'P': return 0x008844C8u;
        default:  return 0xFF000000u;
    }
}

static void draw_w98_icon16(int x, int y, const char* bmp[16], int scale) {
    for (int r = 0; r < 16; r++) {
        for (int col = 0; col < 16; col++) {
            char ch = bmp[r][col];
            if (ch == '.' || ch == 0) continue;
            uint32_t c = w98_pal(ch);
            if (c != 0xFF000000u) fill_rect(x + col * scale, y + r * scale, scale, scale, c);
        }
    }
}

/* 0: Classic Win98 Monitor + 4-color Flag */
static const char* W98_ICO_MONITOR[16] = {
    "..KKKKKKKKKKKK..",
    ".KGGGGGGGGGGGGK.",
    ".KGKKKKKKKKKKGK.",
    ".KGKRRK..KEEKGK.",
    ".KGKRRK..KEEKGK.",
    ".KGKKKK..KKKKGK.",
    ".KGKBBK..KYYKGK.",
    ".KGKBBK..KYYKGK.",
    ".KGKKKKKKKKKKGK.",
    ".KGGGGGGGGGGGEK.",
    "..KKKKKKKKKKKK..",
    ".....KDDDDK.....",
    "...KKKKKKKKKK...",
    "..KGGGGGGGGGGK..",
    "..KDDDDDDDDDDK..",
    "..KKKKKKKKKKKK.."
};

/* 1: Classic Win98 License Document & Wax Seal */
static const char* W98_ICO_LICENSE[16] = {
    "..KKKKKKKKK.....",
    ".KWWWWWWWWWKK...",
    ".KWNNNNNNWWWGK..",
    ".KWWWWWWWWWWKK..",
    ".KWDDDDDDWWWWK..",
    ".KWWWWWWWWWWWK..",
    ".KWDDDDDDDDWWK..",
    ".KWWWWWWWWWWWK..",
    ".KWDDDDDWWKKWK..",
    ".KWWWWWWWKRRKK..",
    ".KWDDDDWWKRYRK..",
    ".KWWWWWWWKRRKK..",
    ".KWWWWWWWWKKWK..",
    ".KWWWWWWWKRRKK..",
    ".KGGGGGGGK..KK..",
    "..KKKKKKKK......"
};

/* 2: Classic Win98 Golden Product Key */
static const char* W98_ICO_KEY[16] = {
    "................",
    "................",
    "....KKKKKK......",
    "...KYYYYYYK.....",
    "..KYYKKKKYYK....",
    "..KYK....KOYK...",
    "..KYK....KOYK...",
    "..KYYKKKKOOKKKKK",
    "...KOOOOOOYYYYYK",
    "....KKKKKKOOOOOK",
    "..........KKK.KK",
    "..........KOK.KK",
    "..........KKK...",
    "................",
    "................",
    "................"
};

/* 3: Classic Win98 User & Computer */
static const char* W98_ICO_USER[16] = {
    "....KKKK........",
    "...KYYYYK.......",
    "...KYKKYK.......",
    "...KYYYYK.......",
    "....KKKK........",
    "..KKKKKKKK......",
    ".KBBBBBBBBK.....",
    ".KBBBBBBKKKKKKKK",
    ".KBBBBBKGGGGGGGK",
    ".KBBBBBKGTCCCCGK",
    ".KBBBBBKGTCCCCGK",
    ".KBBBBBKGTCCCCGK",
    "..KKKKKKGGGGGGGK",
    "........KKKKKKK.",
    ".......KDDDDDDDK",
    ".......KKKKKKKKK"
};

/* 4: Classic Win98 Globe & Clock (Region / Timezone) */
static const char* W98_ICO_GLOBE[16] = {
    "....KKKKKKKK....",
    "..KKBBBBBBBBKK..",
    ".KBBEEBBBBEEBBK.",
    ".KBEEEBBBEEEBBK.",
    "KBBEEBBBBBBEEBBK",
    "KBBBBBBBBBBBBBBK",
    "KBBBBEEEEEBBBBBK",
    "KBBBEEEEEEKKKKKK",
    "KBBBBEEEEKWKWWWK",
    "KBBBBBBEEKWKWWWK",
    ".KBBBBBBBKWKKKWK",
    ".KBBBBBBBKWWWWWK",
    "..KKBBBBBKWWWWWK",
    "....KKKKKKWWWWWK",
    "..........KKKKKK",
    "................"
};

/* 5: Classic Win98 CD-ROM Disc (Rainbow Shiny!) */
static const char* W98_ICO_CD[16] = {
    "....KKKKKKKK....",
    "..KKGGGGGGGGKK..",
    ".KGWWCCGGGGGGGK.",
    ".KGWCCGGGGGYYGK.",
    "KGGCCGGKKKGGYYGK",
    "KGGGGGKWWWKGGGGK",
    "KGGGGKWKKKWKGGGK",
    "KGGGGKWK.KWKGGGK",
    "KGGGGKWKKKWKGGGK",
    "KGGPPGKWWWKGGGGK",
    "KGGPPGGKKKGGCCGK",
    ".KGGPPGGGGGWWGK.",
    ".KGGGGGGGGGWWGK.",
    "..KKGGGGGGGGKK..",
    "....KKKKKKKK....",
    "................"
};

/* 6: Classic Win98 Plug & Play Hardware Chip / Gear */
static const char* W98_ICO_GEAR[16] = {
    "......KKKK......",
    "......KGGK......",
    "..KK..KGGK..KK..",
    ".KGGKKGGGGKKGGK.",
    "..KGGGGGGGGGGK..",
    "...KGGKKKKGGK...",
    "KKKGGKCCCCKGGKKK",
    "KGGGGKCNNCKGGGGK",
    "KGGGGKCNNCKGGGGK",
    "KKKGGKCCCCKGGKKK",
    "...KGGKKKKGGK...",
    "..KGGGGGGGGGGK..",
    ".KGGKKGGGGKKGGK.",
    "..KK..KGGK..KK..",
    "......KGGK......",
    "......KKKK......"
};

/* 7: Classic Win98 Components / Checklist */
static const char* W98_ICO_COMP[16] = {
    ".KKKKKKKKKKKKKK.",
    ".KNNNNNNNNNNNNK.",
    ".KWWWWWWWWWWWWK.",
    ".KWEEKWDDDDDDWK.",
    ".KWEEKWWWWWWWWK.",
    ".KWWWWWWWWWWWWK.",
    ".KWEEKWDDDDDDWK.",
    ".KWEEKWWWWWWWWK.",
    ".KWWWWWWWWWWWWK.",
    ".KWBBKWDDDDDDWK.",
    ".KWBBKWWWWWWWWK.",
    ".KWWWWWWWWWWWWK.",
    ".KWYYKWDDDDDDWK.",
    ".KGGGGGGGGGGGGK.",
    ".KKKKKKKKKKKKKK.",
    "................"
};

/* 8: Classic Win98 Display / Palette */
static const char* W98_ICO_DISP[16] = {
    ".KKKKKKKKKKKK...",
    "KGGGGGGGGGGGGK..",
    "KGKKKKKKKKKKGK..",
    "KGKTTTTTTTTKGK..",
    "KGKTRRYEEBBKGK..",
    "KGKTRRYEEBBKGK..",
    "KGKTCCCPPPPGGK..",
    "KGKKKKKKKKKKGK..",
    "KGGGGGGGGGGGGK..",
    ".KKKKKKKKKKKK...",
    "....KDDDDK......",
    "..KKKKKKKKKK....",
    ".KGGGGGGGGGGK...",
    ".KKKKKKKKKKKK...",
    "................",
    "................"
};

/* 9: Classic Win98 Finish Flag / Green Check */
static const char* W98_ICO_DONE[16] = {
    "....KKKKKKKK....",
    "..KKEEEEEEEEKK..",
    ".KEEEEEEEEEEEEK.",
    ".KEEEEEEEEEEWWK.",
    "KEEEEEEEEEEWWWEK",
    "KEEEEEEEEEWWWEEK",
    "KEEWWEWWWWWWEEEK",
    "KEEWWWWWWWWEEEEK",
    "KEEEWWWWWWEEEEEK",
    "KEEEEWWWWEEEEEEK",
    ".KEEEEWWEEEEEEKK",
    ".KEEEEEEEEEEEEK.",
    "..KKEEEEEEEEKK..",
    "....KKKKKKKK....",
    "................",
    "................"
};

/* Small 10x10 Flying Paper Sheet for Win98 File Copy Animation */
static const char* W98_FLY_SHEET[10] = {
    "KKKKKKK...",
    "KWWWWWKK..",
    "KWNNNWWWK.",
    "KWWWWWWWK.",
    "KWDDDDWWK.",
    "KWWWWWWWK.",
    "KWDDDDWWK.",
    "KWWWWWWWK.",
    "KGGGGGGGK.",
    "KKKKKKKKK."
};

static const char* SETUP_STAGE_NAMES[5] = {
    "1. \317\356\344\343\356\362\356\342\352\340 \352 \363\361\362\340\355\356\342\352\345",
    "2. \321\341\356\360 \361\342\345\344\345\355\350\351 \356 \317\312",
    "3. \312\356\357\350\360\356\342\340\355\350\345 \364\340\351\353\356\342",
    "4. \315\340\361\362\360\356\351\352\340 \356\341\356\360\363\344\356\342\340\355\350\377",
    "5. \307\340\342\345\360\370\345\355\350\345 \363\361\362\340\355\356\342\352\350"
};

static const char* SETUP_TYPE_NAMES[4] = {
    "\316\341\373\367\355\340\377 (\320\345\352\356\354\345\355\344\363\345\362\361\377)",
    "\317\356\360\362\340\362\350\342\355\340\377 (\315\356\363\362\341\363\352)",
    "\312\356\354\357\340\352\362\355\340\377 (\314\350\355\350\354\340\353\374\355\340\377)",
    "\310\343\360\356\342\340\377 3D (Steam + Wine)"
};
static const char* SETUP_TYPE_DESC[4] = {
    "\317\356\353\355\373\351 \357\340\352\345\362: 3D, Chromium, VPN, Bluetooth, \356\364\350\361 \350 \354\345\344\350\340.",
    "\335\352\356\355\356\354\350\377 \341\340\362\340\360\345\350 HP ProBook + \341\373\361\362\360\373\351 \356\362\352\353\350\352 \361 USB-\364\353\345\370\352\350.",
    "\314\350\355\350\354\363\354 \361\350\361\362\345\354\355\373\365 \375\364\364\345\352\362\356\342 \344\353\377 \354\340\352\361\350\354\340\353\374\355\356\351 \361\352\356\360\356\361\362\350.",
    "\317\360\350\356\360\350\362\345\362 \355\340 3D OpenGL/Vulkan, Steam, Wine (.exe) \350 TLauncher."
};

static const char* SETUP_REGIONS[4] = {
    "\320\356\361\361\350\377", "\301\345\353\340\360\363\361\374", "\312\340\347\340\365\361\362\340\355", "\304\360\363\343\356\351"
};

static const char* SETUP_TZ_LABELS[6] = {
    "UTC+2 \312\340\353\350\355\350\355\343\360\340\344",
    "UTC+3 \314\356\361\352\342\340",
    "UTC+4 \321\340\354\340\360\340",
    "UTC+5 \305\352\340\362\345\360\350\355\341\363\360\343",
    "UTC+7 \315\356\342\356\361\350\341\350\360\361\352",
    "UTC+10 \302\353\340\344\350\342\356\361\362\356\352"
};
static const char* SETUP_TZ_ZONES[6] = {
    "Europe/Kaliningrad", "Europe/Moscow", "Europe/Samara",
    "Asia/Yekaterinburg", "Asia/Novosibirsk", "Asia/Vladivostok"
};

static const char* SETUP_COMP_LABELS[5] = {
    "\310\343\360\373 KOS27 (\321\340\357\270\360, \307\354\345\351\352\340) \350 \360\340\347\342\353\345\367\345\355\350\377",
    "3D-\363\361\352\356\360\345\355\350\345 Intel HD 5500 (OpenGL 4.6 + Vulkan + VA-API)",
    "\321\362\363\344\350\351\355\373\345 \347\342\363\352\350 \350\355\362\345\360\364\345\351\361\340 KOS27 (startup / click / ding)",
    "\315\356\367\355\356\351 \361\342\345\362 (\347\340\371\350\362\340 \343\353\340\347 \362\270\357\353\373\354 \356\362\362\345\355\352\356\354 \375\352\360\340\355\340)",
    "\321\350\361\362\345\354\340 \347\340\371\350\362\373 \356\362 \361\341\356\345\342 KOS27 Crash Guard (\321\350\355\350\351 \375\352\360\340\355 BSOD)"
};

/* 36 realistic system files displayed during the 3-minute Win98 copy phase */
static const char* SETUP_COPY_FILES[36] = {
    "C:\\KOS27\\SYSTEM\\kos27_core.sys",
    "C:\\KOS27\\SYSTEM\\kos27_shell.exe",
    "C:\\KOS27\\SYSTEM\\kos27_wm32.dll",
    "C:\\KOS27\\SYSTEM\\kos27_font_ru.fon",
    "C:\\KOS27\\SYSTEM\\kos27_assets.dat",
    "C:\\KOS27\\DRIVERS\\i915_hd5500.drv",
    "C:\\KOS27\\DRIVERS\\mesa_crocus_gl46.dll",
    "C:\\KOS27\\DRIVERS\\intel_anv_vulkan.icd",
    "C:\\KOS27\\DRIVERS\\vaapi_i965_hwdec.drv",
    "C:\\KOS27\\DRIVERS\\xorg_modeset3d.drv",
    "C:\\KOS27\\DRIVERS\\hdmi_vga_cvt4k.drv",
    "C:\\KOS27\\DRIVERS\\hda_realtek_pch.drv",
    "C:\\KOS27\\DRIVERS\\pulse_mixer_tcp.dll",
    "C:\\KOS27\\DRIVERS\\synaptics_touch.drv",
    "C:\\KOS27\\DRIVERS\\usb_hotplug_hid.sys",
    "C:\\KOS27\\DRIVERS\\wifi_iwlwifi_fw.bin",
    "C:\\KOS27\\DRIVERS\\bt_bluez_a2dp.drv",
    "C:\\KOS27\\DRIVERS\\acpi_probook_bat.sys",
    "C:\\KOS27\\DRIVERS\\uvc_webcam_hd.drv",
    "C:\\KOS27\\NETWORK\\singbox_vpn_tun.exe",
    "C:\\KOS27\\NETWORK\\vless_reality.dll",
    "C:\\KOS27\\NETWORK\\dns_over_https.sys",
    "C:\\KOS27\\APPS\\chromium_vaapi.exe",
    "C:\\KOS27\\APPS\\mpv_gpu_player.exe",
    "C:\\KOS27\\APPS\\kos_powerpoint.exe",
    "C:\\KOS27\\APPS\\kos_explorer.exe",
    "C:\\KOS27\\APPS\\kos_taskmgr.exe",
    "C:\\KOS27\\GAMING\\wine64_core.dll",
    "C:\\KOS27\\GAMING\\wine32_wow64.dll",
    "C:\\KOS27\\GAMING\\steam_proton_bridge.dll",
    "C:\\KOS27\\GAMING\\openjdk17_minecraft.jar",
    "C:\\KOS27\\MEDIA\\startup_studio.wav",
    "C:\\KOS27\\MEDIA\\notify_studio.wav",
    "C:\\KOS27\\SYSTEM\\kos27_bsod_guard.sys",
    "C:\\KOS27\\SYSTEM\\kos27_autoresize.exe",
    "C:\\KOS27\\CONFIG\\probook_420g2.inf"
};

static const char* SETUP_HW_STEPS[8] = {
    "\316\341\355\340\360\363\346\345\355\350\345 \357\360\356\366\345\361\361\356\360\340: Intel Core i5-5200U (ACPI C-states)...",
    "\315\340\361\362\360\356\351\352\340 3D-\342\350\344\345\356\352\340\360\362\373: Intel HD Graphics 5500 (OpenGL + Vulkan)...",
    "\312\340\353\350\341\360\356\342\352\340 \342\350\344\345\356\357\356\360\362\356\342: eDP \355\356\363\362\341\363\352\340, HDMI (\344\356 4K) \350 VGA (CVT)...",
    "\315\340\361\362\360\356\351\352\340 \347\342\363\352\340: Realtek HDA PCH + \354\340\360\370\360\363\362\350\347\340\366\350\377 HDMI Audio...",
    "\312\340\353\350\341\360\356\342\352\340 \362\340\367\357\340\344\340 Synaptics \350 USB-\354\373\370\345\351 (EVIOCGABS)...",
    "\317\360\356\342\345\360\352\340 \341\345\361\357\360\356\342\356\344\355\373\365 \354\356\344\363\353\345\351: Wi-Fi, Bluetooth \350 VPN TUN...",
    "\315\340\361\362\360\356\351\352\340 \344\350\361\352\356\342: C:, NTFS / exFAT / FAT32 \350 RAM-\352\375\370 tmpfs...",
    "\300\352\362\350\342\340\366\350\377 \347\340\371\350\362\373 KOS27 Crash Guard (\321\350\355\350\351 \375\352\360\340\355 BSOD)..."
};

static const char* SETUP_SLIDE_TITLES[6] = {
    "\304\356\341\360\356 \357\356\346\340\353\356\342\340\362\374 \342 \354\350\360 KOS27 v20.5!",
    "\315\340\361\362\356\377\371\345\345 3D-\363\361\352\356\360\345\355\350\345 Intel HD 5500",
    "\310\343\360\373 \350 \357\360\356\343\360\340\354\354\373: Steam, Wine \350 TLauncher",
    "\314\356\355\350\362\356\360\373 \350 \362\345\353\345\342\350\347\356\360\373 HDMI / VGA \344\356 4K",
    "\310\355\362\345\360\355\345\362 \341\345\347 \343\360\340\355\350\366: Chromium, VPN \350 Bluetooth",
    "\335\355\345\360\343\356\361\341\345\360\345\346\345\355\350\345 \355\356\363\362\341\363\352\340 \350 \347\340\371\350\362\340 BSOD"
};

static const char* SETUP_SLIDE_L1[6] = {
    "\301\373\361\362\360\340\377 \344\356\354\340\370\355\377\377 \316\321, \361\356\347\344\340\355\355\340\377 \361 \355\363\353\377 \355\340 \367\350\361\362\356\354 C \344\353\377 HP ProBook.",
    "\300\357\357\340\360\340\362\355\373\345 \344\360\340\351\342\345\360\373 OpenGL 4.6, Vulkan \350 \342\350\344\345\356\344\345\352\356\344\345\360 VA-API.",
    "\307\340\357\363\361\352\340\351\362\345 Half-Life 2 \342 Steam, .exe \367\345\360\345\347 Wine \350 Minecraft (.jar).",
    "\317\356\344\352\353\376\367\340\351\362\345 \353\376\341\373\345 \354\356\355\350\362\356\360\373 \350 \322\302 \361 \340\342\362\356-CVT \344\353\377 VGA \350 \347\342\363\352\356\354 HDMI.",
    "\302\361\362\360\356\345\355\355\373\351 VPN (VLESS/VMess/Trojan/Hy2) \350 \341\373\361\362\360\373\351 \341\360\340\363\347\345\360 \342 \316\307\323.",
    "\303\353\363\341\356\352\350\351 \361\356\355 \357\360\356\366\345\361\361\356\360\340 \342 \357\360\356\361\362\356\345 (\342 60 \360\340\347 \354\345\355\374\370\345 \357\360\356\341\363\346\344\345\355\350\351)."
};

static const char* SETUP_SLIDE_L2[6] = {
    "\312\353\340\361\361\350\367\345\361\352\350\351 \363\344\356\341\355\373\351 \350\355\362\345\360\364\345\351\361 \341\345\347 \364\356\355\356\342\356\343\356 \354\363\361\356\360\340 \350 \362\356\360\354\356\347\356\342.",
    "\317\353\340\342\355\356\345 \342\350\344\345\356 1080p60 \355\340 YouTube \350 \364\350\353\374\354\373 \342 mpv \341\345\347 \355\340\343\360\363\347\352\350 CPU.",
    "\317\360\356\361\362\356 \356\362\352\360\356\351\362\345 \361\352\340\367\340\355\355\373\351 .exe \350\353\350 .jar \357\360\377\354\356 \342 \317\360\356\342\356\344\355\350\352\345 KOS27!",
    "\317\345\360\345\352\353\376\367\340\351\362\345 \360\345\346\350\354\373 \352\353\340\342\350\370\345\351 Fn+F4 \350\353\350 Ctrl+Shift+D \342 \356\344\350\355 \352\353\350\352.",
    "\317\356\344\344\345\360\346\352\340 Bluetooth-\355\340\363\370\355\350\352\356\342, \342\345\341-\352\340\354\345\360\373, \354\350\352\360\356\364\356\355\340 \350 PowerPoint.",
    "\314\343\355\356\342\345\355\355\373\351 \357\345\360\345\365\342\340\362 \352\360\350\362\350\367\345\361\352\350\365 \361\341\356\345\342 \361 \342\356\361\361\362\340\355\356\342\353\345\355\350\345\354 (Ctrl+Alt+B)."
};

static void draw_w98_radio(int x, int y, int checked) {
    fill_rect(x+2, y, 10, 14, C_WHITE); fill_rect(x, y+2, 14, 10, C_WHITE);
    draw_rect_outline(x+1, y+1, 12, 12, C_SHADOW);
    fill_rect(x+2, y, 10, 1, C_DARK); fill_rect(x, y+2, 1, 10, C_DARK);
    if (checked) fill_rect(x+4, y+4, 6, 6, C_BLACK);
}

static void draw_w98_checkbox(int x, int y, int checked) {
    draw_bevel_box(x, y, 16, 16, C_WHITE, 1);
    if (checked) {
        draw_line(x+3, y+8, x+6, y+11, C_NAVY);
        draw_line(x+3, y+9, x+6, y+12, C_NAVY);
        draw_line(x+6, y+11, x+12, y+4, C_NAVY);
        draw_line(x+6, y+12, x+12, y+5, C_NAVY);
    }
}

static void draw_w98_disabled_btn(int x, int y, int w, int h, const char* lbl) {
    draw_bevel_box(x, y, w, h, C_FACE, 0);
    int tx = x + (w - text_width(lbl, 0)) / 2;
    int ty = y + (h - 15) / 2;
    draw_text(tx + 1, ty + 1, lbl, C_WHITE, 0);
    draw_text(tx, ty, lbl, C_DARK, 0);
}

static void setup98_geometry(int* ox, int* oy, int* ow, int* oh, int* oside_w) {
    int w = g_scr_w >= 960 ? 900 : (g_scr_w - 24);
    int h = g_scr_h >= 620 ? 560 : (g_scr_h - 32);
    if (w < 620) w = g_scr_w - 8;
    if (h < 440) h = g_scr_h - 12;
    *ow = w; *oh = h;
    *ox = (g_scr_w - w) / 2;
    *oy = (g_scr_h - h) / 2 + 10;
    if (*oy < 32) *oy = 32;
    if (*oy + h > g_scr_h - 6) *oy = g_scr_h - h - 6;
    *oside_w = w >= 820 ? 242 : 196;
}

static int setup98_apply_system_settings(void) {
    if (g_setup_saved_once) return 1;
    ensure_drive_c();
    if (!config_save()) {
        strcpy(g_setup_err, "\316\370\350\341\352\340 \347\340\357\350\361\350 \355\340\361\362\360\356\345\352 C:\\config.ini (\357\360\356\342\345\360\374\362\345 \344\350\361\352)!");
        return 0;
    }
    g_setup_saved_once = 1;
    audio_apply_volume();
    backlight_apply();
    if (!g_headless) {
        char tzp[128];
        snprintf(tzp, sizeof(tzp), "/usr/share/zoneinfo/%s", SETUP_TZ_ZONES[g_setup_tz % 6]);
        if (access(tzp, R_OK) == 0) {
            unlink("/etc/localtime");
            (void)symlink(tzp, "/etc/localtime");
        }
        /* NEW-6: Persist sanitized PC hostname to /etc/hostname & kernel */
        char hn[32]; size_t hj = 0;
        for (size_t hi = 0; g_setup_pcname[hi] && hj < 28; hi++) {
            char ch = g_setup_pcname[hi];
            if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '-')
                hn[hj++] = ch;
        }
        while (hj > 0 && hn[hj - 1] == '-') hj--;
        hn[hj] = 0;
        if (hj >= 2) {
            char htmp[48] = "/etc/hostname.tmp";
            int hfd = open(htmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (hfd >= 0) {
                FILE* hf = fdopen(hfd, "w");
                if (hf) {
                    if (fprintf(hf, "%s\n", hn) > 0 && fflush(hf) == 0 && fclose(hf) == 0 && rename(htmp, "/etc/hostname") == 0) {
                        (void)sethostname(hn, hj);
            int hst_fd = open("/etc/hosts.tmp", O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (hst_fd >= 0) {
                FILE* hst_f = fdopen(hst_fd, "w");
                if (hst_f) {
                    int hok = (fprintf(hst_f, "127.0.0.1 localhost\n127.0.1.1 %s\n::1       localhost ip6-localhost ip6-loopback\n", hn) > 0);
                    if (hok && fflush(hst_f) == 0 && fclose(hst_f) == 0 && rename("/etc/hosts.tmp", "/etc/hosts") == 0) { /* ok */ }
                    else unlink("/etc/hosts.tmp");
                } else { close(hst_fd); unlink("/etc/hosts.tmp"); }
            }
                    } else unlink(htmp);
                } else { close(hfd); unlink(htmp); }
            }
        }
        char* av[] = { "/usr/local/bin/kos27-display.sh", "audio", g_disp_audio ? "hdmi" : "pch", NULL };
        spawn_detached(av);
    }
    return 1;
}

static void setup98_begin_install(void) {
    g_ui_sounds   = g_setup_comp[2] ? 1 : 0;
    g_night_light = g_setup_comp[3] ? 1 : 0;
    if (g_setup_type == 2) g_ui_sounds = 0; /* Compact mode disables extra UI sounds */
    g_setup_saved_once = 0;
    g_setup_err[0] = 0;

    /* Save config.ini BEFORE copying to HDD; abort cleanly if saving fails! */
    if (!setup98_apply_system_settings()) {
        pthread_mutex_lock(&g_s98_disk_mtx);
        snprintf(g_s98_disk_msg, sizeof(g_s98_disk_msg), "%.120s", g_setup_err);
        pthread_mutex_unlock(&g_s98_disk_mtx);
        play_sound_async("error");
        g_need_redraw = 1;
        return;
    }
    g_fb_full_dirty = 1;
    clock_gettime(CLOCK_MONOTONIC, &g_setup_start_ts);
    g_setup_started = 1;
    g_setup_elapsed_ms = 0;

    /* If user chose a real HDD/SSD on Step 8, launch real background install right now! */
    pthread_mutex_lock(&g_s98_disk_mtx);
    g_s98_hdd_active = 0; g_s98_hdd_done = 0; g_s98_hdd_installed = 0;
    g_s98_hdd_dev[0] = 0; g_s98_hdd_prog[0] = 0;
    if (g_s98_target_idx > 0) {
        pthread_mutex_lock(&g_inst_mtx);
        int di = g_s98_target_idx - 1;
        if (di >= 0 && di < g_inst_cnt) snprintf(g_s98_hdd_dev, sizeof(g_s98_hdd_dev), "%.36s", g_inst_disks[di].dev);
        pthread_mutex_unlock(&g_inst_mtx);
        if (g_s98_hdd_dev[0]) {
            SetupHddArgs* a = (SetupHddArgs*)calloc(1, sizeof(SetupHddArgs));
            if (a) {
                snprintf(a->dev, sizeof(a->dev), "%.36s", g_s98_hdd_dev);
                a->skip_fmt = g_s98_formatted ? 1 : 0;
                g_s98_hdd_active = 1;
                snprintf(g_s98_hdd_prog, sizeof(g_s98_hdd_prog), "\317\356\344\343\356\362\356\342\352\340 \347\340\357\350\361\350 KOS27 \355\340 %s...", g_s98_hdd_dev);
                pthread_t th;
                if (pthread_create(&th, NULL, setup98_hdd_install_thread, a) == 0) pthread_detach(th);
                else { free(a); g_s98_hdd_active = 0; g_s98_hdd_done = -1; }
            }
        }
    }
    pthread_mutex_unlock(&g_s98_disk_mtx);

    g_setup_step = 9;
    play_sound_async("ding");
}

static void setup98_tick(const struct timespec* now) {
    if (!g_in_setup || g_setup_step != 9 || !g_setup_started) return;
    long ms = (now->tv_sec - g_setup_start_ts.tv_sec) * 1000L +
              (now->tv_nsec - g_setup_start_ts.tv_nsec) / 1000000L;
    if (ms < 0) ms = 0;
    g_setup_elapsed_ms = (int)ms;

    if (g_setup_elapsed_ms >= SETUP98_DURATION_SEC * 1000) {
        pthread_mutex_lock(&g_s98_disk_mtx);
        int still_copying = g_s98_hdd_active;
        pthread_mutex_unlock(&g_s98_disk_mtx);
        if (still_copying) {
            /* Keep cleanly at 99% until real HDD rsync + GRUB finishes! */
            g_setup_elapsed_ms = SETUP98_DURATION_SEC * 1000 - 1000;
        } else {
            g_setup_elapsed_ms = SETUP98_DURATION_SEC * 1000;
            g_setup_step = 10;
            play_sound_async_ex("notify", 1);
        }
    }
    g_need_redraw = 1;
}

static int setup98_active_stage(void) {
    if (g_setup_step == 0 || g_setup_step == 1) return 0;
    if (g_setup_step >= 2 && g_setup_step <= 8) return 1;
    if (g_setup_step == 9) {
        int sec = g_setup_elapsed_ms / 1000;
        if (sec < 18)  return 0;
        if (sec < 118) return 2;
        if (sec < 158) return 3;
        return 4;
    }
    return 4;
}

static int g_setup_bg_w = 0, g_setup_bg_h = 0;

static void setup98_render(void) {
    /* 1. Classic Windows 98 Setup blue-to-teal background (RAM-cached for instant UI!) */
    if (!g_setup_bg_cache || g_setup_bg_w != g_scr_w || g_setup_bg_h != g_scr_h) {
        uint32_t* nb = (uint32_t*)malloc((size_t)g_scr_w * (size_t)g_scr_h * 4u);
        if (nb) {
            free(g_setup_bg_cache);
            g_setup_bg_cache = nb; g_setup_bg_w = g_scr_w; g_setup_bg_h = g_scr_h;
            for (int y = 0; y < g_scr_h; y++) {
                uint32_t col = (y < g_scr_h / 2)
                    ? rgb_lerp(0x00001858u, 0x00004C8Au, y, g_scr_h / 2)
                    : rgb_lerp(0x00004C8Au, 0x00007C88u, y - g_scr_h / 2, g_scr_h - g_scr_h / 2);
                uint32_t* __restrict__ row = g_setup_bg_cache + (size_t)y * (size_t)g_scr_w;
                for (int x = 0; x < g_scr_w; x++) row[x] = col;
            }
        }
    }
    if (g_setup_bg_cache) {
        memcpy(g_backbuf, g_setup_bg_cache, (size_t)g_scr_w * (size_t)g_scr_h * 4u);
    } else {
        for (int y = 0; y < g_scr_h; y++) {
            uint32_t col = (y < g_scr_h / 2)
                ? rgb_lerp(0x00001858u, 0x00004C8Au, y, g_scr_h / 2)
                : rgb_lerp(0x00004C8Au, 0x00007C88u, y - g_scr_h / 2, g_scr_h - g_scr_h / 2);
            fill_rect(0, y, g_scr_w, 1, col);
        }
    }
    draw_text_bold(22, 10, "\323\361\362\340\355\356\342\352\340 KOS27 v20.5  (\320\345\346\350\354 Windows 98 Setup)", C_WHITE, 0);
    const char* rt = "HP ProBook 420 G2  |  Intel HD 5500 3D";
    draw_text(g_scr_w - text_width(rt, 0) - 22, 10, rt, 0x00B8DCF8u, 0);

    int fx, fy, fw, fh, sw;
    setup98_geometry(&fx, &fy, &fw, &fh, &sw);

    draw_soft_shadow(fx, fy, fw, fh);
    draw_bevel_box(fx, fy, fw, fh, C_FACE, 0);

    /* 2. LEFT SIDEBAR — Iconic Windows 98 Setup Stage Checklist! */
    int sx = fx + 4, sy = fy + 4, sh = fh - 8;
    for (int r = 0; r < sh; r++) {
        fill_rect(sx, sy + r, sw, 1, rgb_lerp(0x00102A62u, 0x001E5A8Cu, r, sh));
    }
    draw_rect_outline(sx, sy, sw, sh, 0x0008183Cu);

    draw_w98_icon16(sx + 14, sy + 14, W98_ICO_MONITOR, 2);
    draw_text_bold(sx + 54, sy + 18, "KOS27 98", C_WHITE, 0);
    draw_text(sx + 54, sy + 36, "v20.5 Setup", 0x009CE0FFu, 0);
    fill_rect(sx + 12, sy + 58, sw - 24, 1, 0x004884B8u);

    int cur_stage = setup98_active_stage();
    for (int i = 0; i < 5; i++) {
        int iy = sy + 76 + i * 44;
        int done = (i < cur_stage) || (g_setup_step == 10);
        int act  = (i == cur_stage) && (g_setup_step != 10);
        if (act) {
            fill_rect(sx + 8, iy - 5, sw - 16, 32, 0x000A4278u);
            draw_rect_outline(sx + 8, iy - 5, sw - 16, 32, C_YELLOW);
        }
        if (done) {
            fill_rect(sx + 16, iy + 3, 14, 14, C_BGREEN);
            draw_rect_outline(sx + 16, iy + 3, 14, 14, C_WHITE);
            draw_line(sx + 19, iy + 10, sx + 22, iy + 13, C_WHITE);
            draw_line(sx + 22, iy + 13, sx + 27, iy + 6, C_WHITE);
        } else if (act) {
            fill_rect(sx + 17, iy + 5, 4, 10, C_YELLOW);
            fill_rect(sx + 21, iy + 7, 4, 6, C_YELLOW);
            fill_rect(sx + 25, iy + 9, 3, 2, C_YELLOW);
        } else {
            draw_rect_outline(sx + 18, iy + 5, 10, 10, 0x0078A4CCu);
        }
        draw_text_bold(sx + 36, iy + 3, SETUP_STAGE_NAMES[i],
                       act ? C_YELLOW : (done ? C_WHITE : 0x00A4C4E0u), 0);
    }

    int tby = sy + sh - 166;
    fill_rect(sx + 10, tby, sw - 20, 62, 0x000A224Eu);
    draw_rect_outline(sx + 10, tby, sw - 20, 62, 0x004884B8u);
    draw_text(sx + 18, tby + 10, "\316\366\345\355\352\340 \356\361\362\340\342\370\345\343\356\361\377 \342\360\345\354\345\355\350:", 0x00A4D0F4u, 0);
    int rem_sec = SETUP98_DURATION_SEC;
    if (g_setup_step == 9) {
        rem_sec = SETUP98_DURATION_SEC - (g_setup_elapsed_ms / 1000);
        if (rem_sec < 0) rem_sec = 0;
    } else if (g_setup_step == 10) {
        rem_sec = 0;
    }
    char tstr[64];
    snprintf(tstr, sizeof(tstr), "%d \354\350\355. %02d \361\345\352.", rem_sec / 60, rem_sec % 60);
    draw_text_bold(sx + 18, tby + 32, tstr, C_YELLOW, 0);

    draw_toggle_btn(sx + 10, sy + sh - 96, sw - 20, 26,
                    g_setup_music_muted ? "\314\363\347\373\352\340: \302\333\312\313" : "\314\363\347\373\352\340: \302\312\313", !g_setup_music_muted);

    draw_w98_icon16(sx + 14, sy + sh - 58, W98_ICO_CD, 2);
    draw_w98_icon16(sx + 54, sy + sh - 58, W98_ICO_GEAR, 2);
    draw_text(sx + 94, sy + sh - 52, "\317\360\356\357\363\361\352", 0x00CBE4FFu, 0);
    draw_text(sx + 94, sy + sh - 36, "\356\362\352\353\376\367\270\355", 0x00FFCC88u, 0);

    /* 3. RIGHT CLASSIC WIN98 DIALOG PANEL (NO Close X button!) */
    int rx = fx + sw + 10, ry = fy + 4, rw = fw - sw - 14, rh = fh - 8;
    draw_bevel_box(rx, ry, rw, rh, C_FACE, 0);

    char title[96];
    if (g_setup_step <= 8)
        snprintf(title, sizeof(title), "\314\340\361\362\345\360 \363\361\362\340\355\356\342\352\350 KOS27 98 - \302\356\357\360\356\361 %d \350\347 9", g_setup_step + 1);
    else if (g_setup_step == 9)
        snprintf(title, sizeof(title), "\323\361\362\340\355\356\342\352\340 KOS27 v20.5 - \312\356\357\350\360\356\342\340\355\350\345 \350 \355\340\361\362\360\356\351\352\340 (3 \354\350\355.)");
    else
        snprintf(title, sizeof(title), "\323\361\362\340\355\356\342\352\340 KOS27 v20.5 - \307\340\342\345\360\370\345\355\356!");
    fill_hgrad(rx + 4, ry + 4, rw - 8, 26, C_NAVY, C_SKY);
    draw_text_bold(rx + 12, ry + 9, title, C_WHITE, 0);

    int cx = rx + 20, cy = ry + 42, cw = rw - 40;
    int btn_y = ry + rh - 44;
    fill_rect(rx + 12, btn_y - 12, rw - 24, 1, C_DARK);
    fill_rect(rx + 12, btn_y - 11, rw - 24, 1, C_WHITE);

    if (g_setup_step == 0) {
        draw_w98_icon16(cx, cy, W98_ICO_MONITOR, 3);
        draw_text_bold(cx + 64, cy + 4,  "\304\356\341\360\356 \357\356\346\340\353\356\342\340\362\374 \342 \363\361\362\340\355\356\342\352\363 KOS27 v20.5!", C_NAVY, 0);
        draw_text(cx + 64, cy + 26, "\314\340\361\362\345\360 \355\340\361\362\360\356\350\362 \342\340\370\363 \361\350\361\362\345\354\363 \342 \352\353\340\361\361\350\367\345\361\352\356\354 \361\362\350\353\345 Windows 98.", C_INK, 0);
        draw_text(cx + 64, cy + 44, "\323\361\362\340\355\356\342\352\340 \342\352\353\376\367\340\345\362 9 \375\352\360\340\355\356\342 \342\356\357\360\356\361\356\342 \350 3-\354\350\355\363\362\355\363\376 \355\340\361\362\360\356\351\352\363.", C_MUTED, 0);

        draw_bevel_box(cx, cy + 72, cw, 166, C_WHITE, 1);
        draw_text_bold(cx + 14, cy + 84, "\316\341\355\340\360\363\346\345\355\355\356\345 \356\341\356\360\363\344\356\342\340\355\350\345 (Plug & Play):", C_NAVY, 0);
        char s1[96], s2[96];
        snprintf(s1, sizeof(s1), "\335\352\360\340\355:  %dx%d (%d-\341\350\362)   |   \316\307\323: %d \314\301", g_scr_w, g_scr_h, g_fb_bpp, g_sys.ram_total_mb);
        draw_text(cx + 14, cy + 110, s1, C_GREEN, 0);
        draw_text(cx + 14, cy + 134, g_cpu_brand, C_INK, 0);
        draw_text(cx + 14, cy + 158, g_gpu_info, g_gpu_3d_ok ? C_BLUE : C_BROWN, 0);
        draw_text(cx + 14, cy + 182, g_wifi_hw, C_MUTED, 0);
        snprintf(s2, sizeof(s2), "\304\350\361\352 C:  %llu \314\301 \361\342\356\341\356\344\355\356", (unsigned long long)g_sys.c_free_mb);
        draw_text(cx + 14, cy + 206, s2, C_INK, 0);

        draw_bevel_box(cx, cy + 252, cw, 74, 0x00FFFBE0u, 1);
        draw_text_bold(cx + 14, cy + 264, "\302\340\346\355\356 \357\345\360\345\344 \355\340\367\340\353\356\354:", C_RED, 0);
        draw_text(cx + 14, cy + 286, "- \317\360\356\357\363\361\362\350\362\374 \363\361\362\340\355\356\342\352\363 \355\345\353\374\347\377: \357\360\356\351\344\350\362\345 \342\361\345 \370\340\343\350 \344\356 \352\356\355\366\340.", C_INK, 0);
        draw_text(cx + 14, cy + 304, "- \315\340\361\362\360\356\351\352\340 \342\373\357\356\353\355\377\345\362\361\377 1 \360\340\347 \350 \361\356\365\360\340\355\377\345\362\361\377 \342 C:\\config.ini.", C_INK, 0);

        draw_button(rx + rw - 134, btn_y, 114, 28, "\304\340\353\345\345 >");

    } else if (g_setup_step == 1) {
        draw_w98_icon16(cx, cy, W98_ICO_LICENSE, 3);
        draw_text_bold(cx + 64, cy + 6,  "\313\350\366\345\355\347\350\356\355\355\356\345 \361\356\343\353\340\370\345\355\350\345 KOS27 v20.5", C_NAVY, 0);
        draw_text(cx + 64, cy + 28, "\302\355\350\354\340\362\345\353\374\355\356 \357\360\356\367\350\362\340\351\362\345 \363\361\353\356\342\350\377 \350 \357\356\344\362\342\345\360\344\350\362\345 \361\356\343\353\340\361\350\345.", C_MUTED, 0);

        draw_bevel_box(cx, cy + 64, cw, 198, C_WHITE, 1);
        draw_text_bold(cx + 12, cy + 74, "KOS27 HOME OPERATING SYSTEM - LICENSE AGREEMENT", C_NAVY, 0);
        draw_text(cx + 12, cy + 98,  "1. \321\350\361\362\345\354\340 KOS27 \360\340\347\360\340\341\356\362\340\355\340 \352\340\352 \353\350\367\355\340\377 \341\373\361\362\360\340\377 \316\321 \344\353\377 HP ProBook.", C_INK, 0);
        draw_text(cx + 12, cy + 118, "2. \302 \361\356\361\362\340\342 \342\365\356\344\377\362: \356\341\356\353\356\367\352\340 \355\340 C, 3D OpenGL/Vulkan, Wine, Steam, Java.", C_INK, 0);
        draw_text(cx + 12, cy + 138, "3. \317\356\344\344\345\360\346\350\342\340\376\362\361\377 \342\355\345\370\355\350\345 \375\352\360\340\355\373 HDMI/VGA \344\356 4K \350 \347\340\371\350\362\340 BSOD.", C_INK, 0);
        draw_text(cx + 12, cy + 158, "4. \302\361\345 \353\350\367\355\373\345 \364\340\351\353\373 \365\360\340\355\377\362\361\377 \355\340 \344\350\361\352\345 C: \350 \342\355\345\370\355\350\365 \344\350\361\352\340\365 D:/E:.", C_INK, 0);
        draw_text(cx + 12, cy + 178, "5. \323\361\362\340\355\356\342\352\340 \344\353\350\362\361\377 \356\352\356\353\356 3 \354\350\355\363\362 \350 \355\345 \354\356\346\345\362 \341\373\362\374 \357\360\356\357\363\371\345\355\340.", C_INK, 0);
        draw_text(cx + 12, cy + 204, "\327\362\356\341\373 \357\360\356\344\356\353\346\350\362\374 \363\361\362\340\355\356\342\352\363 KOS27, \342\373\341\345\360\350\362\345 \253\337 \357\360\350\355\350\354\340\376 \363\361\353\356\342\350\377\273.", C_BLUE, 0);

        draw_w98_radio(cx + 8, cy + 280, g_setup_eula_ok == 1);
        draw_text_bold(cx + 30, cy + 279, "\337 \357\360\350\355\350\354\340\376 \363\361\353\356\342\350\377 \353\350\366\345\355\347\350\356\355\355\356\343\356 \361\356\343\353\340\370\345\355\350\377", g_setup_eula_ok ? C_NAVY : C_INK, 0);
        draw_w98_radio(cx + 8, cy + 310, g_setup_eula_ok == 0);
        draw_text(cx + 30, cy + 309, "\337 \315\305 \357\360\350\355\350\354\340\376 \363\361\353\356\342\350\377 \361\356\343\353\340\370\345\355\350\377", C_MUTED, 0);

        draw_button(rx + 20, btn_y, 108, 28, "< \315\340\347\340\344");
        if (g_setup_eula_ok) draw_button(rx + rw - 134, btn_y, 114, 28, "\304\340\353\345\345 >");
        else                 draw_w98_disabled_btn(rx + rw - 134, btn_y, 114, 28, "\304\340\353\345\345 >");

    } else if (g_setup_step == 2) {
        draw_w98_icon16(cx, cy, W98_ICO_KEY, 3);
        draw_text_bold(cx + 64, cy + 6,  "\312\353\376\367 \357\360\356\344\363\352\362\340 KOS27 (\300\352\362\350\342\340\366\350\377)", C_NAVY, 0);
        draw_text(cx + 64, cy + 28, "\302\342\345\344\350\362\345 \366\350\364\360\356\342\356\351 \352\353\376\367 \357\360\356\344\363\352\362\340 (\352\340\352 \342 Windows 98).", C_MUTED, 0);

        draw_bevel_box(cx, cy + 72, cw, 186, C_WHITE, 1);
        draw_text_bold(cx + 16, cy + 88, "\302\342\345\344\350\362\345 \352\353\376\367 \357\360\356\344\363\352\362\340 KOS27:", C_NAVY, 0);
        draw_bevel_box(cx + 16, cy + 114, cw - 32, 34, 0x00FFFDF0u, 1);
        char kd[36]; snprintf(kd, sizeof(kd), "%s_", g_key_buf);
        draw_text_bold(cx + 28, cy + 123, kd, C_NAVY, 1);

        draw_text(cx + 16, cy + 164, "\317\356\344\361\352\340\347\352\340: \342\342\345\344\350\362\345 \366\350\364\360\373 \367\345\360\345\347 \344\345\364\350\361 \350\353\350 \357\356\344\360\377\344 (\367\350\361\353\356 \352\360\340\362\355\356\345 7).", C_MUTED, 0);
        draw_text(cx + 16, cy + 184, "\315\340\357\360\350\354\345\360: 77777 \350\353\350 1400-0007 (\357\360\356\357\363\361\352 \352\353\376\367\340 \355\345\342\356\347\354\356\346\345\355).", C_MUTED, 0);
        if (g_key_msg[0]) draw_text_bold(cx + 16, cy + 216, g_key_msg, g_key_ok ? C_GREEN : C_RED, 0);

        draw_button(rx + 20, btn_y, 108, 28, "< \315\340\347\340\344");
        draw_button(rx + rw - 148, btn_y, 128, 28, "\317\360\356\342\345\360\350\362\374 >");

    } else if (g_setup_step == 3) {
        draw_w98_icon16(cx, cy, W98_ICO_USER, 3);
        draw_text_bold(cx + 64, cy + 6,  "\321\342\345\344\345\355\350\377 \356 \357\356\353\374\347\356\342\340\362\345\353\345 \350 \352\356\354\357\374\376\362\345\360\345", C_NAVY, 0);
        draw_text(cx + 64, cy + 28, "\312\353\350\352\355\350\362\345 \357\356 \357\356\353\376 \350\353\350 \355\340\346\354\350\362\345 Tab \344\353\377 \357\345\360\345\352\353\376\367\345\355\350\377.", C_MUTED, 0);

        draw_text_bold(cx, cy + 74, "1. \310\354\377 \357\356\353\374\347\356\342\340\362\345\353\377 (\356\341\377\347\340\362\345\353\374\355\356):", C_NAVY, 0);
        draw_bevel_box(cx, cy + 94, cw, 30, g_setup_field == 0 ? 0x00FFFDF0u : C_WHITE, 1);
        char f0[36]; snprintf(f0, sizeof(f0), "%s%s", g_username, g_setup_field == 0 ? "_" : "");
        draw_text_bold(cx + 10, cy + 101, f0, C_INK, 0);

        draw_text_bold(cx, cy + 140, "2. \316\360\343\340\355\350\347\340\366\350\377 / \323\367\345\341\355\356\345 \347\340\342\345\344\345\355\350\345:", C_NAVY, 0);
        draw_bevel_box(cx, cy + 160, cw, 30, g_setup_field == 1 ? 0x00FFFDF0u : C_WHITE, 1);
        char f1[48]; snprintf(f1, sizeof(f1), "%s%s", g_setup_org, g_setup_field == 1 ? "_" : "");
        draw_text(cx + 10, cy + 167, f1, C_INK, 0);

        draw_text_bold(cx, cy + 206, "3. \321\345\362\345\342\356\345 \350\354\377 \352\356\354\357\374\376\362\345\360\340:", C_NAVY, 0);
        draw_bevel_box(cx, cy + 226, cw, 30, g_setup_field == 2 ? 0x00FFFDF0u : C_WHITE, 1);
        char f2[36]; snprintf(f2, sizeof(f2), "%s%s", g_setup_pcname, g_setup_field == 2 ? "_" : "");
        draw_text(cx + 10, cy + 233, f2, C_BLUE, 1);

        draw_text(cx, cy + 272, "\317\345\360\345\352\353\376\367\345\355\350\345 \360\340\361\352\353\340\344\352\350 \352\353\340\342\350\340\362\363\360\373: Alt + Shift", C_MUTED, 0);
        if (g_setup_err[0]) draw_text_bold(cx, cy + 298, g_setup_err, C_RED, 0);

        draw_button(rx + 20, btn_y, 108, 28, "< \315\340\347\340\344");
        draw_button(rx + rw - 134, btn_y, 114, 28, "\304\340\353\345\345 >");

    } else if (g_setup_step == 4) {
        draw_w98_icon16(cx, cy, W98_ICO_GEAR, 3);
        draw_text_bold(cx + 64, cy + 6,  "\321\357\356\361\356\341 \363\361\362\340\355\356\342\352\350 KOS27", C_NAVY, 0);
        draw_text(cx + 64, cy + 28, "\302\373\341\345\360\350\362\345 \357\360\356\364\350\353\374 \360\340\341\356\362\373 \361\350\361\362\345\354\373 (\352\340\352 \342 Windows 98 Setup).", C_MUTED, 0);

        for (int i = 0; i < 4; i++) {
            int by = cy + 68 + i * 68;
            draw_bevel_box(cx, by, cw, 58, g_setup_type == i ? 0x00EEF5FFu : C_WHITE, g_setup_type == i);
            draw_w98_radio(cx + 14, by + 12, g_setup_type == i);
            draw_text_bold(cx + 38, by + 10, SETUP_TYPE_NAMES[i], g_setup_type == i ? C_NAVY : C_INK, 0);
            draw_text(cx + 38, by + 32, SETUP_TYPE_DESC[i], C_MUTED, 0);
        }

        draw_button(rx + 20, btn_y, 108, 28, "< \315\340\347\340\344");
        draw_button(rx + rw - 134, btn_y, 114, 28, "\304\340\353\345\345 >");

    } else if (g_setup_step == 5) {
        draw_w98_icon16(cx, cy, W98_ICO_GLOBE, 3);
        draw_text_bold(cx + 64, cy + 6,  "\320\345\343\350\356\355, \360\340\361\352\353\340\344\352\340 \350 \367\340\361\356\342\356\351 \357\356\377\361", C_NAVY, 0);
        draw_text(cx + 64, cy + 28, "\315\340\361\362\360\356\351\362\345 \377\347\373\352 \342\342\356\344\340, \361\362\360\340\355\363 \350 \354\345\361\362\355\356\345 \342\360\345\354\377.", C_MUTED, 0);

        draw_text_bold(cx, cy + 66, "\320\340\361\352\353\340\344\352\340 \352\353\340\342\350\340\362\363\360\373 \357\356 \363\354\356\353\367\340\355\350\376:", C_NAVY, 0);
        draw_toggle_btn(cx,            cy + 86, cw/2 - 6, 28, "\320\363\361\361\352\340\377 (\311\326\323\312\305\315)", g_kbd_ru == 1);
        draw_toggle_btn(cx + cw/2 + 6, cy + 86, cw/2 - 6, 28, "\300\355\343\353\350\351\361\352\340\377 (US)",  g_kbd_ru == 0);

        draw_text_bold(cx, cy + 128, "\321\362\360\340\355\340 / \320\345\343\350\356\355:", C_NAVY, 0);
        int rw4 = (cw - 18) / 4;
        for (int i = 0; i < 4; i++) {
            draw_toggle_btn(cx + i * (rw4 + 6), cy + 148, rw4, 28, SETUP_REGIONS[i], g_setup_region == i);
        }

        draw_text_bold(cx, cy + 190, "\327\340\361\356\342\356\351 \357\356\377\361:", C_NAVY, 0);
        int tw2 = (cw - 10) / 2;
        for (int i = 0; i < 6; i++) {
            int bx = cx + (i % 2) * (tw2 + 10);
            int by = cy + 210 + (i / 2) * 34;
            draw_toggle_btn(bx, by, tw2, 28, SETUP_TZ_LABELS[i], g_setup_tz == i);
        }

        draw_button(rx + 20, btn_y, 108, 28, "< \315\340\347\340\344");
        draw_button(rx + rw - 134, btn_y, 114, 28, "\304\340\353\345\345 >");

    } else if (g_setup_step == 6) {
        draw_w98_icon16(cx, cy, W98_ICO_COMP, 3);
        draw_text_bold(cx + 64, cy + 6,  "\302\373\341\356\360 \352\356\354\357\356\355\345\355\362\356\342 KOS27", C_NAVY, 0);
        draw_text(cx + 64, cy + 28, "\316\362\354\345\362\374\362\345 \355\363\346\355\373\345 \354\356\344\363\353\350 (\352\340\352 \342 \253\323\361\362\340\355\356\342\352\345 \352\356\354\357\356\355\345\355\362\356\342 Win98\273).", C_MUTED, 0);

        draw_bevel_box(cx, cy + 66, cw, 206, C_WHITE, 1);
        for (int i = 0; i < 5; i++) {
            int by = cy + 80 + i * 36;
            draw_w98_checkbox(cx + 14, by, g_setup_comp[i]);
            draw_text(cx + 40, by + 1, SETUP_COMP_LABELS[i], g_setup_comp[i] ? C_INK : C_MUTED, 0);
        }

        int req_mb = 1850 + g_setup_comp[0]*120 + g_setup_comp[1]*380 + g_setup_comp[2]*40 + g_setup_comp[4]*60;
        char spc[96];
        snprintf(spc, sizeof(spc), "\322\360\345\341\363\345\362\361\377 \354\345\361\362\340 \355\340 \344\350\361\352\345 C: %d \314\301   |   \304\356\361\362\363\357\355\356: %llu \314\301",
                 req_mb, (unsigned long long)g_sys.c_free_mb);
        draw_text_bold(cx, cy + 288, spc, C_NAVY, 0);
        draw_text(cx, cy + 310, "\302\361\345 \356\361\355\356\342\355\373\345 \344\360\340\351\342\345\360\373 (Wi-Fi, Bluetooth, HDMI/VGA, VPN) \361\362\340\342\377\362\361\377 \342\361\345\343\344\340.", C_MUTED, 0);

        draw_button(rx + 20, btn_y, 108, 28, "< \315\340\347\340\344");
        draw_button(rx + rw - 134, btn_y, 114, 28, "\304\340\353\345\345 >");

    } else if (g_setup_step == 7) {
        draw_w98_icon16(cx, cy, W98_ICO_DISP, 3);
        draw_text_bold(cx + 64, cy + 6,  "\316\364\356\360\354\353\345\355\350\345, \354\373\370\374 \350 \347\342\363\352", C_NAVY, 0);
        draw_text(cx + 64, cy + 28, "\317\356\361\353\345\344\355\350\351 \370\340\343 \357\345\360\345\344 3-\354\350\355\363\362\355\356\351 \363\361\362\340\355\356\342\352\356\351 \364\340\351\353\356\342 KOS27.", C_MUTED, 0);

        draw_text_bold(cx, cy + 62, "\316\341\356\350 \360\340\341\356\367\345\343\356 \361\362\356\353\340:", C_NAVY, 0);
        int wp_w = (cw - 16) / 3;
        for (int i = 0; i < 6; i++) {
            int bx = cx + (i % 3) * (wp_w + 8);
            int by = cy + 82 + (i / 3) * 52;
            draw_bevel_box(bx, by, wp_w, 46, C_FACE, g_wallpaper == i);
            draw_wp_rect(bx + 5, by + 5, wp_w - 10, 17, i);
            draw_rect_outline(bx + 5, by + 5, wp_w - 10, 17, C_BLACK);
            draw_text(bx + 6, by + 26, WALLPAPER_NAMES[i], g_wallpaper == i ? C_NAVY : C_INK, 0);
        }

        draw_text_bold(cx, cy + 194, "\321\352\356\360\356\361\362\374 \354\373\370\350 / \362\340\367\357\340\344\340:", C_NAVY, 0);
        int ms_w = (cw - 24) / 5;
        for (int i = 0; i < 5; i++) {
            draw_toggle_btn(cx + i * (ms_w + 6), cy + 214, ms_w, 26, MOUSE_SENS_LABELS[i], g_mouse_sens == i);
        }

        draw_text_bold(cx, cy + 252, "\302\373\342\356\344 \347\342\363\352\340 \357\356 \363\354\356\353\367\340\355\350\376:", C_NAVY, 0);
        draw_toggle_btn(cx,            cy + 272, cw/2 - 6, 26, "\304\350\355\340\354\350\352\350 \355\356\363\362\341\363\352\340 (PCH)", g_disp_audio == 0);
        draw_toggle_btn(cx + cw/2 + 6, cy + 272, cw/2 - 6, 26, "\307\342\363\352 \367\345\360\345\347 HDMI (\322\302)",    g_disp_audio == 1);

        draw_text_bold(cx, cy + 312, "\304\340\353\345\345: \342\373\341\356\360 \344\350\361\352\340 (HDD/SSD \350\353\350 \364\353\345\370\352\340) \350 \364\356\360\354\340\362\350\360\356\342\340\355\350\345.", C_NAVY, 0);

        draw_button(rx + 20, btn_y, 108, 28, "< \315\340\347\340\344");
        draw_button(rx + rw - 134, btn_y, 114, 28, "\304\340\353\345\345 >");

    } else if (g_setup_step == 8) {
        /* STEP 8 (Question 9 of 9): Choose Target Disk (HDD/SSD or USB) + Format Disk! */
        draw_w98_icon16(cx, cy, W98_ICO_GEAR, 3);
        draw_text_bold(cx + 64, cy + 6,  "\302\373\341\356\360 \344\350\361\352\340 \344\353\377 \363\361\362\340\355\356\342\352\350 \350 \364\356\360\354\340\362\350\360\356\342\340\355\350\345", C_NAVY, 0);
        draw_text(cx + 64, cy + 28, "\302\373\341\345\360\350\362\345 \346\270\361\362\352\350\351 \344\350\361\352 (HDD/SSD) \350\353\350 \360\340\341\356\362\363 \361 \362\345\352\363\371\345\351 \364\353\345\370\352\350.", C_MUTED, 0);

        draw_bevel_box(cx, cy + 62, cw, 152, C_WHITE, 1);
        /* Option 0: Stay on current USB stick */
        {
            int ry0 = cy + 70;
            int sel0 = (g_s98_target_idx == 0);
            if (sel0) fill_rect(cx + 4, ry0 - 2, cw - 8, 24, C_NAVY);
            draw_w98_radio(cx + 12, ry0 + 2, sel0);
            draw_text_bold(cx + 34, ry0 + 2, "\322\345\352\363\371\340\377 \364\353\345\370\352\340 / \360\340\347\344\345\353 (Live USB - \344\350\361\352 \317\312 \355\345 \362\360\356\343\340\345\362\361\377)",
                           sel0 ? C_WHITE : C_INK, 0);
        }
        /* Options 1..N: Real internal HDD/SSD drives */
        pthread_mutex_lock(&g_inst_mtx);
        int dcnt = g_inst_cnt < 4 ? g_inst_cnt : 4;
        for (int i = 0; i < dcnt; i++) {
            int dry = cy + 98 + i * 28;
            int sel = (g_s98_target_idx == i + 1);
            if (sel) fill_rect(cx + 4, dry - 2, cw - 8, 24, C_NAVY);
            draw_w98_radio(cx + 12, dry + 2, sel);
            char sz[24], dl[112];
            fmt_mb_ru(g_inst_disks[i].size_mb, sz, sizeof(sz));
            snprintf(dl, sizeof(dl), "%.24s  (%.18s)  -  %.34s", g_inst_disks[i].dev, sz, g_inst_disks[i].model);
            draw_text_bold(cx + 34, dry + 2, dl, sel ? C_YELLOW : C_INK, 0);
        }
        if (dcnt == 0) {
            draw_text(cx + 34, cy + 106, g_inst_scanning ? "\317\356\350\361\352 \346\270\361\362\352\350\365 \344\350\361\352\356\342 HDD / SSD..." : "\304\356\357\356\353\355\350\362\345\353\374\355\373\345 \344\350\361\352\350 HDD/SSD \355\345 \356\341\355\340\360\363\346\345\355\373 (\344\356\361\362\363\357\355\340 \363\361\362\340\355\356\342\352\340 \355\340 USB).", C_MUTED, 0);
        }
        pthread_mutex_unlock(&g_inst_mtx);

        /* Format Controls & Warning when a real HDD/SSD is selected */
        pthread_mutex_lock(&g_s98_disk_mtx);
        if (g_s98_target_idx > 0) {
            draw_bevel_box(cx, cy + 222, cw, 92, 0x00FFF4E8u, 1);
            draw_text_bold(cx + 12, cy + 230, "\302\315\310\314\300\315\310\305: \364\356\360\354\340\362\350\360\356\342\340\355\350\345 \363\344\340\353\350\362 \302\321\305 \344\340\355\355\373\345 \355\340 \342\373\341\360\340\355\355\356\354 \344\350\361\352\345!", C_RED, 0);
            draw_w98_checkbox(cx + 12, cy + 252, g_s98_fmt_confirm);
            draw_text_bold(cx + 36, cy + 253, "\317\356\344\362\342\345\360\346\344\340\376 \364\356\360\354\340\362\350\360\356\342\340\355\350\345 \344\350\361\352\340 (FAT32 EFI + EXT4 100%)", C_INK, 0);

            if (g_s98_fmt_confirm && !g_s98_fmt_busy)
                draw_button(cx + 12, cy + 278, 206, 26, g_s98_formatted ? "\316\362\364\356\360\354\340\362\350\360\356\342\340\362\374 \347\340\355\356\342\356" : "\324\356\360\354\340\362\350\360\356\342\340\362\374 \344\350\361\352 \361\345\351\367\340\361");
            else
                draw_w98_disabled_btn(cx + 12, cy + 278, 206, 26, g_s98_fmt_busy ? "\324\356\360\354\340\362\350\360\356\342\340\355\350\345..." : "\324\356\360\354\340\362\350\360\356\342\340\362\374 \344\350\361\352 \361\345\351\367\340\361");
            draw_button(cx + 228, cy + 278, 146, 26, "\316\341\355\356\342\350\362\374 \344\350\361\352\350");
            draw_text_bold(cx + 384, cy + 283, g_s98_formatted ? "\321\362\340\362\363\361: \303\316\322\316\302" : "\321\362\340\362\363\361: \355\345 \364\356\360\354.",
                           g_s98_formatted ? C_GREEN : C_BROWN, 0);
        } else {
            draw_bevel_box(cx, cy + 222, cw, 64, 0x00EEF5FFu, 1);
            draw_text_bold(cx + 12, cy + 232, "\302\373\341\360\340\355 \360\345\346\350\354 \360\340\341\356\362\373 \361 \364\353\345\370\352\350 (\341\345\347 \364\356\360\354\340\362\350\360\356\342\340\355\350\377 \346\270\361\362\352\356\343\356 \344\350\361\352\340).", C_NAVY, 0);
            draw_button(cx + 12, cy + 254, 156, 24, "\315\340\351\362\350 \344\350\361\352\350 HDD/SSD");
        }
        draw_text_bold(cx, cy + 322, g_s98_disk_msg, g_s98_formatted ? C_GREEN : C_NAVY, 0);
        int can_install = !g_s98_fmt_busy && (g_s98_target_idx == 0 || g_s98_fmt_confirm);
        pthread_mutex_unlock(&g_s98_disk_mtx);

        draw_button(rx + 20, btn_y, 108, 28, "< \315\340\347\340\344");
        if (can_install) draw_button(rx + rw - 178, btn_y, 158, 28, "\323\361\362\340\355\356\342\350\362\374 (3 \354\350\355.) >");
        else             draw_w98_disabled_btn(rx + rw - 178, btn_y, 158, 28, "\323\361\362\340\355\356\342\350\362\374 (3 \354\350\355.) >");

    } else if (g_setup_step == 9) {
        /* STEP 8: REAL 3-MINUTE (180s) UNSKIPPABLE WIN98 INSTALLATION! */
        int total_ms = SETUP98_DURATION_SEC * 1000;
        int el = g_setup_elapsed_ms;
        if (el > total_ms) el = total_ms;
        int pct = (el * 100) / total_ms;
        int sec = el / 1000;

        int slide = (sec / 30) % 6;
        draw_bevel_box(cx, cy, cw, 118, 0x000A2B62u, 1);
        const char** slide_ico = (slide == 0) ? W98_ICO_MONITOR :
                                 (slide == 1) ? W98_ICO_DISP :
                                 (slide == 2) ? W98_ICO_CD :
                                 (slide == 3) ? W98_ICO_GLOBE :
                                 (slide == 4) ? W98_ICO_USER : W98_ICO_GEAR;
        draw_w98_icon16(cx + 16, cy + 32, slide_ico, 3);
        draw_text_bold(cx + 78, cy + 16, SETUP_SLIDE_TITLES[slide], C_YELLOW, 0);
        draw_text(cx + 78, cy + 44, SETUP_SLIDE_L1[slide], C_WHITE, 0);
        draw_text(cx + 78, cy + 68, SETUP_SLIDE_L2[slide], 0x00B8DCF8u, 0);
        char sl_n[48]; snprintf(sl_n, sizeof(sl_n), "\321\353\340\351\344 %d / 6", slide + 1);
        draw_text(cx + cw - 86, cy + 94, sl_n, 0x0088B8E0u, 0);

        int ay = cy + 132;
        draw_bevel_box(cx, ay, cw, 92, C_WHITE, 1);
        int phase = (sec < 18) ? 0 : (sec < 118 ? 1 : (sec < 158 ? 2 : 3));

        if (phase == 1) {
            draw_w98_icon16(cx + 24,       ay + 22, W98_ICO_CD, 3);
            draw_w98_icon16(cx + cw - 74,  ay + 22, W98_ICO_MONITOR, 3);
            int span = cw - 150;
            for (int f = 0; f < 3; f++) {
                int t = ((el / 32) + f * 33) % 100;
                int fx0 = cx + 82 + (span * t) / 100;
                int arc = (t < 50) ? t : (100 - t);
                int fy0 = ay + 48 - (arc * 28) / 50;
                for (int r = 0; r < 10; r++) {
                    for (int col = 0; col < 10; col++) {
                        char p = W98_FLY_SHEET[r][col];
                        if (p == '.' || !p) continue;
                        uint32_t c = w98_pal(p);
                        if (c != 0xFF000000u) fill_rect(fx0 + col * 2, fy0 + r * 2, 2, 2, c);
                    }
                }
            }
        } else if (phase == 2) {
            draw_w98_icon16(cx + 24, ay + 22, W98_ICO_GEAR, 3);
            draw_w98_icon16(cx + cw - 74, ay + 22, W98_ICO_DISP, 3);
            int bar_x = cx + 92, bar_w = cw - 184;
            draw_bevel_box(bar_x, ay + 36, bar_w, 20, C_FACE, 1);
            int pos = ((el / 20) % (bar_w - 48));
            fill_hgrad(bar_x + 2 + pos, ay + 38, 44, 16, C_NAVY, C_CYAN);
            draw_text_bold(bar_x + 4, ay + 14, "\316\341\355\340\360\363\346\345\355\350\345 \356\341\356\360\363\344\356\342\340\355\350\377 Plug & Play...", C_NAVY, 0);
        } else {
            draw_w98_icon16(cx + 24, ay + 22, phase == 0 ? W98_ICO_COMP : W98_ICO_DONE, 3);
            draw_text_bold(cx + 88, ay + 26,
                phase == 0 ? "\317\356\344\343\356\362\356\342\352\340 \344\350\361\352\340 C: \350 \357\360\356\342\345\360\352\340 \354\356\344\363\353\345\351 KOS27..."
                           : "\321\356\365\360\340\355\345\355\350\345 \357\340\360\340\354\345\362\360\356\342, \360\345\345\361\362\360\340 \350 \357\360\356\364\350\353\377 \357\356\353\374\347\356\342\340\362\345\353\377...",
                C_NAVY, 0);
            draw_text(cx + 88, ay + 50,
                phase == 0 ? "\317\360\356\342\345\360\352\340 \361\342\356\341\356\344\355\356\343\356 \354\345\361\362\340 \350 \361\362\360\363\352\362\363\360\373 \352\340\362\340\353\356\343\356\342..."
                           : "\307\340\357\350\361\374 C:\\config.ini, \355\340\361\362\360\356\351\352\340 \367\340\361\356\342\356\343\356 \357\356\377\361\340 \350 \347\342\363\352\340...",
                C_MUTED, 0);
        }

        int py = ay + 106;
        char st_line[128];
        if (phase == 0) {
            snprintf(st_line, sizeof(st_line), "\317\356\344\343\356\362\356\342\352\340 \361\350\361\362\345\354\373 \352 \352\356\357\350\360\356\342\340\355\350\376 \364\340\351\353\356\342 (%d%%)...", (sec * 100) / 18);
        } else if (phase == 1) {
            int fidx = ((el - 18000) * 36) / 100000;
            if (fidx < 0) fidx = 0;
            if (fidx > 35) fidx = 35;
            snprintf(st_line, sizeof(st_line), "\312\356\357\350\360\363\345\362\361\377 \364\340\351\353:  %s", SETUP_COPY_FILES[fidx]);
        } else if (phase == 2) {
            int hidx = ((el - 118000) * 8) / 40000;
            if (hidx < 0) hidx = 0;
            if (hidx > 7) hidx = 7;
            snprintf(st_line, sizeof(st_line), "%s", SETUP_HW_STEPS[hidx]);
        } else {
            snprintf(st_line, sizeof(st_line), "\307\340\342\345\360\370\345\355\350\345 \363\361\362\340\355\356\342\352\350 \350 \364\350\355\340\353\374\355\340\377 \356\357\362\350\354\350\347\340\366\350\377 KOS27 v20.5...");
        }
        pthread_mutex_lock(&g_s98_disk_mtx);
        if (g_s98_hdd_dev[0] && g_s98_hdd_prog[0]) {
            snprintf(st_line, sizeof(st_line), "[%.24s] %.84s", g_s98_hdd_dev, g_s98_hdd_prog);
        }
        pthread_mutex_unlock(&g_s98_disk_mtx);
        draw_text_bold(cx, py, st_line, C_INK, 0);

        draw_bevel_box(cx, py + 24, cw, 28, C_WHITE, 1);
        int inner_w = cw - 6;
        int fill_w = (inner_w * pct) / 100;
        for (int bx = 0; bx + 10 <= fill_w; bx += 12) {
            fill_rect(cx + 3 + bx, py + 27, 10, 22, C_NAVY);
        }
        char pct_s[96];
        int rem_s = SETUP98_DURATION_SEC - sec; if (rem_s < 0) rem_s = 0;
        snprintf(pct_s, sizeof(pct_s), "\302\373\357\356\353\355\345\355\356: %d%%   |   \316\361\362\340\353\356\361\374: %d \354\350\355. %02d \361\345\352.",
                 pct, rem_s / 60, rem_s % 60);
        draw_text_bold(cx, py + 60, pct_s, C_NAVY, 0);

        draw_text(rx + 20, btn_y + 6, "\317\356\344\356\346\344\350\362\345 \356\352\356\355\367\340\355\350\377 \363\361\362\340\355\356\342\352\350. \316\362\354\345\355\340 \350 \357\360\356\357\363\361\352 \347\340\341\353\356\352\350\360\356\342\340\355\373.", C_MUTED, 0);
        draw_w98_disabled_btn(rx + rw - 134, btn_y, 114, 28, "\304\340\353\345\345 >");

    } else {
        pthread_mutex_lock(&g_s98_disk_mtx);
        int hdd_fail = (g_s98_hdd_done == -1);
        char hdd_err[128]; snprintf(hdd_err, sizeof(hdd_err), "%.120s", g_s98_hdd_prog);
        pthread_mutex_unlock(&g_s98_disk_mtx);
        draw_w98_icon16(cx, cy, hdd_fail ? W98_ICO_GEAR : W98_ICO_DONE, 3);
        if (hdd_fail) {
            draw_text_bold(cx + 64, cy + 6,  "\323\361\362\340\355\356\342\352\340 \355\340 HDD \347\340\342\345\360\370\350\353\340\361\374 \361 \356\370\350\341\352\356\351!", C_RED, 0);
            draw_text(cx + 64, cy + 28, hdd_err[0] ? hdd_err : "\317\360\356\342\345\360\374\362\345 \344\350\361\352 \350 \357\356\342\362\356\360\350\362\345 \363\361\362\340\355\356\342\352\363 (USB \360\340\341\356\362\340\345\362).", C_BROWN, 0);
        } else {
            draw_text_bold(cx + 64, cy + 6,  "\323\361\362\340\355\356\342\352\340 KOS27 v20.5 \363\361\357\345\370\355\356 \347\340\342\345\360\370\345\355\340!", C_GREEN, 0);
            draw_text(cx + 64, cy + 28, "\302\361\345 \364\340\351\353\373 \361\352\356\357\350\360\356\342\340\355\373, 3D-\344\360\340\351\342\345\360\373 \350 \356\341\356\360\363\344\356\342\340\355\350\345 \355\340\361\362\360\356\345\355\373.", C_INK, 0);
        }

        draw_bevel_box(cx, cy + 68, cw, 210, C_WHITE, 1);
        draw_text_bold(cx + 14, cy + 80, "\310\362\356\343\356\342\340\377 \352\356\355\364\350\343\363\360\340\366\350\377 \361\350\361\362\345\354\373:", C_NAVY, 0);
        char ln1[128], ln2[128], ln3[128], ln4[128], ln5[128];
        snprintf(ln1, sizeof(ln1), "\317\356\353\374\347\356\342\340\362\345\353\374:  %.22s   |   \316\360\343\340\355\350\347\340\366\350\377: %.26s", g_username, g_setup_org);
        snprintf(ln2, sizeof(ln2), "\312\356\354\357\374\376\362\345\360:     %.22s   |   \322\350\357: %.32s", g_setup_pcname, SETUP_TYPE_NAMES[g_setup_type % 4]);
        snprintf(ln3, sizeof(ln3), "\320\345\343\350\356\355:        %.16s   |   \317\356\377\361: %.28s", SETUP_REGIONS[g_setup_region % 4], SETUP_TZ_LABELS[g_setup_tz % 6]);
        { char gi[88]; gpu_info_copy(gi, sizeof(gi)); snprintf(ln4, sizeof(ln4), "\335\352\360\340\355 / 3D:    %dx%d   |   %.44s", g_scr_w, g_scr_h, gi); }
        snprintf(ln5, sizeof(ln5), "\307\342\363\352 / \316\341\356\350:   %s   |   %.24s",
                 g_disp_audio ? "HDMI" : "\315\356\363\362\341\363\352 PCH", WALLPAPER_NAMES[g_wallpaper % 6]);
        draw_text(cx + 14, cy + 108, ln1, C_INK, 0);
        draw_text(cx + 14, cy + 134, ln2, C_INK, 0);
        draw_text(cx + 14, cy + 160, ln3, C_INK, 0);
        draw_text(cx + 14, cy + 186, ln4, C_BLUE, 0);
        draw_text(cx + 14, cy + 212, ln5, C_INK, 0);
        pthread_mutex_lock(&g_s98_disk_mtx);
        int hdd_ok = g_s98_hdd_installed;
        char hdd_d[40]; snprintf(hdd_d, sizeof(hdd_d), "%.36s", g_s98_hdd_dev);
        pthread_mutex_unlock(&g_s98_disk_mtx);
        if (hdd_ok && hdd_d[0]) {
            char hmsg[112]; snprintf(hmsg, sizeof(hmsg), "\316\321 \363\361\362\340\355\356\342\353\345\355\340 \355\340 %s! \302\373\355\374\362\345 \364\353\345\370\352\363 \350 \355\340\346\354\350\362\345 \253\317\345\360\345\347\340\343\360\363\347\350\362\374\273.", hdd_d);
            draw_text_bold(cx + 14, cy + 244, hmsg, C_GREEN, 0);
            draw_button(rx + 20, btn_y, 168, 28, "\317\345\360\345\347\340\343\360\363\347\350\362\374 \317\312");
        } else {
            draw_text_bold(cx + 14, cy + 244, "\315\340\346\354\350\362\345 \253\307\340\357\363\361\362\350\362\374 KOS27\273, \367\362\356\341\373 \356\362\352\360\373\362\374 \360\340\341\356\367\350\351 \361\362\356\353!", C_GREEN, 0);
        }
        draw_button(rx + rw - 178, btn_y, 158, 28, "\307\340\357\363\361\362\350\362\374 KOS27 >");
    }

    draw_cursor();
    fb_present(0);
    fb_stamp_cursor_hw(g_cur_x, g_cur_y);
}

static void setup98_finish_to_desktop(void) {
    if (!setup98_apply_system_settings()) {
        play_sound_async("error");
        g_need_redraw = 1;
        return;
    }
    setup98_music_stop();
    g_in_setup = 0;
    g_setup_started = 0;
    g_fb_full_dirty = 1;
    if (!g_headless && !g_x11_mode) {
        /* Switch seamlessly from /dev/fb0 Setup into live X11 Windowed Desktop! */
        fb_close();
        _exit(43);
    }
    if (g_x11_mode) x11_raise_fullscreen_overlay(0);
    play_sound_async_ex("startup", 1);
    g_need_redraw = 1;
}

static void setup98_handle_click(int mx, int my) {
    int fx, fy, fw, fh, sw;
    setup98_geometry(&fx, &fy, &fw, &fh, &sw);
    int rx = fx + sw + 10, ry = fy + 4, rw = fw - sw - 14, rh = fh - 8;
    int cx = rx + 20, cy = ry + 42, cw = rw - 40;
    int btn_y = ry + rh - 44;
    int sx = fx + 4, sy = fy + 4, sh = fh - 8;

    /* Sidebar Music ON/OFF button works on every step (even during 3-min install!) */
    if (in_rect(mx, my, sx + 10, sy + sh - 96, sw - 20, 26)) {
        setup98_music_toggle();
        return;
    }

    if (g_setup_step == 9) return;

    if (g_setup_step == 0) {
        if (in_rect(mx, my, rx + rw - 134, btn_y, 114, 28)) { g_setup_step = 1; play_sound_async("click"); }
    } else if (g_setup_step == 1) {
        if (in_rect(mx, my, cx, cy + 272, cw, 26)) { g_setup_eula_ok = 1; play_sound_async("click"); }
        else if (in_rect(mx, my, cx, cy + 302, cw, 26)) { g_setup_eula_ok = 0; play_sound_async("click"); }
        else if (in_rect(mx, my, rx + 20, btn_y, 108, 28)) { g_setup_step = 0; play_sound_async("click"); }
        else if (in_rect(mx, my, rx + rw - 134, btn_y, 114, 28)) {
            if (g_setup_eula_ok) { g_setup_step = 2; play_sound_async("click"); }
            else play_sound_async("error");
        }
    } else if (g_setup_step == 2) {
        if (in_rect(mx, my, rx + 20, btn_y, 108, 28)) { g_setup_step = 1; play_sound_async("click"); }
        else if (in_rect(mx, my, rx + rw - 148, btn_y, 128, 28)) {
            if (validate_key_div7(g_key_buf) == 0) {
                g_key_ok = 1; g_key_msg[0] = 0; g_setup_step = 3; play_sound_async("ding");
            } else {
                g_key_ok = 0; strcpy(g_key_msg, "\315\345\342\345\360\355\373\351 \352\353\376\367 \357\360\356\344\363\352\362\340! \302\342\345\344\350\362\345 \367\350\361\353\356, \352\360\340\362\355\356\345 7.");
                play_sound_async("error");
            }
        }
    } else if (g_setup_step == 3) {
        if (in_rect(mx, my, cx, cy + 94, cw, 30))       { g_setup_field = 0; play_sound_async("click"); }
        else if (in_rect(mx, my, cx, cy + 160, cw, 30)) { g_setup_field = 1; play_sound_async("click"); }
        else if (in_rect(mx, my, cx, cy + 226, cw, 30)) { g_setup_field = 2; play_sound_async("click"); }
        else if (in_rect(mx, my, rx + 20, btn_y, 108, 28)) { g_setup_step = 2; g_setup_err[0] = 0; play_sound_async("click"); }
        else if (in_rect(mx, my, rx + rw - 134, btn_y, 114, 28)) {
            if (g_username[0] == 0) { strcpy(g_setup_err, "\302\342\345\344\350\362\345 \350\354\377 \357\356\353\374\347\356\342\340\362\345\353\377!"); play_sound_async("error"); }
            else { g_setup_err[0] = 0; g_setup_step = 4; play_sound_async("click"); }
        }
    } else if (g_setup_step == 4) {
        for (int i = 0; i < 4; i++) {
            if (in_rect(mx, my, cx, cy + 68 + i * 68, cw, 58)) { g_setup_type = i; play_sound_async("click"); }
        }
        if (in_rect(mx, my, rx + 20, btn_y, 108, 28)) { g_setup_step = 3; play_sound_async("click"); }
        else if (in_rect(mx, my, rx + rw - 134, btn_y, 114, 28)) { g_setup_step = 5; play_sound_async("click"); }
    } else if (g_setup_step == 5) {
        if (in_rect(mx, my, cx, cy + 86, cw/2 - 6, 28))            { g_kbd_ru = 1; play_sound_async("click"); }
        else if (in_rect(mx, my, cx + cw/2 + 6, cy + 86, cw/2 - 6, 28)) { g_kbd_ru = 0; play_sound_async("click"); }
        int rw4 = (cw - 18) / 4;
        for (int i = 0; i < 4; i++) if (in_rect(mx, my, cx + i * (rw4 + 6), cy + 148, rw4, 28)) { g_setup_region = i; play_sound_async("click"); }
        int tw2 = (cw - 10) / 2;
        for (int i = 0; i < 6; i++) {
            int bx = cx + (i % 2) * (tw2 + 10), by = cy + 210 + (i / 2) * 34;
            if (in_rect(mx, my, bx, by, tw2, 28)) { g_setup_tz = i; play_sound_async("click"); }
        }
        if (in_rect(mx, my, rx + 20, btn_y, 108, 28)) { g_setup_step = 4; play_sound_async("click"); }
        else if (in_rect(mx, my, rx + rw - 134, btn_y, 114, 28)) { g_setup_step = 6; play_sound_async("click"); }
    } else if (g_setup_step == 6) {
        for (int i = 0; i < 5; i++) {
            if (in_rect(mx, my, cx + 8, cy + 74 + i * 36, cw - 16, 30)) { g_setup_comp[i] = !g_setup_comp[i]; play_sound_async("click"); }
        }
        if (in_rect(mx, my, rx + 20, btn_y, 108, 28)) { g_setup_step = 5; play_sound_async("click"); }
        else if (in_rect(mx, my, rx + rw - 134, btn_y, 114, 28)) { g_setup_step = 7; play_sound_async("click"); }
    } else if (g_setup_step == 7) {
        int wp_w = (cw - 16) / 3;
        for (int i = 0; i < 6; i++) {
            int bx = cx + (i % 3) * (wp_w + 8), by = cy + 82 + (i / 3) * 52;
            if (in_rect(mx, my, bx, by, wp_w, 46)) { g_wallpaper = i; play_sound_async("click"); }
        }
        int ms_w = (cw - 24) / 5;
        for (int i = 0; i < 5; i++) {
            if (in_rect(mx, my, cx + i * (ms_w + 6), cy + 214, ms_w, 26)) { g_mouse_sens = i; play_sound_async("click"); }
        }
        if (in_rect(mx, my, cx, cy + 272, cw/2 - 6, 26))            { g_disp_audio = 0; disp_switch_audio_quick(0); }
        else if (in_rect(mx, my, cx + cw/2 + 6, cy + 272, cw/2 - 6, 26)) { g_disp_audio = 1; disp_switch_audio_quick(1); }
        else if (in_rect(mx, my, rx + 20, btn_y, 108, 28)) { g_setup_step = 6; play_sound_async("click"); }
        else if (in_rect(mx, my, rx + rw - 134, btn_y, 114, 28)) { g_setup_step = 8; inst_scan_disks(); play_sound_async("click"); }
    } else if (g_setup_step == 8) {
        pthread_mutex_lock(&g_inst_mtx);
        int dcnt = g_inst_cnt < 4 ? g_inst_cnt : 4;
        pthread_mutex_unlock(&g_inst_mtx);
        pthread_mutex_lock(&g_s98_disk_mtx);
        if (g_s98_target_idx > dcnt) { g_s98_target_idx = 0; g_s98_fmt_confirm = 0; g_s98_formatted = 0; }
        int fmt_busy = g_s98_fmt_busy;
        int cur_tgt  = g_s98_target_idx;
        int cur_cfm  = g_s98_fmt_confirm;
        pthread_mutex_unlock(&g_s98_disk_mtx);
        if (fmt_busy) return;

        if (in_rect(mx, my, cx + 4, cy + 68, cw - 8, 24)) {
            pthread_mutex_lock(&g_s98_disk_mtx);
            g_s98_target_idx = 0; g_s98_fmt_confirm = 0; g_s98_formatted = 0;
            pthread_mutex_unlock(&g_s98_disk_mtx);
            play_sound_async("click");
        }
        for (int i = 0; i < dcnt; i++) {
            if (in_rect(mx, my, cx + 4, cy + 96 + i * 28, cw - 8, 24)) {
                pthread_mutex_lock(&g_s98_disk_mtx);
                if (g_s98_target_idx != i + 1) { g_s98_target_idx = i + 1; g_s98_fmt_confirm = 0; g_s98_formatted = 0; }
                pthread_mutex_unlock(&g_s98_disk_mtx);
                play_sound_async("click");
            }
        }
        if (cur_tgt > 0) {
            if (in_rect(mx, my, cx + 8, cy + 246, cw - 16, 26)) {
                pthread_mutex_lock(&g_s98_disk_mtx); g_s98_fmt_confirm = !g_s98_fmt_confirm; pthread_mutex_unlock(&g_s98_disk_mtx);
                play_sound_async("click");
            } else if (in_rect(mx, my, cx + 12, cy + 278, 206, 26)) {
                setup98_start_format();
            } else if (in_rect(mx, my, cx + 228, cy + 278, 146, 26)) {
                inst_scan_disks(); play_sound_async("click");
            }
        } else if (in_rect(mx, my, cx + 12, cy + 254, 156, 24)) {
            inst_scan_disks(); play_sound_async("click");
        }
        if (in_rect(mx, my, rx + 20, btn_y, 108, 28)) { g_setup_step = 7; play_sound_async("click"); }
        else if (in_rect(mx, my, rx + rw - 178, btn_y, 158, 28)) {
            if (cur_tgt == 0 || cur_cfm) setup98_begin_install();
            else play_sound_async("error");
        }
    } else if (g_setup_step == 10) {
        pthread_mutex_lock(&g_s98_disk_mtx);
        int hdd_ok = g_s98_hdd_installed;
        pthread_mutex_unlock(&g_s98_disk_mtx);
        if (hdd_ok && in_rect(mx, my, rx + 20, btn_y, 168, 28)) { setup98_music_stop(); do_reboot(); return; }
        if (in_rect(mx, my, rx + rw - 178, btn_y, 158, 28)) { setup98_finish_to_desktop(); }
    }
    g_need_redraw = 1;
}

static void setup98_handle_key(int code, uint8_t ch) {
    if (g_setup_step == 9) return;

    if (g_setup_step == 0) {
        if (ch == '\n') { g_setup_step = 1; play_sound_async("click"); }
    } else if (g_setup_step == 1) {
        if (ch == ' ') { g_setup_eula_ok = !g_setup_eula_ok; play_sound_async("click"); }
        else if (ch == '\n' && g_setup_eula_ok) { g_setup_step = 2; play_sound_async("click"); }
    } else if (g_setup_step == 2) {
        size_t l = strlen(g_key_buf);
        if (ch == '\n') {
            if (validate_key_div7(g_key_buf) == 0) { g_key_ok = 1; g_key_msg[0] = 0; g_setup_step = 3; play_sound_async("ding"); }
            else { g_key_ok = 0; strcpy(g_key_msg, "\315\345\342\345\360\355\373\351 \352\353\376\367 \357\360\356\344\363\352\362\340! \302\342\345\344\350\362\345 \367\350\361\353\356, \352\360\340\362\355\356\345 7."); play_sound_async("error"); }
        } else if (ch == '\b' && l > 0) g_key_buf[l - 1] = 0;
        else if (((ch >= '0' && ch <= '9') || ch == '-') && l < 18) { g_key_buf[l] = (char)ch; g_key_buf[l + 1] = 0; }
    } else if (g_setup_step == 3) {
        if (code == KEY_TAB || ch == '\t' || code == KEY_DOWN) { g_setup_field = (g_setup_field + 1) % 3; play_sound_async("click"); }
        else if (code == KEY_UP) { g_setup_field = (g_setup_field + 2) % 3; play_sound_async("click"); }
        else if (ch == '\n') {
            if (g_setup_field < 2) { g_setup_field++; play_sound_async("click"); }
            else if (g_username[0]) { g_setup_err[0] = 0; g_setup_step = 4; play_sound_async("click"); }
            else { strcpy(g_setup_err, "\302\342\345\344\350\362\345 \350\354\377 \357\356\353\374\347\356\342\340\362\345\353\377!"); play_sound_async("error"); }
        } else {
            char* buf = (g_setup_field == 0) ? g_username : ((g_setup_field == 1) ? g_setup_org : g_setup_pcname);
            size_t maxl = (g_setup_field == 0) ? 20 : ((g_setup_field == 1) ? 32 : 20);
            size_t l = strlen(buf);
            if (ch == '\b' && l > 0) buf[l - 1] = 0;
            else if (ch >= 32 && l < maxl) { buf[l] = (char)ch; buf[l + 1] = 0; }
        }
    } else if (g_setup_step == 4) {
        if (code == KEY_UP && g_setup_type > 0) g_setup_type--;
        else if (code == KEY_DOWN && g_setup_type < 3) g_setup_type++;
        else if (ch == '\n') { g_setup_step = 5; play_sound_async("click"); }
    } else if (g_setup_step == 5) {
        if (ch == '\n') { g_setup_step = 6; play_sound_async("click"); }
    } else if (g_setup_step == 6) {
        if (ch == '\n') { g_setup_step = 7; play_sound_async("click"); }
    } else if (g_setup_step == 7) {
        if (ch == '\n') { g_setup_step = 8; inst_scan_disks(); play_sound_async("click"); }
    } else if (g_setup_step == 8) {
        pthread_mutex_lock(&g_inst_mtx);
        int dcnt = g_inst_cnt < 4 ? g_inst_cnt : 4;
        pthread_mutex_unlock(&g_inst_mtx);
        pthread_mutex_lock(&g_s98_disk_mtx);
        int busy_f = g_s98_fmt_busy;
        if (!busy_f) {
            if (code == KEY_UP && g_s98_target_idx > 0) { g_s98_target_idx--; g_s98_fmt_confirm = 0; g_s98_formatted = 0; play_sound_async("click"); }
            else if (code == KEY_DOWN && g_s98_target_idx < dcnt) { g_s98_target_idx++; g_s98_fmt_confirm = 0; g_s98_formatted = 0; play_sound_async("click"); }
            else if (ch == ' ' && g_s98_target_idx > 0) { g_s98_fmt_confirm = !g_s98_fmt_confirm; play_sound_async("click"); }
        }
        int k_can = !busy_f && (g_s98_target_idx == 0 || g_s98_fmt_confirm);
        pthread_mutex_unlock(&g_s98_disk_mtx);
        if (ch == '\n' && k_can) setup98_begin_install();
    } else if (g_setup_step == 10) {
        if (ch == '\n') { setup98_finish_to_desktop(); }
    }
    g_need_redraw = 1;
}

#endif
