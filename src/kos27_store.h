#ifndef KOS27_STORE_H
#define KOS27_STORE_H

#define STORE_MAX 12
typedef struct {
    char pkg[40];
    char title[48];
    char bin[36];
    char desc[72];
    int  installed;
} StoreItem;

static pthread_mutex_t g_store_mtx = PTHREAD_MUTEX_INITIALIZER;
static StoreItem g_store_items[STORE_MAX];
static int  g_store_cnt    = 0;
static int  g_store_sel    = 0;
static int  g_store_scroll = 0;
static int  g_store_busy   = 0;
static char g_store_deb_path[280] = "";
static char g_store_status[144]   = "\302\373\341\345\360\350\362\345 \357\360\356\343\360\340\354\354\363, .deb-\364\340\351\353 \350\353\350 \355\340\346\354\350\362\345 \253\316\341\355\356\342\350\362\374 \316\321\273.";

static void* store_list_thread(void* arg) {
    int keep_st = (arg != NULL);
    StoreItem tmp[STORE_MAX];
    memset(tmp, 0, sizeof(tmp));
    int cnt = 0;

    if (g_headless) {
        cnt = 4;
        strcpy(tmp[0].pkg, "telegram-desktop"); strcpy(tmp[0].title, "Telegram Desktop"); strcpy(tmp[0].bin, "telegram-desktop"); strcpy(tmp[0].desc, "\314\345\361\361\345\355\344\346\345\360 Telegram (\356\364\350\366\350\340\353\374\355\373\351)"); tmp[0].installed = 0;
        strcpy(tmp[1].pkg, "vlc");              strcpy(tmp[1].title, "VLC Media Player"); strcpy(tmp[1].bin, "vlc");              strcpy(tmp[1].desc, "\302\361\345\377\344\355\373\351 \342\350\344\345\356\357\353\345\345\360 \350 IPTV");       tmp[1].installed = 1;
        strcpy(tmp[2].pkg, "gimp");             strcpy(tmp[2].title, "GIMP (\303\360\340\364\350\352\340)"); strcpy(tmp[2].bin, "gimp");          strcpy(tmp[2].desc, "\320\345\344\340\352\362\356\360 \364\356\362\356 \350 \350\347\356\341\360\340\346\345\355\350\351");      tmp[2].installed = 0;
        strcpy(tmp[3].pkg, "libreoffice-writer"); strcpy(tmp[3].title, "LibreOffice Writer"); strcpy(tmp[3].bin, "lowriter");     strcpy(tmp[3].desc, "\320\345\344\340\352\362\356\360 \344\356\352\363\354\345\355\362\356\342 Word (.docx)"); tmp[3].installed = 0;
    } else {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_WRONLY | O_CLOEXEC);
                if (dn >= 0) { dup2(dn, 2); close(dn); }
                execl("/usr/local/bin/kos27-pkg.sh", "kos27-pkg.sh", "list", (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) {
                    char ln[320];
                    while (fgets(ln, sizeof(ln), fp) && cnt < STORE_MAX) {
                        size_t l = strlen(ln);
                        while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l] = 0;
                        if (strncmp(ln, "PKG|", 4) != 0) continue;
                        char* p1 = strchr(ln + 4, '|'); if (!p1) continue; *p1++ = 0;
                        char* p2 = strchr(p1, '|');     if (!p2) continue; *p2++ = 0;
                        char* p3 = strchr(p2, '|');     if (!p3) continue; *p3++ = 0;
                        char* p4 = strchr(p3, '|');     if (!p4) continue; *p4++ = 0;
                        StoreItem* it = &tmp[cnt++];
                        snprintf(it->pkg, sizeof(it->pkg), "%.38s", ln + 4);
                        utf8_to_cp1251(p1, it->title, (int)sizeof(it->title));
                        snprintf(it->bin, sizeof(it->bin), "%.34s", p2);
                        it->installed = atoi(p3) ? 1 : 0;
                        utf8_to_cp1251(p4, it->desc, (int)sizeof(it->desc));
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0; waitpid(pid, &st, 0);
            } else { close(pfd[0]); close(pfd[1]); }
        }
    }

    pthread_mutex_lock(&g_store_mtx);
    memcpy(g_store_items, tmp, sizeof(tmp));
    g_store_cnt = cnt;
    if (g_store_sel >= cnt) g_store_sel = 0;
    if (!keep_st) strcpy(g_store_status, "\312\340\362\340\353\356\343 \356\341\355\356\342\353\270\355. \304\342\356\351\355\356\351 \352\353\350\352 \357\356 .deb \362\356\346\345 \361\362\340\342\350\362 \357\340\352\345\362!");
    g_store_busy = 0;
    pthread_mutex_unlock(&g_store_mtx);
    kos_request_redraw();
    return NULL;
}

static void store_refresh_ex(int keep_st) {
    pthread_mutex_lock(&g_store_mtx);
    if (g_store_busy) { pthread_mutex_unlock(&g_store_mtx); return; }
    g_store_busy = 1;
    pthread_mutex_unlock(&g_store_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, store_list_thread, keep_st ? (void*)1 : NULL) == 0) pthread_detach(th);
    else { pthread_mutex_lock(&g_store_mtx); g_store_busy = 0; pthread_mutex_unlock(&g_store_mtx); }
}

static void store_refresh(void) { store_refresh_ex(0); }

typedef struct { char cmd[24]; char arg[280]; } StoreActArgs;

static void* store_act_thread(void* varg) {
    StoreActArgs* a = (StoreActArgs*)varg;
    char last[256] = "";
    int ok = 0;

    if (g_headless) {
        usleep(30000);
        ok = 1;
        snprintf(last, sizeof(last), "OK|\316\357\345\360\340\366\350\377 \342\373\357\356\353\355\345\355\340: %.24s", a->cmd);
    } else {
        int pfd[2];
        if (pipe2(pfd, O_CLOEXEC) == 0) {
            pid_t pid = fork();
            if (pid == 0) {
                close(pfd[0]); dup2(pfd[1], 1); close(pfd[1]);
                int dn = open("/dev/null", O_WRONLY | O_CLOEXEC);
                if (dn >= 0) { dup2(dn, 2); close(dn); }
                if (a->arg[0]) execl("/usr/local/bin/kos27-pkg.sh", "kos27-pkg.sh", a->cmd, a->arg, (char*)NULL);
                else           execl("/usr/local/bin/kos27-pkg.sh", "kos27-pkg.sh", a->cmd, (char*)NULL);
                _exit(127);
            } else if (pid > 0) {
                close(pfd[1]);
                FILE* fp = fdopen(pfd[0], "r");
                if (fp) {
                    char ln[256];
                    while (fgets(ln, sizeof(ln), fp)) {
                        size_t l = strlen(ln);
                        while (l > 0 && (ln[l-1]=='\n'||ln[l-1]=='\r')) ln[--l] = 0;
                        if (strncmp(ln, "PROG|", 5) == 0) {
                            char pcp[144]; utf8_to_cp1251(ln + 5, pcp, (int)sizeof(pcp));
                            pthread_mutex_lock(&g_store_mtx);
                            snprintf(g_store_status, sizeof(g_store_status), "%.140s", pcp);
                            pthread_mutex_unlock(&g_store_mtx);
                            kos_request_redraw();
                        } else if (ln[0]) {
                            snprintf(last, sizeof(last), "%.250s", ln);
                        }
                    }
                    fclose(fp);
                } else close(pfd[0]);
                int st = 0;
                if (waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) ok = 1;
            } else { close(pfd[0]); close(pfd[1]); }
        }
    }
    free(a);

    const char* raw = last;
    if (strncmp(last, "OK|", 3) == 0) { raw = last + 3; ok = 1; }
    else if (strncmp(last, "ERR|", 4) == 0) { raw = last + 4; ok = 0; }
    char mcp[144];
    if (raw[0]) utf8_to_cp1251(raw, mcp, (int)sizeof(mcp));
    else strcpy(mcp, ok ? "\323\361\362\340\355\356\342\352\340/\356\341\355\356\342\353\345\355\350\345 \347\340\342\345\360\370\345\355\356!" : "\316\370\350\341\352\340 \356\357\345\360\340\366\350\350 \354\340\343\340\347\350\355\340 \357\360\356\343\360\340\354\354.");

    pthread_mutex_lock(&g_store_mtx);
    snprintf(g_store_status, sizeof(g_store_status), "%.140s", mcp);
    g_store_busy = 0;
    pthread_mutex_unlock(&g_store_mtx);
    show_toast(mcp, 4);
    play_sound_async(ok ? "ding" : "error");
    kos_request_redraw();
    if (!g_headless) store_refresh_ex(1);
    return NULL;
}

static void store_run_action(const char* cmd, const char* arg, const char* wait_msg) {
    pthread_mutex_lock(&g_store_mtx);
    if (g_store_busy) { pthread_mutex_unlock(&g_store_mtx); return; }
    StoreActArgs* a = (StoreActArgs*)calloc(1, sizeof(StoreActArgs));
    if (!a) { pthread_mutex_unlock(&g_store_mtx); return; }
    snprintf(a->cmd, sizeof(a->cmd), "%.22s", cmd);
    if (arg && arg[0]) snprintf(a->arg, sizeof(a->arg), "%.276s", arg);
    g_store_busy = 1;
    snprintf(g_store_status, sizeof(g_store_status), "%.140s", wait_msg ? wait_msg : "\302\373\357\356\353\355\345\355\350\345...");
    pthread_mutex_unlock(&g_store_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, store_act_thread, a) == 0) pthread_detach(th);
    else { free(a); pthread_mutex_lock(&g_store_mtx); g_store_busy = 0; pthread_mutex_unlock(&g_store_mtx); }
    kos_request_redraw();
}

static void store_install_deb_path(const char* full_path) {
    if (!full_path || !full_path[0]) return;
    pthread_mutex_lock(&g_store_mtx);
    snprintf(g_store_deb_path, sizeof(g_store_deb_path), "%.276s", full_path);
    pthread_mutex_unlock(&g_store_mtx);
    store_run_action("install-deb", full_path, "\323\361\362\340\355\356\342\352\340 \361\352\340\367\340\355\355\356\343\356 .deb \357\340\352\345\362\340...");
}

static void store_install_found_deb(void) {
    if (g_headless) { store_install_deb_path("/tmp/demo.deb"); return; }
    char found[280] = "";
    FILE* fp = popen("/usr/local/bin/kos27-pkg.sh find-deb 2>/dev/null", "re");
    if (fp) {
        if (fgets(found, sizeof(found), fp)) {
            size_t l = strlen(found);
            while (l > 0 && (found[l-1]=='\n'||found[l-1]=='\r')) found[--l] = 0;
        }
        pclose(fp);
    }
    if (found[0]) {
        store_install_deb_path(found);
    } else {
        pthread_mutex_lock(&g_store_mtx);
        strcpy(g_store_status, "\315\345 \355\340\351\344\345\355 .deb \364\340\351\353 \342 C:\\\\Zagruzki \350\353\350 \355\340 \360\340\341\356\367\345\354 \361\362\356\353\345.");
        pthread_mutex_unlock(&g_store_mtx);
        play_sound_async("error");
        kos_request_redraw();
    }
}

#endif
