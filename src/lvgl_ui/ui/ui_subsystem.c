/* Experimental Debian controls; all storage work stays off the UI thread. */
#include "ui.h"
#include "logic.h"
#include "logic_ext.h"
#include "kit/kit.h"
#include "ui_android.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#define SC "/mnt/media_rw/emulated/StoryCam"
static lv_obj_t *pages[6], *details, *values[3], *migration, *core_buttons[8], *size_input;
static const char *keys[] = {"governor", "mhz", "swap"};
static int target_mask = 255;

static void refresh(lv_timer_t *t)
{
    if (t) {
        int visible = 0;
        for (int i=0;i<6;i++) if (lv_scr_act()==pages[i]) visible=1;
        if (!visible) return;
    }
    char buf[1536] = "未安装：请运行 install-debian.py", line[256];
    if (access(SC "/debian-enabled", F_OK) == 0) {
        FILE *f = popen("sh " SC "/debian-control.sh status 2>/dev/null", "r");
        if (f) {
            buf[0]=0;
            while (fgets(line,sizeof line,f)) {
                if (strlen(buf)+strlen(line)<sizeof buf) strcat(buf,line);
                if (!strncmp(line,"mask=",5)) target_mask=line[5]=='\n'?255:atoi(line+5);
                for(int i=0;i<3;i++) {
                    size_t n=strlen(keys[i]);
                    if(!strncmp(line,keys[i],n) && line[n]=='=') {
                        char *v=line+n+1; v[strcspn(v,"\r\n")]=0;
                        if(values[i]) k_set(values[i],v);
                    }
                }
            }
            pclose(f);
        }
    }
    for(int i=0;i<8;i++) if(core_buttons[i]) {
        char title[64]; snprintf(title,sizeof title,"CPU%d  %s",i,target_mask&(1<<i)?"开启":"关闭");
        k_set(lv_obj_get_child(core_buttons[i],0),title);
    }
    if(details) k_set(details,buf);
    if(migration) k_set(migration,buf);
}
static void home(lv_event_t *e){(void)e;k_rev();ui_show_home();}
static void list(lv_event_t *e){(void)e;k_nav_back(pages[0]);}
static void debian(lv_event_t *e){(void)e;refresh(NULL);k_nav(pages[1]);}
static void android(lv_event_t *e){(void)e;ui_show_android();}
static void back_debian(lv_event_t *e){(void)e;k_nav_back(pages[1]);}
static void back_settings(lv_event_t *e){(void)e;k_nav_back(pages[2]);}
static void back_storage(lv_event_t *e){(void)e;k_nav_back(pages[3]);}
static void settings(lv_event_t *e){(void)e;refresh(NULL);k_nav(pages[2]);}
static void storage(lv_event_t *e){(void)e;refresh(NULL);k_nav(pages[3]);}
static void cores(lv_event_t *e){(void)e;refresh(NULL);k_nav(pages[4]);}
static void size_page(lv_event_t *e){(void)e;k_nav(pages[5]);}
static void cycle(lv_event_t *e){logic_ext_shell_async("sh " SC "/debian-control.sh cycle %s",(const char*)lv_event_get_user_data(e));}
static void core_toggle(lv_event_t *e){
    int n=(int)(intptr_t)lv_event_get_user_data(e);
    if(!n){ui_toast("CPU0 必须保持开启");return;}
    logic_ext_shell_async("sh " SC "/debian-control.sh toggle %d",n);
}
static void resize(lv_event_t *e){
    (void)e;const char *s=lv_textarea_get_text(size_input);
    if(!*s || strspn(s,"0123456789")!=strlen(s)){ui_toast("请输入 MiB 整数");return;}
    unsigned long n=strtoul(s,NULL,10);
    if(n<64 || n>1048576){ui_toast("范围：64–1048576 MiB");return;}
    logic_ext_shell_async("sh " SC "/debian-control.sh resize %lu",n);
    ui_toast("已提交；请先退出 Debian，勿断电");
    k_nav_back(pages[3]);
}
static void migrate(lv_event_t *e){(void)e;logic_ext_shell_async("sh " SC "/debian-control.sh migrate");ui_toast("迁移已提交，请勿断电或拔卡");}
static void start(lv_event_t *e){(void)e;if(access(SC "/debian-enabled",F_OK)!=0){ui_toast("请先安装实验性 Debian");return;}logic_debian_start();}
void ui_show_subsystem(void)
{
    if(!pages[0]) {
        pages[0]=k_screen("子系统 · 实验性",home,NULL,NULL,NULL);
        k_list_row(pages[0],86,676,"Debian","原生 ARM64 · 可调整大小的 ext4 镜像",debian,NULL);
        k_list_row(pages[0],143,676,"Android","原生 ARM64 · CPU 核心 / 调度器 · 一次性启动",android,NULL);
        k_label(pages[0],"共享相机内核，不是安全沙箱。CPU0 始终保留。\nAndroid 仅在点击启动时切换，默认开机仍回原厂系统。",k_font(15),K_DIM,18,200);
        pages[1]=k_screen("Debian",list,NULL,NULL,NULL);
        k_button(pages[1],18,80,200,"启动",start,NULL);
        k_button(pages[1],242,80,200,"设置",settings,NULL);
        k_button(pages[1],466,80,200,"存储",storage,NULL);
        details=k_label(pages[1],"",k_font(13),K_INK2,18,128);lv_obj_set_width(details,676);
        pages[2]=k_screen("Debian 性能",back_debian,NULL,NULL,NULL);
        const char *names[]={"调度器（点击切换可用项）","最高频率 MHz（0=硬件上限）","磁盘 Swap GiB（zram 优先）"};
        for(int i=0;i<3;i++){
            k_list_row(pages[2],70+i*57,676,names[i],NULL,cycle,(void*)keys[i]);
            values[i]=k_label(pages[2],"",k_font(18),K_ACCENT,535,83+i*57);
        }
        k_button(pages[2],18,257,300,"逐核心开关",cores,NULL);
        k_label(pages[2],"调度/限频切换下次启动生效；逐核心可实时应用。\n保留并优先使用 zram，退出恢复宿主 CPU 配置。",k_font(14),K_DIM,18,310);
        pages[3]=k_screen("Debian 存储",back_debian,NULL,NULL,NULL);
        k_label(pages[3],"请先退出 Debian。缩容不能小于现有数据（含 swap）。\n扩容需要足够存储空间；操作期间勿断电或拔卡。",k_font(15),K_INK2,18,75);
        k_button(pages[3],18,133,310,"迁移到另一存储",migrate,NULL);
        k_button(pages[3],350,133,310,"调整 rootfs 大小",size_page,NULL);
        migration=k_label(pages[3],"",k_font(13),K_DIM,18,185);lv_obj_set_width(migration,676);
        pages[4]=k_screen("Debian · 逐核心开关",back_settings,NULL,NULL,NULL);
        for(int i=0;i<8;i++) core_buttons[i]=k_button(pages[4],18+(i%4)*170,88+(i/4)*70,158,"",core_toggle,(void*)(intptr_t)i);
        k_label(pages[4],"CPU0 保持开启。配置持久保存；运行中可实时切换。\n离线会将任务迁移到其他核心，不绕过设备温控。",k_font(16),K_DIM,18,270);
        pages[5]=k_screen("rootfs 大小（MiB）",back_storage,NULL,NULL,NULL);
        size_input=lv_textarea_create(pages[5]);lv_obj_set_pos(size_input,18,65);lv_obj_set_size(size_input,420,45);
        lv_textarea_set_one_line(size_input,true);lv_textarea_set_accepted_chars(size_input,"0123456789");lv_textarea_set_max_length(size_input,7);lv_textarea_set_text(size_input,"16384");
        k_button(pages[5],470,70,210,"校验并调整",resize,NULL);
        k_label(pages[5],"1024 MiB = 1 GiB；缩容前建议备份。下方存储页显示结果。",k_font(14),K_DIM,18,125);
        lv_obj_t *kb=lv_keyboard_create(pages[5]);lv_obj_set_size(kb,712,225);lv_obj_align(kb,LV_ALIGN_BOTTOM_MID,0,0);lv_keyboard_set_mode(kb,LV_KEYBOARD_MODE_NUMBER);lv_keyboard_set_textarea(kb,size_input);
        lv_timer_create(refresh,2000,NULL);
    }
    refresh(NULL);k_nav(pages[0]);
}
