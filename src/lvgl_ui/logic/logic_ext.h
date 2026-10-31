#ifndef LOGIC_EXT_H
#define LOGIC_EXT_H

#include <stddef.h>

/* 扩展后端：双屏背光 / 长续航 / 剪贴板 / 热点
 * 全部走 device 目录下的 sh 脚本 + sysfs，本文件不碰 LVGL。
 */

/* ---------- 双屏背光 (device/screen.sh + sysfs) ---------- */
int  logic_ext_main_bright(void);        /* 0..255，读不到返回 -1 */
int  logic_ext_sub_bright(void);
void logic_ext_main_set(int v);          /* 同步写 sysfs（一次 write，微秒级） */
void logic_ext_sub_set(int v);
int  logic_ext_sub_on(void);             /* 1 = 副屏亮着 */

/* ---------- 长续航模式 ---------- */
int  logic_ext_longlife(void);           /* 1 = 已开 */
void logic_ext_longlife_set(int on);     /* 异步跑 power-mode.sh on|off */

/* ---------- 剪贴板历史 ---------- */
#define EXT_CLIP_MAX 30
int  logic_ext_clip_list(char *buf, size_t n);   /* 写 "1|内容\n2|内容\n"，返回条数 */
void logic_ext_clip_set(const char *text);       /* 追加一条（异步） */
void logic_ext_clip_del(int n);
void logic_ext_clip_clear(void);
void logic_ext_clip_take(int n);                 /* 取第 n 条 -> /tmp/clip.txt */

/* ---------- 热点 ---------- */
int  logic_ext_hs_on(void);
void logic_ext_hs_set(int on);
int  logic_ext_hs_info(char *ssid, size_t ns, char *pass, size_t np, int *clients);
void logic_ext_hs_rand(void);                    /* 换随机密码 */
void logic_ext_hs_set_ssid(const char *v);
void logic_ext_hs_set_pass(const char *v);


/* 通用：把一段 shell 异步跑掉（不阻塞 UI） */
void logic_ext_shell_async(const char *fmt, ...);

#endif
