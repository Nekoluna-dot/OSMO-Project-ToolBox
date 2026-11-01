#include "ui_font.h"
#include <string.h>
#include <unistd.h>

/* 运行时字体：
 *   NotoSansSC.ttf  中文（思源黑体）—— 中性、方正，适合工程设备
 *   LiberationSans  拉丁/数字 —— 系统自带，Arial 度量，数字清晰
 *   mdi.ttf         图标字体
 *
 * 相比原来的 汉仪文黑（偏圆润、消费电子感），思源黑体更接近专业设备的字形。
 */
#define FONT_CJK_B "/mnt/media_rw/emulated/StoryCam/fonts/NotoSansSC-Bold.otf"
#define FONT_CJK_M "/mnt/media_rw/emulated/StoryCam/fonts/NotoSansSC-Medium.otf"
#define FONT_LATIN "/usr/share/fonts/ttf/LiberationSans-Bold.ttf"
#define FONT_LATIN_R "/usr/share/fonts/ttf/LiberationSans-Regular.ttf"
#define FONT_ICON  "/mnt/media_rw/emulated/StoryCam/fonts/mdi.ttf"

/* 全局字号放大：原来是 9~11px，在 712x400 的面板上偏小。
 * 统一放大 1.2 倍，调用点不用改。 */
#define FONT_SCALE(px) (((px) * 23 + 10) / 20)   /* 1.15x */

enum { FACE_CJK_M = 0, FACE_CJK_B, FACE_LATIN, FACE_LATIN_R, FACE_ICON };

struct entry {
    int px;
    int face;
    const lv_font_t *f;
};

static struct entry cache[64];
static int ncache;

/* 本工程只编译了 14/20/24/28 四档 Montserrat，降级时必须只用这四档。 */
const lv_font_t *ui_font(int px);

static const lv_font_t *fallback_for(int px)
{
    if (px >= 28) return &lv_font_montserrat_28;
    if (px >= 24) return &lv_font_montserrat_24;
    if (px >= 20) return &lv_font_montserrat_20;
    return &lv_font_montserrat_14;
}

void ui_font_init(void)
{
    /* ★ faces/sizes 上限设 0（不限制）：这套 UI 用 5 个字面 × 十几种字号，
     *   之前 (8, 24) 的槽位远不够用，FTC 会不停驱逐再重开字体文件 ——
     *   CJK 大字体每次重开都要重新解析，这就是重绘卡顿的大头。
     *   位图缓存给 4MB：CJK 34px 的字形一枚 ~1.4KB，够缓存整页不驱逐。 */
    lv_freetype_init(0, 0, 4 * 1024 * 1024);
}

static const lv_font_t *load(int face, int px)
{
    for (int i = 0; i < ncache; i++)
        if (cache[i].px == px && cache[i].face == face)
            return cache[i].f;

    lv_ft_info_t info;
    memset(&info, 0, sizeof info);
    info.name  = (face == FACE_LATIN)   ? FONT_LATIN
               : (face == FACE_LATIN_R) ? FONT_LATIN_R
               : (face == FACE_ICON)    ? FONT_ICON
               : (face == FACE_CJK_B)   ? FONT_CJK_B
                                        : FONT_CJK_M;
    info.weight = (uint16_t)px;
    /* 中文用真正的 NotoSansSC-Bold 字体文件，拉丁用 LiberationSans-Bold，
     * 都是真字重而非合成加粗，小字号也不会糊。图标字体保持常规。 */
    info.style  = FT_FONT_STYLE_NORMAL;

    /* 文件缺失时降级，绝不把空指针交给 FreeType */
    if (access(info.name, R_OK) != 0) {
        /* 中文 Medium 缺失时退回 Bold；拉丁退回中文面 */
        if (face == FACE_CJK_M) return load(FACE_CJK_B, px);
        return ui_font_bold(px);
    }
    if (!lv_ft_font_init(&info)) return fallback_for(px);

    if (ncache < (int)(sizeof cache / sizeof cache[0])) {
        cache[ncache].px = px;
        cache[ncache].face = face;
        cache[ncache].f = info.font;
        ncache++;
    }
    return info.font;
}

const lv_font_t *ui_font(int px)         { return load(FACE_CJK_M,   FONT_SCALE(px)); }
const lv_font_t *ui_font_bold(int px)    { return load(FACE_CJK_B,   FONT_SCALE(px)); }
const lv_font_t *ui_font_latin(int px)   { return load(FACE_LATIN,   FONT_SCALE(px)); }
const lv_font_t *ui_font_latin_reg(int px){ return load(FACE_LATIN_R, FONT_SCALE(px)); }
const lv_font_t *ui_font_icon(int px)    { return load(FACE_ICON,    FONT_SCALE(px)); }