#ifndef UI_H
#define UI_H
#include "lvgl.h"

/* UI design layer API (called by logic). */
void ui_create(void);          /* build the home screen (the default screen) */
void ui_settings_init(void);   /* build the settings / WiFi / password screens */
void ui_tools_init(void);      /* build the 工具 menu + 系统信息 + 任务管理器 */
void ui_gallery_init(void);    /* build the 相册 browser + player screens */
void ui_more_init(void);       /* build the 更多 screen (雷达 + AI) and the AI screens */
void ui_rdp_init(void);        /* build the 远程桌面 screens (config + session) */
void ui_show_rdp(void);
void ui_show_gallery(void);
void ui_gallery_rebuild(void);
void ui_gallery_play(const char *path);
lv_obj_t *ui_home_screen(void);

void ui_show_home(void);
void ui_show_settings(void);
void ui_show_bluetooth(void);   /* also used by the WiFi sub-screens to go back */
void ui_external_display_init(void);
void ui_show_external_display(void);
void ui_show_subsystem(void);
void ui_show_tools(void);      /* 工具 entry */
void ui_show_sysinfo(void);
void ui_show_tasks(void);
void ui_show_cpu(void);        /* CPU 调频 */
void ui_show_temp(void);       /* 温度监控 */
void ui_show_charge(void);     /* 充电 */
void ui_show_more(void);       /* 更多 */
void ui_show_ai(void);         /* AI 对话 */
void ui_show_rid(void);        /* 雷达 (kept as an entry inside 更多) */

/* ---- 扩展页 (ui_ext.c): 屏幕与背光 / 长续航 / 剪贴板 / 热点 ---- */
void ui_ext_init(void);
void ui_ext_poll(void);        /* 跟 logic_poll 一起调：同步息屏黑幕 */
void ui_show_disp(void);
void ui_show_longlife(void);
void ui_show_clip(void);
void ui_show_hotspot(void);
void ui_toast(const char *msg);
void ui_debug_dump(void);
void ui_toast_ex(const char *msg, uint32_t bg);   /* coloured variant (alarms) */

#endif
