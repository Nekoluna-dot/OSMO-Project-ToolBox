/* App logic: card actions + device backends (WiFi scripts, backlight sysfs).
 * No LVGL widgets here; the UI calls into this and polls the exposed state. */
#define _GNU_SOURCE
#include "logic.h"
#include "ui.h"
#include "lvgl_port.h"
#include <dirent.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#define SC          "/mnt/media_rw/emulated/StoryCam"
#define CFG_PATH    SC "/desktop-settings.cfg"
#define AI_SH       SC "/ai-chat.sh"
#define AI_PROMPT   "/tmp/ai.prompt"
#define SCAN_OUT    "/tmp/wifi-scan.out"
#define CONN_OUT    "/tmp/wifi-conn.out"
#define BL_ROOT     "/sys/class/backlight"
#define BL_MIN      8            /* never write 0: that is a black screen */
#define BL_FALLBACK 140          /* visible value handed back to the stock UI */
#define BL_SETTLE_MS 15000       /* re-assert the wanted value this long after start */
#define BL_SETTLE_STEP_MS 500
#define WIFI_MAXNET 16
#define SCAN_TIMEOUT_MS 35000
#define CONN_TIMEOUT_MS 50000

int g_run = 1;
int g_restore = 0;
static int exited_by_user;
static pid_t sess;
static int resume_pending;
static int ac_sec = 30;         /* auto screen-off timeout in seconds, 0 = disabled */
static int screen_off;          /* backlight blanked by the timeout */
static int vol_cfg = -1;        /* volume from the cfg file, applied at init */
static int vol_pct = -1;        /* current ALSA Master volume, -1 = unknown */
static uint32_t vol_reassert_at; /* next periodic volume re-assert */

/* ---- AI settings (persisted in the same cfg file) ---- */
static char ai_base[AI_BASE_MAX] = "https://api.openai.com/v1";
static char ai_key[AI_KEY_MAX];
static char ai_model[AI_MODEL_MAX] = "gpt-4o-mini";
static int  ai_effort_v = AI_EFFORT_MED;
static int  ai_stream_v = 1;
static void restore_stock(void);

/* ============================ WiFi ============================ */
static struct wifistate {
    int ws;
    uint32_t t0;
    int nnet;
    struct wifi_net nets[WIFI_MAXNET];
    char status[96];
    unsigned ver;
} W;

static char ev_msg[128];        /* one pending UI message (toast) */

static void post_event(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(ev_msg, sizeof ev_msg, fmt, ap);
    va_end(ap);
}

int logic_take_event(char *out, size_t n)
{
    if (!ev_msg[0]) return 0;
    snprintf(out, n, "%s", ev_msg);
    ev_msg[0] = 0;
    return 1;
}

static void read_first_line(const char *path, char *out, size_t n)
{
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (!fgets(out, (int)n, f)) out[0] = 0;
    fclose(f);
    out[strcspn(out, "\r\n")] = 0;
}

/* Run one of the $SC backend scripts. The child is reaped by logic_poll(). */
static void spawn_script(const char *name, const char *a1, const char *a2)
{
    char path[160];
    snprintf(path, sizeof path, SC "/%s", name);
    pid_t pid = fork();
    if (pid != 0) return;
    if (a1 && a2)   execl(path, path, a1, a2, (char *)NULL);
    else if (a1)    execl(path, path, a1, (char *)NULL);
    else            execl(path, path, (char *)NULL);
    _exit(127);
}

void logic_wifi_status_refresh(void)
{
    char line[128];
    line[0] = 0;
    FILE *p = popen("sh " SC "/wifi-status.sh", "r");
    if (p) {
        if (!fgets(line, sizeof line, p)) line[0] = 0;
        pclose(p);
    }
    line[strcspn(line, "\r\n")] = 0;
    if (!line[0] || !strncmp(line, "DOWN", 4))
        snprintf(W.status, sizeof W.status, "未连接");
    else if (!strncmp(line, "UP ", 3))
        snprintf(W.status, sizeof W.status, "已连接 %s", line + 3);
    else
        snprintf(W.status, sizeof W.status, "%s", line);
    W.ver++;
}

/* /tmp/wifi-scan.out: header "OK n" then "SSID|dBm|SEC" lines. */
static void wifi_read_scan(void)
{
    W.nnet = 0;
    FILE *f = fopen(SCAN_OUT, "r");
    if (!f) return;
    char line[192];
    if (!fgets(line, sizeof line, f)) { fclose(f); return; }
    while (W.nnet < WIFI_MAXNET && fgets(line, sizeof line, f)) {
        char *p1 = strchr(line, '|');
        char *p2 = p1 ? strchr(p1 + 1, '|') : NULL;
        if (!p1 || !p2) continue;
        *p1 = 0;
        *p2 = 0;
        if (!line[0] || (unsigned char)line[0] < 0x20) continue;   /* hidden SSID */
        snprintf(W.nets[W.nnet].ssid, sizeof W.nets[0].ssid, "%s", line);
        W.nets[W.nnet].dbm = atoi(p1 + 1);
        snprintf(W.nets[W.nnet].sec, sizeof W.nets[0].sec, "%s", p2 + 1);
        W.nets[W.nnet].sec[strcspn(W.nets[W.nnet].sec, "\r\n")] = 0;
        W.nnet++;
    }
    fclose(f);
    W.ver++;
}

/* ---------- saved WiFi passwords ----------
 * wifi-connect.sh keeps its wpa config in /tmp, so a password typed once is
 * lost on reboot.  Keep our own copy (ssid<TAB>psk) so the network list can
 * reconnect without asking again. */
#define WIFI_PSK    SC "/wifi-psk.cfg"
static char wifi_pend_ssid[64];
static char wifi_pend_psk[128];

int logic_wifi_psk(const char *ssid, char *out, size_t n)
{
    if (!ssid || !*ssid) return 0;
    FILE *f = fopen(WIFI_PSK, "r");
    if (!f) return 0;
    char line[320];
    int found = 0;
    while (fgets(line, sizeof line, f)) {
        char *tab = strchr(line, '\t');
        if (!tab) continue;
        *tab = 0;
        line[strcspn(line, "\r\n")] = 0;
        if (strcmp(line, ssid) != 0) continue;
        char *v = tab + 1;
        size_t m = strcspn(v, "\r\n");
        if (out && n) {
            if (m >= n) m = n - 1;
            memcpy(out, v, m);
            out[m] = 0;
        }
        found = 1;
        break;
    }
    fclose(f);
    return found;
}

static void wifi_psk_save(const char *ssid, const char *psk)
{
    if (!ssid || !*ssid) return;
    char tmp[320];
    snprintf(tmp, sizeof tmp, "%s.tmp", WIFI_PSK);
    FILE *in = fopen(WIFI_PSK, "r");
    FILE *out = fopen(tmp, "w");
    if (!out) { if (in) fclose(in); return; }
    if (in) {
        char line[320];
        while (fgets(line, sizeof line, in)) {
            char copy[320];
            snprintf(copy, sizeof copy, "%s", line);
            char *tab = strchr(copy, '\t');
            if (tab) *tab = 0;
            copy[strcspn(copy, "\r\n")] = 0;
            if (strcmp(copy, ssid) == 0) continue;      /* replaced below */
            fputs(line, out);
        }
        fclose(in);
    }
    fprintf(out, "%s\t%s\n", ssid, psk ? psk : "");
    fclose(out);
    rename(tmp, WIFI_PSK);
}

/* ---------- WiFi radio switch ----------
 * rfkill is the clean way to turn the radio on/off: it does not disturb the
 * stock wpa_supplicant, and its state survives a reboot. */
int logic_wifi_radio(void)
{
    FILE *f = popen("rfkill list wlan 2>/dev/null | grep -c 'Soft blocked: yes'", "r");
    if (!f) return 1;
    char b[16] = { 0 };
    if (!fgets(b, sizeof b, f)) b[0] = '0';
    pclose(f);
    return (atoi(b) > 0) ? 0 : 1;        /* 1 = radio on */
}

void logic_wifi_radio_set(int on)
{
    if (system(on ? "rfkill unblock wlan 2>/dev/null" : "rfkill block wlan 2>/dev/null") < 0) {
        /* best effort */
    }
}

void logic_wifi_psk_forget(const char *ssid)
{
    if (!ssid || !*ssid) return;
    char tmp[320];
    snprintf(tmp, sizeof tmp, "%s.tmp", WIFI_PSK);
    FILE *in = fopen(WIFI_PSK, "r");
    FILE *out = fopen(tmp, "w");
    if (!out) { if (in) fclose(in); return; }
    if (in) {
        char line[320];
        while (fgets(line, sizeof line, in)) {
            char copy[320];
            snprintf(copy, sizeof copy, "%s", line);
            char *tab = strchr(copy, '\t');
            if (tab) *tab = 0;
            copy[strcspn(copy, "\r\n")] = 0;
            if (strcmp(copy, ssid) == 0) continue;      /* dropped */
            fputs(line, out);
        }
        fclose(in);
    }
    fclose(out);
    rename(tmp, WIFI_PSK);
}

/* ---------- link details for the info page ---------- */
static void rd_cmd(const char *cmd, char *out, size_t n)
{
    if (!out || !n) return;
    out[0] = 0;
    FILE *f = popen(cmd, "r");
    if (!f) return;
    if (!fgets(out, (int)n, f)) out[0] = 0;
    pclose(f);
    out[strcspn(out, "\r\n")] = 0;
}

void logic_wifi_link_info(char *ip, size_t nip, char *gw, size_t ngw,
                          char *mac, size_t nmac, char *freq, size_t nf)
{
    rd_cmd("ip -4 -o addr show wlan0 2>/dev/null | awk '{print $4}' | cut -d/ -f1 | head -1", ip, nip);
    rd_cmd("ip route 2>/dev/null | awk '/^default/{print $3; exit}'", gw, ngw);
    rd_cmd("cat /sys/class/net/wlan0/address 2>/dev/null", mac, nmac);
    rd_cmd("iw dev wlan0 link 2>/dev/null | awk '/freq:/{print $2; exit}'", freq, nf);
}

void logic_wifi_scan(void)
{
    if (W.ws != WIFI_IDLE) return;
    W.ws = WIFI_SCANNING;
    W.t0 = lvgl_port_millis();
    remove(SCAN_OUT);
    spawn_script("wifi-scan.sh", NULL, NULL);
    W.ver++;
}

void logic_wifi_off(void)
{
    if (W.ws == WIFI_CONNECTING) return;
    W.ws = WIFI_IDLE;
    W.nnet = 0;
    spawn_script("wifi-off.sh", NULL, NULL);
    logic_wifi_status_refresh();
    post_event("已断开");
    W.ver++;
}

void logic_wifi_connect(const char *ssid, const char *psk)
{
    if (W.ws != WIFI_IDLE) return;
    W.ws = WIFI_CONNECTING;
    W.t0 = lvgl_port_millis();
    remove(CONN_OUT);
    snprintf(wifi_pend_ssid, sizeof wifi_pend_ssid, "%s", ssid);
    snprintf(wifi_pend_psk, sizeof wifi_pend_psk, "%s", psk ? psk : "");
    spawn_script("wifi-connect.sh", ssid, psk ? psk : "");
    W.ver++;
}

/* Async completion: poll the result files the scripts write. */
static void wifi_poll(void)
{
    if (W.ws == WIFI_IDLE) return;
    uint32_t now = lvgl_port_millis();
    char hdr[96];

    if (W.ws == WIFI_SCANNING) {
        read_first_line(SCAN_OUT, hdr, sizeof hdr);
        if (!strncmp(hdr, "OK", 2)) {
            W.ws = WIFI_IDLE;
            wifi_read_scan();
            post_event("扫描完成：%d 个网络", W.nnet);
        } else if (!strncmp(hdr, "FAIL", 4) || now - W.t0 > SCAN_TIMEOUT_MS) {
            W.ws = WIFI_IDLE;
            W.ver++;
            post_event(now - W.t0 > SCAN_TIMEOUT_MS ? "扫描超时" : "扫描失败");
        }
    } else {    /* WIFI_CONNECTING */
        read_first_line(CONN_OUT, hdr, sizeof hdr);
        if (!strncmp(hdr, "OK", 2)) {
            W.ws = WIFI_IDLE;
            if (wifi_pend_ssid[0]) wifi_psk_save(wifi_pend_ssid, wifi_pend_psk);
            logic_wifi_status_refresh();
            post_event("已连接！");
        } else if (!strncmp(hdr, "FAIL", 4) || now - W.t0 > CONN_TIMEOUT_MS) {
            W.ws = WIFI_IDLE;
            logic_wifi_status_refresh();
            if (hdr[0] && strncmp(hdr, "CONNECTING", 10)) post_event("失败：%s", hdr);
            else                                          post_event("失败：超时");
        }
    }
}

int logic_wifi_state(void) { return W.ws; }
const char *logic_wifi_status(void) { return W.status; }
unsigned logic_wifi_version(void) { return W.ver; }

int logic_wifi_nets(struct wifi_net *out, int max)
{
    int n = W.nnet < max ? W.nnet : max;
    for (int i = 0; i < n; i++) out[i] = W.nets[i];
    return n;
}

/* ========================= Backlight ========================= */
static char bl_path[160];
static int  bl_max = 255;
static int  bl_value = BL_FALLBACK;
static int  bl_orig = -1;       /* value found at startup, restored on exit */
static uint32_t bl_settle_until;
static uint32_t bl_settle_next;

static int read_int_file(const char *path)
{
    FILE *f = fopen(path, "r");
    int v = -1;
    if (!f) return -1;
    if (fscanf(f, "%d", &v) != 1) v = -1;
    fclose(f);
    return v;
}

/* Prefer panel0-backlight; otherwise the first writable node under /sys/class/backlight. */
static void bl_resolve(void)
{
    char p[192];
    snprintf(p, sizeof p, "%s/panel0-backlight/brightness", BL_ROOT);
    if (access(p, W_OK) != 0) {
        p[0] = 0;
        DIR *d = opendir(BL_ROOT);
        if (d) {
            struct dirent *e;
            while ((e = readdir(d)) != NULL) {
                if (e->d_name[0] == '.') continue;
                snprintf(p, sizeof p, "%s/%s/brightness", BL_ROOT, e->d_name);
                if (access(p, W_OK) == 0) break;
                p[0] = 0;
            }
            closedir(d);
        }
    }
    if (!p[0]) return;
    snprintf(bl_path, sizeof bl_path, "%s", p);

    char dir[192], mp[224];
    snprintf(dir, sizeof dir, "%s", p);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = 0;
    snprintf(mp, sizeof mp, "%s/max_brightness", dir);
    int mx = read_int_file(mp);
    if (mx > 0) bl_max = mx;
    bl_orig = read_int_file(bl_path);
}

/* ★ 这块 AMOLED 的 backlight 类节点在本机是**半残**的：
 *   往 /sys/class/backlight/panel0-backlight/brightness 写值，驱动确实收到了
 *   （dmesg: "set backlight value N"），但紧接着
 *       dsi-ctrl-0: backlight command 51 msg aod_status on to return
 *   —— 面板被判为 AOD 状态，DCS 0x51（写亮度）根本没下发，所以屏幕毫无变化。
 *   display_aod_ctr 写 0、bl_power 4->0、dpms、fb blank、weston 重启都清不掉它。
 *
 *   能真正生效的是 DSI 调试口的直通命令：
 *       echo "51 01 XX" > /sys/kernel/debug/dri/0/DSI-1/tx_cmd
 *   驱动会打 "Command requested for transfer to panel: 51 01 XX"，命令真的发到面板。
 *   所以每次调亮度：sysfs 写一份（保持内核状态一致），再补一发 DCS。 */
#define DSI_TX_PRIMARY "/sys/kernel/debug/dri/0/DSI-1/tx_cmd"

static void bl_dcs(int v)
{
    static const char *paths[] = { DSI_TX_PRIMARY, "/tmp/dbg/dri/0/DSI-1/tx_cmd" };
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    for (unsigned i = 0; i < sizeof paths / sizeof paths[0]; i++) {
        FILE *f = fopen(paths[i], "w");
        if (!f) continue;
        fprintf(f, "51 01 %02X", (unsigned)v);
        fclose(f);
        return;
    }
}

static void bl_write(int v)
{
    if (!bl_path[0]) return;
    if (v < BL_MIN) v = BL_MIN;
    if (v > bl_max) v = bl_max;
    FILE *f = fopen(bl_path, "w");
    if (f) {
        fprintf(f, "%d", v);
        fclose(f);
    }
    /* bl_dcs(v);  —— 暂停：DCS 0x00 会把面板打进黑屏且 0x51 再也拉不回来，
     *   等找到安全的恢复序列再启用（见下方 bl_dcs 注释）。 */
    bl_value = v;
}

int logic_brightness_max(void) { return bl_max; }
int logic_brightness_get(void) { return bl_value; }
void logic_brightness_set(int v) { bl_write(v); }

/* The compositor's panel init runs asynchronously and may land after us with its
 * own default, so keep re-asserting the wanted value for a short window. */
static void bl_settle(void)
{
    if (!bl_path[0] || screen_off) return;
    uint32_t now = lvgl_port_millis();
    if (now > bl_settle_until || now < bl_settle_next) return;
    bl_settle_next = now + BL_SETTLE_STEP_MS;
    if (read_int_file(bl_path) != bl_value) bl_write(bl_value);
}

static void cfg_load(void)
{
    FILE *f = fopen(CFG_PATH, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        int v;
        char s[AI_BASE_MAX];
        if (sscanf(line, "brightness=%d", &v) == 1 && v >= BL_MIN && v <= 255) bl_value = v;
        else if (sscanf(line, "autoscreen=%d", &v) == 1 && v >= 0 && v <= 3600) ac_sec = v;
        else if (sscanf(line, "volume=%d", &v) == 1 && v >= 0 && v <= 100) vol_cfg = v;
        else if (sscanf(line, "ai_base=%191[^\n]", s) == 1) snprintf(ai_base, sizeof ai_base, "%s", s);
        else if (sscanf(line, "ai_key=%191[^\n]", s) == 1) snprintf(ai_key, sizeof ai_key, "%s", s);
        else if (sscanf(line, "ai_model=%95[^\n]", s) == 1) snprintf(ai_model, sizeof ai_model, "%s", s);
        else if (sscanf(line, "ai_effort=%d", &v) == 1 && v >= 0 && v <= 3) ai_effort_v = v;
        else if (sscanf(line, "ai_stream=%d", &v) == 1 && v >= 0 && v <= 1) ai_stream_v = v;
    }
    fclose(f);
}

void logic_brightness_commit(void)
{
    char tmp[192];
    snprintf(tmp, sizeof tmp, "%s.tmp", CFG_PATH);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "brightness=%d\n", bl_value);
    fprintf(f, "autoscreen=%d\n", ac_sec);
    fprintf(f, "volume=%d\n", vol_pct);
    fprintf(f, "ai_base=%s\n", ai_base);
    fprintf(f, "ai_key=%s\n", ai_key);
    fprintf(f, "ai_model=%s\n", ai_model);
    fprintf(f, "ai_effort=%d\n", ai_effort_v);
    fprintf(f, "ai_stream=%d\n", ai_stream_v);
    fclose(f);
    rename(tmp, CFG_PATH);
}

/* ==================== AI (OpenAI-compatible) ==================== */

void logic_ai_get_base(char *out, size_t n)  { snprintf(out, n, "%s", ai_base); }
void logic_ai_get_key(char *out, size_t n)   { snprintf(out, n, "%s", ai_key); }
void logic_ai_get_model(char *out, size_t n) { snprintf(out, n, "%s", ai_model); }

/* api.json takes precedence over the settings file, so a change made here has
 * to be written back to it — otherwise the screen would show a model the
 * request no longer uses. */
static void ai_sync_json(void)
{
    char cmd[256];
    snprintf(cmd, sizeof cmd, "sh " AI_SH " --export >/dev/null 2>&1 &");
    if (system(cmd) < 0) { /* best effort */ }
}

void logic_ai_set_base(const char *v)  { snprintf(ai_base, sizeof ai_base, "%s", v); logic_brightness_commit(); ai_sync_json(); }
void logic_ai_set_key(const char *v)   { snprintf(ai_key, sizeof ai_key, "%s", v); logic_brightness_commit(); ai_sync_json(); }
void logic_ai_set_model(const char *v) { snprintf(ai_model, sizeof ai_model, "%s", v); logic_brightness_commit(); ai_sync_json(); }
int  logic_ai_effort(void)             { return ai_effort_v; }
void logic_ai_set_effort(int e)        { if (e < 0) e = 0; if (e > 3) e = 3; ai_effort_v = e; logic_brightness_commit(); ai_sync_json(); }
int  logic_ai_stream(void)             { return ai_stream_v; }
void logic_ai_set_stream(int on)       { ai_stream_v = on ? 1 : 0; logic_brightness_commit(); ai_sync_json(); }
int  logic_ai_configured(void)         { return ai_base[0] && ai_model[0]; }

int logic_ai_running(void)
{
    FILE *f = fopen(AI_PID, "r");
    if (!f) return 0;
    int pid = 0;
    if (fscanf(f, "%d", &pid) != 1) pid = 0;
    fclose(f);
    if (pid <= 0) return 0;
    char p[32];
    snprintf(p, sizeof p, "/proc/%d", pid);
    return access(p, F_OK) == 0;
}

void logic_ai_stop(void)
{
    FILE *f = fopen(AI_PID, "r");
    if (f) {
        int pid = 0;
        if (fscanf(f, "%d", &pid) == 1 && pid > 0) kill(pid, SIGTERM);
        fclose(f);
    }
    unlink(AI_PID);
}

int logic_ai_ask(const char *prompt)
{
    if (!logic_ai_configured()) return 0;
    FILE *f = fopen(AI_PROMPT, "w");        /* the prompt goes through a file: no quoting issues */
    if (!f) return 0;
    fputs(prompt, f);
    fclose(f);
    FILE *o = fopen(AI_OUT, "w");           /* clear the previous answer */
    if (o) fclose(o);
    FILE *s = fopen(AI_STATUS, "w");
    if (s) { fputs("running\n", s); fclose(s); }
    unlink(AI_PID);
    char cmd[256];
    snprintf(cmd, sizeof cmd, "sh " AI_SH " " AI_PROMPT " %d %d >/dev/null 2>&1 &",
             ai_effort_v, ai_stream_v);
    if (system(cmd) < 0) return 0;
    return 1;
}

void logic_settings_commit(void) { logic_brightness_commit(); }

/* Ask the backend for the API's model list.  The HTTP work happens in python
 * (see ai-chat.py --models); we only start it and read the result file. */
void logic_ai_fetch_models(void)
{
    unlink(AI_MODELS);
    FILE *s = fopen(AI_STATUS, "w");
    if (s) { fputs("running\n", s); fclose(s); }
    unlink(AI_PID);
    char cmd[256];
    snprintf(cmd, sizeof cmd, "sh " AI_SH " --models >/dev/null 2>&1 &");
    if (system(cmd) < 0) { /* best effort */ }
}

int logic_ai_models(char *buf, size_t n)
{
    FILE *f = fopen(AI_MODELS, "r");
    if (!f) { buf[0] = 0; return 0; }
    size_t r = fread(buf, 1, n - 1, f);
    buf[r] = 0;
    fclose(f);
    return (int)r;
}

void logic_ai_import_json(void)
{
    /* one-off config action: run it synchronously so the caller can refresh
     * the screen with the imported values right away (same as the WiFi
     * status refresh does on screen entry) */
    char cmd[256];
    snprintf(cmd, sizeof cmd, "sh " AI_SH " --import >/dev/null 2>&1");
    if (system(cmd) < 0) { /* best effort */ }
    cfg_load();                 /* pick the imported values up immediately */
}

/* ==================== auto screen off ==================== */

/* the panel accepts 0 (= off); bl_write() clamps to BL_MIN on purpose */
static void bl_write_raw(int v)
{
    if (!bl_path[0]) return;
    if (v < 0) v = 0;
    if (v > bl_max) v = bl_max;
    FILE *f = fopen(bl_path, "w");
    if (!f) return;
    fprintf(f, "%d", v);
    fclose(f);
}

void logic_screen_off(void)
{
    if (screen_off || !bl_path[0]) return;
    screen_off = 1;
    bl_write_raw(0);
    fprintf(stderr, "screen: off after %ds idle\n", ac_sec);
}

void logic_screen_on(void)
{
    if (!screen_off) return;
    screen_off = 0;
    bl_write(bl_value);
    lvgl_port_swallow_touch();      /* the waking tap must not click anything */
    fprintf(stderr, "screen: on\n");
}

int logic_screen_is_off(void) { return screen_off; }

void logic_autoscreen_set(int seconds)
{
    if (seconds < 0) seconds = 0;
    ac_sec = seconds;
    if (screen_off && ac_sec == 0) logic_screen_on();
}

int logic_autoscreen_get(void) { return ac_sec; }

/* ==================== battery / charger ==================== */
#define PS_ROOT "/sys/class/power_supply"

static int ps_int(const char *dir, const char *file)
{
    char p[160], b[32];
    snprintf(p, sizeof p, "%s/%s/%s", PS_ROOT, dir, file);
    b[0] = 0;
    read_first_line(p, b, sizeof b);
    return atoi(b);
}

static void ps_str(const char *dir, const char *file, char *out, size_t n)
{
    char p[160];
    snprintf(p, sizeof p, "%s/%s/%s", PS_ROOT, dir, file);
    out[0] = 0;
    read_first_line(p, out, n);
}

void logic_power_read(struct power *p)
{
    char st[24];
    memset(p, 0, sizeof *p);
    ps_str("battery", "status", st, sizeof st);
    p->charging = !strcmp(st, "Charging");
    p->full     = !strcmp(st, "Full");
    p->capacity = ps_int("battery", "capacity");
    p->batt_uv  = ps_int("battery", "voltage_now");
    p->batt_ua  = ps_int("battery", "current_now");
    p->batt_temp = ps_int("battery", "temp");
    ps_str("battery", "health", p->health, sizeof p->health);
    p->online    = ps_int("usb", "online");
    p->in_uv     = ps_int("usb", "voltage_now");
    p->in_ua     = ps_int("usb", "current_now");
    p->in_ua_max = ps_int("usb", "current_max");
    p->usb_temp  = ps_int("usb", "temp");
    p->charge_full = ps_int("battery", "charge_full");
}

/* ==================== volume (PulseAudio sinks + ALSA Master) ====================
 * Chrome plays through PulseAudio and, with flat-volumes enabled, an app can
 * move the global sink volume — so an ALSA-only setting looked like it was lost
 * the moment Chrome made a sound.  Set both, and re-assert periodically. */
#define VOL_SH  SC "/volume.sh"

static int vol_read(void)
{
    FILE *f = popen("sh " VOL_SH " get 2>/dev/null", "r");
    if (!f) return -1;
    char line[64];
    int pct = -1;
    if (fgets(line, sizeof line, f)) pct = atoi(line);
    pclose(f);
    if (pct < 0 || pct > 100) {
        /* fall back to the hardware mixer */
        f = popen("amixer sget Master 2>/dev/null | grep -o '\\[[0-9]*%\\]' | head -1", "r");
        if (f) {
            if (fgets(line, sizeof line, f)) pct = atoi(line + 1);
            pclose(f);
        }
    }
    return pct;
}

int logic_volume_get(void)
{
    if (vol_pct < 0) vol_pct = vol_read();
    return vol_pct < 0 ? 0 : vol_pct;
}

void logic_volume_set(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    char cmd[128];
    snprintf(cmd, sizeof cmd, "sh " VOL_SH " set %d >/dev/null 2>&1", pct);
    if (system(cmd) < 0) { /* best effort */ }
    vol_pct = pct;
    vol_reassert_at = lvgl_port_millis() + 3000;
}

/* Re-apply the wanted volume now and then: some apps like to move the sink.
 * Checking costs a popen, so do it rarely — and more often only while a browser
 * session is running, which is the case that actually drifts. */
static void vol_settle(void)
{
    if (vol_pct < 0 || !vol_reassert_at) return;
    uint32_t now = lvgl_port_millis();
    if (now < vol_reassert_at) return;
    vol_reassert_at = now + (sess ? 5000 : 30000);
    /* Respect an external volume change (e.g. the small screen's quick panel):
     * adopt the saved cfg value instead of reverting the sink back. */
    FILE *cf = fopen(CFG_PATH, "r");
    if (cf) {
        char line[64]; int v;
        while (fgets(line, sizeof line, cf)) {
            if (sscanf(line, "volume=%d", &v) == 1 && v >= 0 && v <= 100 && v != vol_pct) { vol_pct = v; break; }
        }
        fclose(cf);
    }
    int cur = vol_read();
    if (cur >= 0 && cur != vol_pct) {
        char cmd[128];
        snprintf(cmd, sizeof cmd, "sh " VOL_SH " set %d >/dev/null 2>&1", vol_pct);
        int rc = system(cmd);
        fprintf(stderr, "volume: re-assert %d (was %d) rc=%d\n", vol_pct, cur, rc);
    }
}

/* ==================== cpu / gpu readouts ==================== */
#define CPU_POLICY0 "/sys/devices/system/cpu/cpufreq/policy0"
#define CPU_POLICY3 "/sys/devices/system/cpu/cpufreq/policy3"
#define CPU_POLICY7 "/sys/devices/system/cpu/cpufreq/policy7"

void logic_cpu_freqs(int *khz, int n)
{
    static const char *const P[3] = { CPU_POLICY0, CPU_POLICY3, CPU_POLICY7 };
    for (int i = 0; i < n; i++) {
        khz[i] = 0;
        if (i >= 3) continue;
        char p[128];
        snprintf(p, sizeof p, "%s/scaling_cur_freq", P[i]);
        khz[i] = read_int_file(p);
    }
}

/* The GPU clock is not exposed on this platform (no kgsl sysfs, only empty
 * measure_only clocks), so report the GPU thermal zone instead. */
int logic_gpu_temp(void)
{
    DIR *d = opendir("/sys/class/thermal");
    if (!d) return -1;
    struct dirent *e;
    char p[160], nm[32];
    int best = -1;
    while ((e = readdir(d)) != NULL) {
        if (strncmp(e->d_name, "thermal_zone", 12) != 0) continue;
        snprintf(p, sizeof p, "/sys/class/thermal/%s/type", e->d_name);
        read_first_line(p, nm, sizeof nm);
        if (strncmp(nm, "gpuss", 5) != 0) continue;
        snprintf(p, sizeof p, "/sys/class/thermal/%s/temp", e->d_name);
        int v = read_int_file(p);
        if (v > best) best = v;
    }
    closedir(d);
    return best;
}

/* ==================== RID scanner hand-over ==================== */
/* The rid-ui unit has its own exit path: it runs kiosk-exit and, when
 * /tmp/rid-was-desktop is set, starts desktop-ui again.  So the desktop simply
 * restores stock and exits, exactly like the camera hand-over. */
void logic_rid_open(void)
{
    int fd = open("/tmp/rid-was-desktop", O_WRONLY | O_CREAT | O_TRUNC, 0666);
    if (fd >= 0) { if (write(fd, "1\n", 2) < 0) { /* ignore */ } close(fd); }
    fprintf(stderr, "logic: handing over to rid-ui\n");
    restore_stock();
    if (system("systemctl start rid-ui.service >/dev/null 2>&1 &") < 0) { /* ignore */ }
    g_run = 0;
}

/* ============================ app ============================ */
static void restore_stock(void)
{
    if (g_restore) return;
    g_restore = 1;
    system("setsid " SC "/kiosk-exit.sh >/tmp/kiosk-exit.log 2>&1 &");
}

void logic_init(void)
{
    W.ws = WIFI_IDLE;
    snprintf(W.status, sizeof W.status, "未连接");
    W.ver = 1;

    /* Take the backlight over: DJI's power management is masked in kiosk mode,
     * so the desktop owns it while it runs. */
    bl_resolve();
    if (bl_orig > 0) bl_value = bl_orig;   /* default: keep what DJI left */
    /* If the user dropped an api.json where the file manager can see it, merge
     * it into our settings file first: api.json wins for the request, so the UI
     * must show those values or it would display something that is not used. */
    {
        char jc[256];
        snprintf(jc, sizeof jc, "sh " AI_SH " --import >/dev/null 2>&1");
        if (system(jc) < 0) { /* no api.json: nothing to do */ }
    }
    cfg_load();                            /* ...unless the user picked a value */
    if (bl_path[0]) bl_write(bl_value);
    bl_settle_until = lvgl_port_millis() + BL_SETTLE_MS;
    bl_settle_next = 0;
    if (vol_cfg >= 0) {
        logic_volume_set(vol_cfg);          /* restore the saved volume */
    } else {
        /* no saved value: adopt whatever the sink is at, then keep it there so
         * an app (Chrome, with flat-volumes) cannot silently move it */
        vol_pct = vol_read();
        if (vol_pct < 0) vol_pct = 100;
        vol_reassert_at = lvgl_port_millis() + 3000;
    }
}

void logic_restore(void)
{
    /* Only restore when the user asked to leave (camera card). A crash,
     * SIGTERM or compositor restart must NOT tear down the kiosk session. */
    if (!exited_by_user) return;
    if (bl_path[0]) bl_write(bl_orig >= BL_MIN ? bl_orig : BL_FALLBACK);
    restore_stock();
}

void logic_card(int id)
{
    switch (id) {
    case CARD_CAMERA:
        ui_toast("返回相机...");
        exited_by_user = 1;
        restore_stock();     /* restore stock weston + DJI */
        g_run = 0;
        break;
    case CARD_SUBSYSTEM:
        ui_show_subsystem();
        break;
    case CARD_SETTINGS:
        ui_show_settings();
        break;
    case CARD_BROWSER:
        logic_browser_open();
        break;
    case CARD_GALLERY:
        ui_show_gallery();
        break;
    case CARD_TOOLS:
        ui_show_tools();
        break;
    case CARD_MORE:
        ui_show_tools();     /* 「更多」就是系统功能列表（雷达/对话已移除） */
        break;
    }
}

void logic_debian_start(void)
{
    if (sess) return;
    if (screen_off) logic_screen_on();
    lvgl_port_suspend();
    pid_t pid = fork();
    if (pid == 0) {
        execl("/bin/sh", "sh", SC "/debian-control.sh", "launch", (char *)NULL);
        _exit(127);
    }
    if (pid < 0) { lvgl_port_resume(); return; }
    sess = pid;
}

void logic_browser_open(void)
{
    if (screen_off) logic_screen_on();      /* never hand over a dark panel */
    /* Single mode: windowed Chrome (its own toolbar/omnibox is the address bar)
     * + the standalone on-screen keyboard, which draws the floating ball. */
    lvgl_port_suspend();            /* unmap desktop, drop touch grab */
    pid_t pid = fork();
    if (pid == 0) {
        execl("/data/storycam-osk.sh", "/data/storycam-osk.sh", "half", (char *)NULL);
        _exit(127);
    }
    if (pid < 0) { lvgl_port_resume(); return; }
    sess = pid;                     /* resumed in logic_poll() when it exits */
}

void logic_poll(void)
{
    int qs_menu = access("/tmp/storycam-qs-menu", F_OK) == 0;
    lvgl_port_menu_input(qs_menu);
    /* Reap everything we spawned: the browser session and the WiFi scripts. */
    int st;
    pid_t p;
    while ((p = waitpid(-1, &st, WNOHANG)) > 0) {
        if (sess && p == sess) {
            sess = 0;
            resume_pending = 1;     /* desktop takes the screen back */
        }
    }
    /* lvgl_port_resume() fails while the OSK still holds the touch device, so
     * keep trying instead of leaving the desktop suspended (black screen). */
    if (resume_pending && lvgl_port_resume() == 0)
        resume_pending = 0;
    /* ★ 兜底：没有浏览器/视频会话，却还停在 suspended（触摸设备被外部进程抢走、
     *   或者会话被外部 kill 掉没走到 resume）—— 这时整个界面会"点什么都没反应"。
     *   每 2 秒试一次重新拿回触摸，直到成功。 */
    if (!sess && !resume_pending && lvgl_port_is_suspended()) {
        static uint32_t next_try;
        uint32_t now = lvgl_port_millis();
        if (now >= next_try) {
            next_try = now + 2000;
            if (lvgl_port_resume() == 0)
                fprintf(stderr, "lvgl: input recovered");
        }
    }
    /* auto screen off, and wake on the next touch (that tap is swallowed).
     * Never while a browser session owns the screen: the desktop is suspended
     * then, so it would neither see the wake tap nor be able to relight it. */
    if (ac_sec > 0 && !sess && !qs_menu) {
        int64_t idle = lvgl_port_idle_ms();
        if (!screen_off && idle >= (int64_t)ac_sec * 1000) logic_screen_off();
        else if (screen_off && idle < 200)                 logic_screen_on();
    }
    wifi_poll();
    bl_settle();
    vol_settle();
}
