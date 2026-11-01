/* ui_debug.h — 调试浮层开关（FPS / CPU） */
#ifndef UI_DEBUG_H
#define UI_DEBUG_H

void ui_debug_init(void);          /* 建浮层，并按 cfg 恢复上次的开关状态 */
void ui_debug_set(int on);         /* 开/关，同时写 cfg 持久化 */
int  ui_debug_enabled(void);

#endif
