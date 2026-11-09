/* Shared display-copy state UI. No output configuration or protocol patching. */
#include "ui.h"
#include "logic_ext.h"
#include "kit/kit.h"
#include <stdio.h>
#include <string.h>

#define SC "/mnt/media_rw/emulated/StoryCam"
static lv_obj_t *page,*status,*modal,*modal_status;
static char session[40],phase[32],message[256],seen[40];
static void text(lv_obj_t*l,const char*s){if(l&&strcmp(lv_label_get_text(l),s))lv_label_set_text(l,s);}
static void choose(lv_event_t*e) {
    const char*mode=lv_event_get_user_data(e);
    if(strlen(session)!=32){ui_toast("当前没有外接显示器");return;}
    for(int i=0;i<32;i++)if(!((session[i]>='0'&&session[i]<='9')||(session[i]>='a'&&session[i]<='f')))return;
    logic_ext_shell_async("python3 " SC "/external-display.py choose --session %s --mode %s",session,mode);
    if(modal){lv_obj_del(modal);modal=NULL;modal_status=NULL;}
    snprintf(seen,sizeof seen,"%s",session);
    ui_toast(!strcmp(mode,"mirror")?"正在启动复制画面":"本次连接仅使用设备屏幕");
}
static void back(lv_event_t*e){(void)e;k_rev();ui_show_settings();}
static void options(lv_obj_t*p,int y) {
    k_button(p,K_PAD,y,304,"仅设备屏幕",choose,"device");
    k_button(p,K_PAD+320,y,304,"复制屏幕",choose,"mirror");
    k_label(p,"仅外置屏幕 · 后续支持主屏触控板 / 键盘",k_font(14),K_FAINT,K_PAD,y+62);
    k_label(p,"复制主屏全部画面；两屏保持比例。外屏触控尚未适配。",k_font(13),K_DIM,K_PAD,y+94);
}
static void refresh(lv_timer_t*t) {
    (void)t;char line[512];session[0]=phase[0]=message[0]=0;
    FILE*f=fopen("/run/storycam-display/external-display.txt","r");
    if(f){while(fgets(line,sizeof line,f)){line[strcspn(line,"\r\n")]=0;char*v=strchr(line,'=');if(!v)continue;*v++=0;
        if(!strcmp(line,"session"))snprintf(session,sizeof session,"%.32s",v);
        else if(!strcmp(line,"phase"))snprintf(phase,sizeof phase,"%.31s",v);
        else if(!strcmp(line,"message"))snprintf(message,sizeof message,"%.255s",v);
    }fclose(f);}
    if(!message[0])snprintf(message,sizeof message,"外屏实验已暂停或服务未启动；复制尚未完成");
    text(status,message);text(modal_status,message);
    if(modal && (strcmp(phase,"prompt")||strcmp(session,seen))) {lv_obj_del(modal);modal=NULL;modal_status=NULL;}
    /* Keep the subsystem/browser's fullscreen surface in control. Their own
     * UI can read the same service state; don't steal a background input grab. */
    if(!strcmp(phase,"prompt")&&session[0]&&strcmp(session,seen)) {
        if(lv_obj_has_flag(lv_scr_act(),LV_OBJ_FLAG_HIDDEN))return;
        snprintf(seen,sizeof seen,"%s",session);
        modal=lv_obj_create(lv_layer_top());lv_obj_remove_style_all(modal);
        lv_obj_set_size(modal,K_W,K_H);lv_obj_set_style_bg_color(modal,lv_color_hex(K_BG),0);
        lv_obj_set_style_bg_opa(modal,LV_OPA_COVER,0);lv_obj_clear_flag(modal,LV_OBJ_FLAG_SCROLLABLE);
        k_label(modal,"外接显示器",k_font(24),K_INK,K_PAD,24);
        modal_status=k_label(modal,message,k_font(15),K_DIM,K_PAD,74);
        lv_obj_set_width(modal_status,K_W-K_PAD*2);lv_label_set_long_mode(modal_status,LV_LABEL_LONG_WRAP);
        options(modal,132);
        k_label(modal,"仅设备屏幕：忽略本次连接，拔插后再询问。",k_font(13),K_DIM,K_PAD,342);
    }
}
void ui_external_display_init(void){lv_timer_create(refresh,500,NULL);}
void ui_show_external_display(void) {
    if(!page){page=k_screen("外接显示器",back,NULL,NULL,NULL);
        status=k_label(page,"未连接外接显示器",k_font(15),K_DIM,K_PAD,78);
        lv_obj_set_width(status,K_W-K_PAD*2);lv_label_set_long_mode(status,LV_LABEL_LONG_WRAP);
        options(page,144);
        k_label(page,"拔出外屏自动停止复制，不改变主屏、小屏或桌面选择。",k_font(13),K_DIM,K_PAD,346);
    }
    refresh(NULL);k_nav(page);
}
