
#ifndef KOS27_VPN_H
#define KOS27_VPN_H

static pthread_mutex_t g_vpn_mtx = PTHREAD_MUTEX_INITIALIZER;
static char g_vpn_link[512]   = "";
static int  g_vpn_connected   = 0;
static int  g_vpn_busy        = 0;
static unsigned g_vpn_gen     = 0;
static char g_vpn_info[80]    = "\316\362\352\353\376\367\345\355\356";
static char g_vpn_status[112] = "\302\361\362\340\342\374\362\345 \361\361\373\353\352\363 (vless://, vmess://, trojan://, ss://, hy2:// \350\353\350 \357\356\344\357\350\361\352\363)";
static char g_vpn_ip[48]      = "";

static void vpn_load_saved_link(void) {
    char p[160]; snprintf(p, sizeof(p), "%s/vpn.txt", KOS_DRIVE_C);
    FILE* f = fopen(p, "r"); if (!f) return;
    char buf[512] = {0};
    if (fgets(buf, sizeof(buf), f)) {
        size_t l = strlen(buf);
        while (l > 0 && (buf[l-1]=='\n'||buf[l-1]=='\r'||buf[l-1]==' ')) buf[--l]=0;
        if (l > 5) {
            pthread_mutex_lock(&g_vpn_mtx);
            snprintf(g_vpn_link, sizeof(g_vpn_link), "%.500s", buf);
            pthread_mutex_unlock(&g_vpn_mtx);
        }
    }
    fclose(f);
}

static void vpn_save_link_to_c(const char* link) {
    char p[160], tp[180]; snprintf(p, sizeof(p), "%s/vpn.txt", KOS_DRIVE_C); snprintf(tp, sizeof(tp), "%s.tmp", p);
    int fd = open(tp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return;
    FILE* f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(tp); return; }
    int w_ok = (fprintf(f, "%s\n", link) > 0);
    int fl = fflush(f);
    int sy = (w_ok && fl == 0) ? fdatasync(fileno(f)) : -1;
    int cl = fclose(f);
    if (!w_ok || fl != 0 || sy != 0 || cl != 0 || rename(tp, p) != 0) unlink(tp);
}

typedef struct { char link[512]; unsigned gen; } VpnConnArgs;
static void* vpn_connect_thread(void* varg) {
    VpnConnArgs* va = (VpnConnArgs*)varg;
    char* link = va->link;
    unsigned my_gen = va->gen;
    if (g_headless) {
        usleep(20000);
        pthread_mutex_lock(&g_vpn_mtx);
        g_vpn_connected = 1; g_vpn_busy = 0;
        strcpy(g_vpn_info, "VLESS (nl.example.com:443)");
        strcpy(g_vpn_status, "VPN \357\356\344\352\353\376\367\270\355: \342\345\361\374 \362\360\340\364\350\352 \347\340\371\350\371\270\355 (TUN + Proxy)");
        strcpy(g_vpn_ip, "185.199.108.153");
        kos_request_redraw();
        pthread_mutex_unlock(&g_vpn_mtx);
        free(va);
        return NULL;
    }
    vpn_save_link_to_c(link);
    int pfd[2]; char out[256] = {0};
    if (pipe2(pfd, O_CLOEXEC) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            close(pfd[0]); dup2(pfd[1], 1); dup2(pfd[1], 2); close(pfd[1]);
            execlp("python3", "python3", "/usr/local/bin/kos27-vpn.py", "connect", link, (char*)NULL);
            _exit(127);
        } else if (pid > 0) {
            close(pfd[1]);
            ssize_t n = read(pfd[0], out, sizeof(out) - 1);
            if (n > 0) out[n] = 0;
            close(pfd[0]);
            int st = 0; waitpid(pid, &st, 0);
        }
    }
    free(va);
    size_t l = strlen(out); while (l > 0 && (out[l-1]=='\n'||out[l-1]=='\r')) out[--l] = 0;
    char out_cp[256]; utf8_to_cp1251(out, out_cp, sizeof(out_cp));

    pthread_mutex_lock(&g_vpn_mtx);
    if (my_gen != g_vpn_gen) { g_vpn_busy = 0; pthread_mutex_unlock(&g_vpn_mtx); return NULL; }
    if (strncmp(out_cp, "OK|", 3) == 0) {
        g_vpn_connected = 1;
        snprintf(g_vpn_info, sizeof(g_vpn_info), "%.76s", out_cp + 3);
        snprintf(g_vpn_status, sizeof(g_vpn_status), "\317\356\344\352\353\376\367\345\355\356: %.76s", out_cp + 3);
        play_sound_async("connect");
    } else {
        g_vpn_connected = 0;
        strcpy(g_vpn_info, "\316\362\352\353\376\367\345\355\356");
        const char* msg = (strncmp(out_cp, "ERR|", 4) == 0) ? (out_cp + 4) : (out_cp[0] ? out_cp : "\316\370\350\341\352\340 \357\356\344\352\353\376\367\345\355\350\377 VPN");
        snprintf(g_vpn_status, sizeof(g_vpn_status), "\316\370\350\341\352\340: %.96s", msg);
        play_sound_async("error");
    }
    int is_conn = g_vpn_connected;
    g_vpn_busy = 0;
    pthread_mutex_unlock(&g_vpn_mtx);
    kos_request_redraw();

    /* Query external IP if connected */
    if (is_conn) {
        FILE* fp = popen("curl -s --max-time 6 https://api.ipify.org 2>/dev/null", "re");
        char ipb[48] = {0};
        if (fp) { if (fgets(ipb, sizeof(ipb), fp)) { size_t il = strlen(ipb); while (il>0&&(ipb[il-1]=='\n'||ipb[il-1]=='\r')) ipb[--il]=0; } pclose(fp); }
        if (ipb[0]) {
            pthread_mutex_lock(&g_vpn_mtx);
            if (my_gen == g_vpn_gen && g_vpn_connected) {
                snprintf(g_vpn_ip, sizeof(g_vpn_ip), "%.44s", ipb);
                kos_request_redraw();
            }
            pthread_mutex_unlock(&g_vpn_mtx);
        }
    }
    return NULL;
}

static void vpn_start_connect(void) {
    pthread_mutex_lock(&g_vpn_mtx);
    if (g_vpn_busy) { pthread_mutex_unlock(&g_vpn_mtx); return; }
    if (g_vpn_link[0] == 0) { strcpy(g_vpn_status, "\302\361\362\340\342\374\362\345 \361\361\373\353\352\363 VPN (Ctrl+V) \350\353\350 \347\340\357\350\370\350\362\345 \342 C:\\vpn.txt"); pthread_mutex_unlock(&g_vpn_mtx); play_sound_async("error"); return; }
    VpnConnArgs* va = (VpnConnArgs*)calloc(1, sizeof(VpnConnArgs));
    if (!va) { pthread_mutex_unlock(&g_vpn_mtx); return; }
    g_vpn_busy = 1; g_vpn_gen++; strcpy(g_vpn_status, "\317\356\344\352\353\376\367\345\355\350\345 VPN (sing-box)..."); g_vpn_ip[0] = 0;
    snprintf(va->link, sizeof(va->link), "%.508s", g_vpn_link);
    va->gen = g_vpn_gen;
    pthread_mutex_unlock(&g_vpn_mtx);
    pthread_t th;
    if (pthread_create(&th, NULL, vpn_connect_thread, va) == 0) pthread_detach(th);
    else { free(va); pthread_mutex_lock(&g_vpn_mtx); g_vpn_busy = 0; pthread_mutex_unlock(&g_vpn_mtx); }
}

static void vpn_disconnect_ex(int silent) {
    if (!g_headless) {
        char* av[] = {"python3", "/usr/local/bin/kos27-vpn.py", "disconnect", NULL};
        spawn_detached(av);
    }
    pthread_mutex_lock(&g_vpn_mtx);
    g_vpn_gen++;
    g_vpn_connected = 0; g_vpn_busy = 0; g_vpn_ip[0] = 0;
    strcpy(g_vpn_info, "\316\362\352\353\376\367\345\355\356");
    strcpy(g_vpn_status, "VPN \356\362\352\353\376\367\270\355.");
    kos_request_redraw();
    pthread_mutex_unlock(&g_vpn_mtx);
    if (!silent) play_sound_async("click");
}
static void vpn_disconnect(void) { vpn_disconnect_ex(0); }

#endif
