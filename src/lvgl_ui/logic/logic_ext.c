/* 扩展后端：双屏背光 / 长续航 / 剪贴板 / 热点
 *
 * 设计原则（与 logic.c 一致）：
 *   - 读：能直接读 sysfs 就不起 shell；非要问脚本的，popen 一次 + 2s 缓存
 *   - 写：sysfs 直接写（微秒）；要跑脚本的一律 fork + setsid 异步，绝不阻塞 UI
 *   - 所有状态落在 SD 卡（$SC），重启不丢；脚本自己也是幂等的
 */
#include "logic_ext.h"
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define SC          "/mnt/media_rw/emulated/StoryCam"
#define BL_ROOT     "/sys/class/backlight"
#define SCREEN_MAP  SC "/screen.map"
#define LONGLIFE    SC "/.longlife"
#define CLIP_HIST   SC "/clip/hist"
#define CLIP_IN     "/tmp/clip.in"

/* ------------------------------ 小工具 ------------------------------ */
static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void logic_ext_shell_async(const char *fmt, ...)
{
    char cmd[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof cmd, fmt, ap);
    va_end(ap);

    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
        execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
        _exit(127);
    }
}

static int rd_int(const char *path)
{
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    int v = -1;
    if (fscanf(f, "%d", &v) != 1) v = -1;
    fclose(f);
    return v;
}

static void wr_int(const char *path, int v)
{
    FILE *f = fopen(path, "w");
    if (!f) return;
    fprintf(f, "%d\n", v);
    fclose(f);
}

/* 背光节点名：优先 screen.map（screen.sh setmap 写的），否则用默认 */
static void bl_node(const char *side, char *out, size_t n)
{
    const char *def = strcmp(side, "sub") == 0 ? "panel1-backlight" : "panel0-backlight";
    snprintf(out, n, "%s", def);
    FILE *f = fopen(SCREEN_MAP, "r");
    if (!f) return;
    char line[96];
    size_t sl = strlen(side);
    while (fgets(line, sizeof line, f)) {
        if (!strncmp(line, side, sl) && line[sl] == '=') {
            line[strcspn(line, "\r\n")] = 0;
            snprintf(out, n, "%s", line + sl + 1);
            break;
        }
    }
    fclose(f);
}

static int bl_get(const char *side)
{
    char node[64], p[160];
    bl_node(side, node, sizeof node);
    snprintf(p, sizeof p, "%s/%s/brightness", BL_ROOT, node);
    return rd_int(p);
}

static void bl_set(const char *side, int v)
{
    char node[64], p[160];
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    bl_node(side, node, sizeof node);
    snprintf(p, sizeof p, "%s/%s/brightness", BL_ROOT, node);
    wr_int(p, v);
}

/* ------------------------------ 背光 ------------------------------ */
int logic_ext_main_bright(void) { return bl_get("main"); }
int logic_ext_sub_bright(void)  { return bl_get("sub"); }
void logic_ext_main_set(int v)  { bl_set("main", v); }
void logic_ext_sub_set(int v)   { bl_set("sub", v); }
int  logic_ext_sub_on(void)     { return bl_get("sub") > 0; }

/* ------------------------------ 长续航 ------------------------------ */
int logic_ext_longlife(void) { return access(LONGLIFE, F_OK) == 0; }

void logic_ext_longlife_set(int on)
{
    if (on == logic_ext_longlife()) return;
    logic_ext_shell_async("sh %s/power-mode.sh %s", SC, on ? "on" : "off");
}

/* ------------------------------ 剪贴板 ------------------------------ */
int logic_ext_clip_list(char *buf, size_t n)
{
    if (n) buf[0] = 0;
    FILE *f = fopen(CLIP_HIST, "r");
    if (!f) return 0;
    size_t used = 0;
    int idx = 0;
    char line[320];
    while (fgets(line, sizeof line, f) && used + 400 < n) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0]) continue;
        idx++;
        int w = snprintf(buf + used, n - used, "%d|%s\n", idx, line);
        if (w <= 0) break;
        used += (size_t)w;
    }
    fclose(f);
    return idx;
}

void logic_ext_clip_set(const char *text)
{
    if (!text || !*text) return;
    /* 走文件当 stdin，避免把用户文字拼进 shell 命令（引号/反引号会炸） */
    FILE *f = fopen(CLIP_IN, "w");
    if (!f) return;
    fputs(text, f);
    fclose(f);
    logic_ext_shell_async("sh %s/clip.sh set - < %s", SC, CLIP_IN);
}

void logic_ext_clip_del(int n)   { if (n > 0) logic_ext_shell_async("sh %s/clip.sh del %d", SC, n); }
void logic_ext_clip_clear(void)  { logic_ext_shell_async("sh %s/clip.sh clear", SC); }
void logic_ext_clip_take(int n)  { if (n > 0) logic_ext_shell_async("sh %s/clip.sh export %d", SC, n); }

/* ------------------------------ popen 状态（带缓存） ------------------------------ */
static int run_capture(const char *cmd, char *out, size_t n)
{
    if (n) out[0] = 0;
    FILE *p = popen(cmd, "r");
    if (!p) return 0;
    size_t used = 0;
    while (fgets(out + used, (int)(n - used), p) && used + 1 < n) {
        used = strlen(out);
    }
    pclose(p);
    return 1;
}

/* "key=value" 取一个值 */
static void kv_parse(const char *buf, const char *key, char *out, size_t n)
{
    if (n) out[0] = 0;
    size_t kl = strlen(key);
    const char *p = buf;
    while (p && *p) {
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1;
            const char *e = strchr(v, '\n');
            size_t len = e ? (size_t)(e - v) : strlen(v);
            if (len >= n) len = n - 1;
            memcpy(out, v, len);
            out[len] = 0;
            return;
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
}

static int kv_int(const char *buf, const char *key)
{
    char t[24];
    kv_parse(buf, key, t, sizeof t);
    return atoi(t);
}

/* ------------------------------ 热点 ------------------------------ */
static char hs_buf[512];
static long hs_t;

static void hs_refresh_cache(void)
{
    if (now_ms() - hs_t < 2000 && hs_buf[0]) return;
    run_capture("sh " SC "/hotspot.sh status", hs_buf, sizeof hs_buf);
    hs_t = now_ms();
}

int logic_ext_hs_on(void)
{
    hs_refresh_cache();
    char st[8];
    kv_parse(hs_buf, "state", st, sizeof st);
    return strcmp(st, "on") == 0;
}

void logic_ext_hs_set(int on)
{
    logic_ext_shell_async("sh %s/hotspot.sh %s", SC, on ? "start" : "stop");
    hs_t = 0;                    /* 让下次读状态重新问一遍 */
}

int logic_ext_hs_info(char *ssid, size_t ns, char *pass, size_t np, int *clients)
{
    hs_refresh_cache();
    kv_parse(hs_buf, "ssid", ssid, ns);
    kv_parse(hs_buf, "pass", pass, np);
    if (clients) *clients = kv_int(hs_buf, "clients");
    return strcmp(ssid, "") != 0;
}

void logic_ext_hs_rand(void)      { logic_ext_shell_async("sh %s/hotspot.sh rand", SC); hs_t = 0; }

void logic_ext_hs_set_ssid(const char *v)
{
    if (!v || !*v) return;
    logic_ext_shell_async("sh %s/hotspot.sh set ssid \"%s\"", SC, v);
    hs_t = 0;
}

void logic_ext_hs_set_pass(const char *v)
{
    if (!v || strlen(v) < 8) return;
    logic_ext_shell_async("sh %s/hotspot.sh set pass \"%s\"", SC, v);
    hs_t = 0;
}

