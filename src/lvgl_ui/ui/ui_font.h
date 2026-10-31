#ifndef UI_FONT_H
#define UI_FONT_H
#include "lvgl.h"

/* UI layer: fonts are loaded at runtime via FreeType from the device TTFs.
 * ui_font()       Chinese + Latin body face (HK WenHei), Montserrat fallback
 * ui_font_latin() Inter, for numerals / uppercase display text
 * ui_font_icon()  Material Design Icons webfont (UTF-8 PUA codepoints) */ 
void ui_font_init(void);
/* 字重分层（小屏上最关键的一条）：
 *   ui_font_bold()  标题 / 数值 —— NotoSansSC-Bold
 *   ui_font()       正文 / 标签 —— NotoSansSC-Medium（全 Bold 会糊成一团）
 *   ui_font_latin() 数字 —— LiberationSans-Bold（等宽感好读）
 *   ui_font_latin_reg() 小号拉丁（meta/单位）—— LiberationSans-Regular */
const lv_font_t *ui_font(int px);
const lv_font_t *ui_font_bold(int px);
const lv_font_t *ui_font_latin_reg(int px);
const lv_font_t *ui_font_latin(int px);
const lv_font_t *ui_font_icon(int px);

#endif
