/* Standalone secondary Wayland surface. No DCS commands and no input grabs. */
#define _GNU_SOURCE
#include "state.h"
#include "config.h"
#include "xdg_shell_min.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define W 342
#define H 342
#define SIZE (W * H * 4)
#define SC "/mnt/media_rw/emulated/StoryCam"

/* Quick-settings panel (swipe down from the top edge). */
#define PANEL_H 232
#define SX 28
#define SW 286
#define TRACK_H 18
#define BRIGHT_CY 115
#define VOL_CY 185
#define KNOB_R 15
#define ANIM_MS 200

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wl_output *outputs[16], *secondary;
static int widths[16], heights[16], count, configured;
static struct wl_surface *surface;
static struct xdg_surface *xs;
static struct xdg_toplevel *top;
#define NBUF 2
static struct wl_buffer *buffers[NBUF];
static uint32_t *pixel_areas[NBUF];
static int busy[NBUF];
static uint32_t *fb; /* current draw target used by rect/text */
static int last_lit = -1;
static int drawn_hour, drawn_min;
static unsigned frames;
static FT_Library ft;
static FT_Face face;
static volatile sig_atomic_t running = 1;

/* Backlight / volume / panel state shared across the render and input paths. */
static int sub_max = 255;           /* small screen backlight max_brightness */
static int brightness_value = 96;   /* backlight value written when lit */
static uint64_t last_vol_apply;
static const char *g_config_path;

typedef struct {
    uint32_t accent, bg, panel, track, text_main, text_dim, knob;
    int round;
} style_t;

typedef struct {
    float offset, target;
    int dragging, animating;
    int active_slider;   /* 0 none, 1 brightness, 2 volume */
    int brightness;      /* 2..100 */
    int volume;          /* 0..100 */
    int drag_start_offset, drag_start_y;
    int tap_outside;
    uint64_t anim_start;
    float anim_from;
} panel_t;

typedef struct {
    int slots[32], sx[32], sy[32];
    int cur_slot, primary;
    int x, y, down_x, down_y;
} touch_t;

static panel_t panel;

static void signal_stop(int sig) { (void)sig; running = 0; }
static uint64_t ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static void output_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t sub, const char *make, const char *model, int32_t transform)
{ (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)make; (void)model; (void)transform; }
static void output_mode(void *d, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t refresh)
{ (void)o; (void)refresh; int i = (int)(intptr_t)d; if (flags & WL_OUTPUT_MODE_CURRENT) { widths[i] = w; heights[i] = h; } }
static void output_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void output_scale(void *d, struct wl_output *o, int32_t s) { (void)d; (void)o; (void)s; }
static const struct wl_output_listener output_listener = { .geometry=output_geometry, .mode=output_mode, .done=output_done, .scale=output_scale };
static void global(void *d, struct wl_registry *r, uint32_t id, const char *name, uint32_t version)
{
    (void)d;
    if (!strcmp(name,"wl_compositor")) compositor=wl_registry_bind(r,id,&wl_compositor_interface,version>4?4:version);
    else if (!strcmp(name,"wl_shm")) shm=wl_registry_bind(r,id,&wl_shm_interface,1);
    else if (!strcmp(name,"xdg_wm_base")) wm=wl_registry_bind(r,id,&xdg_wm_base_interface,1);
    else if (!strcmp(name,"wl_output") && count<16) { int i=count++; outputs[i]=wl_registry_bind(r,id,&wl_output_interface,version>2?2:version); wl_output_add_listener(outputs[i],&output_listener,(void *)(intptr_t)i); }
}
static void removed(void *d,struct wl_registry *r,uint32_t id) { (void)d;(void)r;(void)id; }
static const struct wl_registry_listener registry_listener = {global, removed};
static void ping(void *d,struct xdg_wm_base *m,uint32_t s) { (void)d; xdg_wm_base_pong(m,s); }
static const struct xdg_wm_base_listener wm_listener = {ping};
static void xs_config(void *d,struct xdg_surface *s,uint32_t serial) { (void)d; xdg_surface_ack_configure(s,serial); configured=1; }
static const struct xdg_surface_listener xs_listener = {xs_config};
static void top_config(void *d,struct xdg_toplevel *t,int32_t w,int32_t h,struct wl_array *a) { (void)d;(void)t;(void)a; fprintf(stderr,"secondary: configure %dx%d\n",w,h); }
static void top_close(void *d,struct xdg_toplevel *t) { (void)d;(void)t;running=0; }
static const struct xdg_toplevel_listener top_listener = {top_config,top_close,NULL,NULL};
static void released(void *d,struct wl_buffer *b) { (void)b; busy[(int)(intptr_t)d]=0; }
static const struct wl_buffer_listener buffer_listener = {released};
static void surface_enter(void *d, struct wl_surface *s, struct wl_output *o) { (void)d; (void)s; fprintf(stderr,"secondary: surface entered %s output\n",o==secondary?"target":"other"); }
static void surface_leave(void *d, struct wl_surface *s, struct wl_output *o) { (void)d; (void)s; (void)o; }
static const struct wl_surface_listener surface_listener = { .enter=surface_enter, .leave=surface_leave };

static int read_int(const char *path, int def)
{ FILE *f=fopen(path,"r"); int x; if (!f) return def; int ok=fscanf(f,"%d",&x); fclose(f); return ok==1?x:def; }
static int write_int(const char *path, int value)
{ FILE *f=fopen(path,"w"); if(!f) return -1; int ok=fprintf(f,"%d",value)>0; if(fclose(f)!=0) ok=0; return ok?0:-1; }
static void backlight_paths(char *main_path,size_t main_size,char *sub_path,size_t sub_size)
{
    char main_name[32]="panel0-backlight", sub_name[32]="panel1-backlight", line[128], value[32];
    FILE *f=fopen(SC "/screen.map","r");
    if(f) {
        while(fgets(line,sizeof line,f)) {
            if(sscanf(line,"main=%31s",value)==1 && (!strcmp(value,"panel0-backlight") || !strcmp(value,"panel1-backlight"))) snprintf(main_name,sizeof main_name,"%s",value);
            if(sscanf(line,"sub=%31s",value)==1 && (!strcmp(value,"panel0-backlight") || !strcmp(value,"panel1-backlight"))) snprintf(sub_name,sizeof sub_name,"%s",value);
        }
        fclose(f);
    }
    snprintf(main_path,main_size,"/sys/class/backlight/%s/brightness",main_name);
    if(!strcmp(main_name,sub_name)) { sub_path[0]=0; fprintf(stderr,"secondary: invalid backlight map; hardware control disabled\n"); return; }
    snprintf(sub_path,sub_size,"/sys/class/backlight/%s/brightness",sub_name);
}

static style_t style_load(void)
{
    char kernel[16]={0};
    FILE *f=fopen(SC "/ui-kernel.cfg","r");
    if(f) { (void)fgets(kernel,sizeof kernel,f); fclose(f); }
    int slint=!strncmp(kernel,"slint",5);
    style_t s;
    if (slint) {
        s.accent=0x78b5ff; s.bg=0x0c111b; s.panel=0x16222f; s.track=0x2a3b4d;
        s.text_main=0xf3f1ec; s.text_dim=0x8fa0b3; s.knob=0xffffff; s.round=1;
    } else {
        s.accent=0xdca44c; s.bg=0x000000; s.panel=0x151515; s.track=0x2c2c2c;
        s.text_main=0xf3f1ec; s.text_dim=0x999999; s.knob=0xf3f1ec; s.round=0;
    }
    return s;
}

static void rect(int x,int y,int w,int h,uint32_t color)
{ for(int yy=y; yy<y+h && yy<H; yy++) for(int xx=x;xx<x+w && xx<W;xx++) if(xx>=0 && yy>=0) fb[yy*W+xx]=color; }
static void rounded_rect(int x,int y,int w,int h,int radius,uint32_t color)
{
    for(int yy=y;yy<y+h;yy++) for(int xx=x;xx<x+w;xx++) {
        if(xx<0||xx>=W||yy<0||yy>=H) continue;
        int dx=xx<radius?radius-1-xx:(xx>=x+w-radius?xx-(x+w-radius):0);
        int dy=yy<radius?radius-1-yy:(yy>=y+h-radius?yy-(y+h-radius):0);
        if(dx*dx+dy*dy<=radius*radius) fb[yy*W+xx]=color;
    }
}
static void circle(int cx,int cy,int r,uint32_t color)
{
    for(int yy=cy-r;yy<=cy+r;yy++) for(int xx=cx-r;xx<=cx+r;xx++) {
        if(xx<0||xx>=W||yy<0||yy>=H) continue;
        int dx=xx-cx,dy=yy-cy;
        if(dx*dx+dy*dy<=r*r) fb[yy*W+xx]=color;
    }
}
static void rect_alpha(int x,int y,int w,int h,uint32_t color,unsigned alpha)
{
    for(int yy=y; yy<y+h && yy<H; yy++) for(int xx=x;xx<x+w && xx<W;xx++) {
        if(xx<0||yy<0) continue;
        uint32_t old=fb[yy*W+xx];
        unsigned r=(((color>>16)&255)*alpha+((old>>16)&255)*(255-alpha))/255;
        unsigned g=(((color>>8)&255)*alpha+((old>>8)&255)*(255-alpha))/255;
        unsigned b=((color&255)*alpha+(old&255)*(255-alpha))/255;
        fb[yy*W+xx]=(r<<16)|(g<<8)|b;
    }
}
static void panel_fill(style_t *s, int top)
{
    int bottom=top+PANEL_H;
    if(bottom<0) return;
    if(top<0) top=0;
    if(bottom>H) bottom=H;
    int radius=s->round?18:0;
    for(int yy=top; yy<bottom; yy++) for(int xx=0;xx<W;xx++) {
        int inside=1;
        if(radius>0 && yy>=bottom-radius) {
            int dy=yy-(bottom-radius);
            int dx=xx<radius?(radius-xx):(xx>=W-radius?(xx-(W-radius-1)):0);
            if(dx>0 && dx*dx+dy*dy>radius*radius) inside=0;
        }
        if(inside) fb[yy*W+xx]=s->panel;
    }
    int line=bottom-1;
    if(line>=0 && line<H) for(int xx=0;xx<W;xx++) fb[line*W+xx]=s->accent;
}
static void text(int x,int baseline,int size,uint32_t color,const char *s)
{
    FT_Set_Pixel_Sizes(face,0,size);
    for (;*s;s++) {
        unsigned char c=(unsigned char)*s;
        if (FT_Load_Char(face,c,FT_LOAD_RENDER)) continue;
        FT_GlyphSlot g=face->glyph;
        for (unsigned y=0;y<g->bitmap.rows;y++) for(unsigned z=0;z<g->bitmap.width;z++) {
            int px=x+g->bitmap_left+(int)z, py=baseline-g->bitmap_top+(int)y;
            if(px<0||px>=W||py<0||py>=H) continue;
            unsigned a=g->bitmap.buffer[y*g->bitmap.pitch+z];
            uint32_t old=fb[py*W+px];
            unsigned r=(((color>>16)&255)*a+((old>>16)&255)*(255-a))/255;
            unsigned gr=(((color>>8)&255)*a+((old>>8)&255)*(255-a))/255;
            unsigned b=((color&255)*a+(old&255)*(255-a))/255;
            fb[py*W+px]=(r<<16)|(gr<<8)|b;
        }
        x+=(int)(g->advance.x>>6);
    }
}
static int text_width(const char *s, int size)
{
    FT_Set_Pixel_Sizes(face,0,size);
    int w=0;
    for(;*s;s++) { if(FT_Load_Char(face,(unsigned char)*s,FT_LOAD_DEFAULT)) continue; w+=(int)(face->glyph->advance.x>>6); }
    return w;
}

static void draw_slider(style_t *s, int top, int cy, int pct, int pmin, int pmax, const char *label)
{
    int y0=top+cy-TRACK_H/2;
    if(y0+TRACK_H<0 || y0>H) return;
    int range=pmax-pmin;
    int knob_x=SX+(pct-pmin)*SW/range;
    if(knob_x<SX+KNOB_R) knob_x=SX+KNOB_R;
    if(knob_x>SX+SW-KNOB_R) knob_x=SX+SW-KNOB_R;
    text(SX, top+cy-24, 15, s->text_dim, label);
    char val[16]; snprintf(val,sizeof val,"%d%%",pct);
    text(W-28-text_width(val,15), top+cy-24, 15, s->text_main, val);
    rounded_rect(SX,y0,SW,TRACK_H,TRACK_H/2,s->track);
    int fill=knob_x-SX;
    if(fill>0) rounded_rect(SX,y0,fill,TRACK_H,TRACK_H/2,s->accent);
    circle(knob_x, top+cy, KNOB_R, s->knob);
    circle(knob_x, top+cy, KNOB_R-5, s->accent);
}
static void draw_panel(style_t *s, panel_t *p)
{
    int top=(int)p->offset;
    if(top<=-PANEL_H) return;
    panel_fill(s, top);
    rounded_rect(W/2-22, top+10, 44, 4, 2, s->track);
    text(28, top+44, 19, s->accent, "QUICK SETTINGS");
    rect(28, top+58, W-56, 1, s->track);
    draw_slider(s, top, BRIGHT_CY, p->brightness, 2, 100, "BRIGHTNESS");
    draw_slider(s, top, VOL_CY, p->volume, 0, 100, "VOLUME");
}

static void draw(int lit, uint32_t *dst)
{
    fb=dst;
    memset(fb,0,SIZE);
    if (!lit) return;
    style_t s=style_load();
    time_t now=time(NULL); struct tm t; localtime_r(&now,&t);
    drawn_hour=t.tm_hour; drawn_min=t.tm_min;
    char b[64];
    if(s.round) { rect(0,0,W,H,s.bg); rounded_rect(12,12,318,318,16,s.panel); }
    text(25,39,18,s.accent,"STORYCAM"); rect(25,52,292,2,s.track);
    snprintf(b,sizeof b,"%02d:%02d",t.tm_hour,t.tm_min); text(25,142,76,s.text_main,b);
    snprintf(b,sizeof b,"%04d / %02d / %02d",t.tm_year+1900,t.tm_mon+1,t.tm_mday); text(28,177,20,s.text_dim,b);
    rect(25,202,292,2,s.track);
    int battery=read_int("/sys/class/power_supply/battery/capacity",-1);
    int temp=read_int("/sys/class/power_supply/battery/temp",-999);
    text(28,238,16,s.text_dim,"BATTERY");
    if(battery>=0) snprintf(b,sizeof b,"%d%%",battery); else snprintf(b,sizeof b,"--");
    text(28,282,34,s.text_main,b);
    text(188,238,16,s.text_dim,"TEMP");
    if(temp>-500 && temp<2000) snprintf(b,sizeof b,"%d.%d C",temp/10,abs(temp%10)); else snprintf(b,sizeof b,"-- C");
    text(188,282,26,s.text_main,b);
    text(28,322,13,s.text_dim,"TOUCH TO WAKE");
    text(28,16,11,s.text_dim,"SWIPE DOWN FOR SETTINGS");
    if (panel.offset > -PANEL_H) {
        if (panel.offset > -PANEL_H/2) rect_alpha(0,0,W,H,0x000000,80);
        draw_panel(&s, &panel);
    }
}

static int render_and_commit(int lit)
{
    for (int i = 0; i < NBUF; i++) {
        if (busy[i]) continue;
        draw(lit, pixel_areas[i]);
        wl_surface_attach(surface, buffers[i], 0, 0);
        wl_surface_damage(surface, 0, 0, W, H);
        wl_surface_commit(surface);
        wl_display_flush(display);
        busy[i] = 1;
        last_lit = lit;
        if (++frames % 60 == 0) fprintf(stderr, "secondary: frame=%u lit=%d drawn=%02d:%02d\n", frames, lit, drawn_hour, drawn_min);
        return 1;
    }
    return 0;
}

static int find_touch(void)
{
    char path[64],name[256];
    for(int i=0;i<64;i++) { snprintf(path,sizeof path,"/dev/input/event%d",i); int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC); if(fd<0)continue; name[0]=0; if(ioctl(fd,EVIOCGNAME(sizeof name),name)>=0 && !strcmp(name,"fts_ts")) { fprintf(stderr,"secondary: touch %s %s\n",path,name); return fd; } close(fd); }
    return -1;
}

/* Update one key=value line in a desktop config file, preserving the rest. */
static void cfg_set_int(const char *path, const char *key, int value)
{
    char tmp[512];
    if(snprintf(tmp,sizeof tmp,"%s.tmp.XXXXXX",path)>=(int)sizeof tmp) return;
    int fd=mkstemp(tmp);
    if(fd<0) return;
    FILE *in=fopen(path,"r"), *out=fdopen(fd,"w");
    if(!out) { if(in) fclose(in); close(fd); unlink(tmp); return; }
    int wrote=0;
    if(in) {
        char line[512];
        while(fgets(line,sizeof line,in)) {
            char k[64]; int v;
            if(sscanf(line,"%63[^=]=%d",k,&v)==2 && !strcmp(k,key)) { fprintf(out,"%s=%d\n",key,value); wrote=1; }
            else fputs(line,out);
        }
        fclose(in);
    }
    if(!wrote) fprintf(out,"%s=%d\n",key,value);
    fflush(out); fsync(fd); fclose(out);
    rename(tmp,path);
}

static void apply_volume(int pct)
{
    char cmd[160];
    snprintf(cmd,sizeof cmd,"sh %s/volume.sh set %d >/dev/null 2>&1",SC,pct);
    if(system(cmd)<0) { /* best effort */ }
    cfg_set_int(SC "/desktop-settings.cfg","volume",pct);
}
static void apply_brightness_pct(void)
{
    int val=sub_max*panel.brightness/100;
    if(val<1) val=1;
    if(val>sub_max) val=sub_max;
    brightness_value=val;
    struct secondary_config cfg;
    if(secondary_config_read(g_config_path,&cfg)==0) {
        cfg.brightness=panel.brightness;
        secondary_config_write(g_config_path,&cfg);
    }
}
static void set_brightness_from_x(int x)
{
    int pct=2+(x-SX)*98/SW;
    if(pct<2) pct=2; else if(pct>100) pct=100;
    if(pct!=panel.brightness) { panel.brightness=pct; apply_brightness_pct(); }
}
static void set_volume_from_x(int x)
{
    int pct=(x-SX)*100/SW;
    if(pct<0) pct=0; else if(pct>100) pct=100;
    if(pct!=panel.volume) {
        panel.volume=pct;
        uint64_t now=ms();
        if(now-last_vol_apply>=100) { apply_volume(pct); last_vol_apply=now; }
    }
}

static void touch_init(touch_t *t)
{ for(int i=0;i<32;i++) t->slots[i]=-1; t->cur_slot=0; t->primary=-1; t->x=t->y=t->down_x=t->down_y=0; }
static int touch_process(touch_t *t, struct input_event *e, int n)
{
    int ev=0;
    for(int i=0;i<n;i++) {
        if(e[i].type==EV_ABS) {
            if(e[i].code==ABS_MT_SLOT) t->cur_slot=e[i].value;
            else if(e[i].code==ABS_MT_TRACKING_ID && t->cur_slot>=0 && t->cur_slot<32) t->slots[t->cur_slot]=e[i].value;
            else if(e[i].code==ABS_MT_POSITION_X && t->cur_slot>=0 && t->cur_slot<32) t->sx[t->cur_slot]=e[i].value;
            else if(e[i].code==ABS_MT_POSITION_Y && t->cur_slot>=0 && t->cur_slot<32) t->sy[t->cur_slot]=e[i].value;
        } else if(e[i].type==EV_SYN && e[i].code==SYN_REPORT) {
            int np=-1;
            for(int s=0;s<32;s++) if(t->slots[s]>=0) { np=s; break; }
            if(np!=t->primary) {
                if(np>=0 && t->primary<0) { t->down_x=t->sx[np]; t->down_y=t->sy[np]; t->x=t->down_x; t->y=t->down_y; ev|=1; }
                else if(np<0 && t->primary>=0) ev|=2;
                t->primary=np;
            } else if(np>=0) { t->x=t->sx[np]; t->y=t->sy[np]; ev|=4; }
        }
    }
    return ev;
}
static void panel_touch_down(panel_t *p, touch_t *t, struct secondary_state *st, uint64_t now)
{
    secondary_touch(st, now);
    int x=t->down_x, y=t->down_y;
    p->active_slider=0; p->dragging=0; p->tap_outside=0; p->animating=0;
    if(p->offset>=-10) {
        if(abs(y-BRIGHT_CY)<28) { p->active_slider=1; set_brightness_from_x(x); }
        else if(abs(y-VOL_CY)<28) { p->active_slider=2; set_volume_from_x(x); }
        else { p->dragging=1; p->drag_start_offset=(int)p->offset; p->drag_start_y=y; if(y>PANEL_H) p->tap_outside=1; }
    } else if(p->offset>-PANEL_H+10) {
        p->dragging=1; p->drag_start_offset=(int)p->offset; p->drag_start_y=y;
    } else {
        if(y<90) { p->dragging=1; p->drag_start_offset=(int)p->offset; p->drag_start_y=y; }
    }
}
static void panel_touch_move(panel_t *p, touch_t *t, uint64_t now)
{
    (void)now;
    if(p->active_slider==1) set_brightness_from_x(t->x);
    else if(p->active_slider==2) set_volume_from_x(t->x);
    else if(p->dragging) {
        int off=p->drag_start_offset+(t->y-p->drag_start_y);
        if(off>0) off=0;
        if(off<-PANEL_H) off=-PANEL_H;
        p->offset=off; p->target=off;
    }
}
static void panel_touch_up(panel_t *p, touch_t *t, uint64_t now)
{
    (void)now;
    if(p->active_slider) { apply_volume(p->volume); apply_brightness_pct(); p->active_slider=0; p->dragging=0; return; }
    if(p->dragging) {
        int moved=abs(t->x-t->down_x)+abs(t->y-t->down_y);
        if(p->tap_outside && moved<14) p->target=-PANEL_H;
        else p->target=(p->offset>-PANEL_H/2)?0:-PANEL_H;
        p->dragging=0;
        p->animating=1; p->anim_start=now; p->anim_from=p->offset;
    }
}
static float ease_out(float t){ return 1.0f-(1.0f-t)*(1.0f-t)*(1.0f-t); }
static void panel_animate(panel_t *p, uint64_t now)
{
    if(!p->animating) return;
    float t=(float)(now-p->anim_start)/(float)ANIM_MS;
    if(t>=1.0f) { p->offset=p->target; p->animating=0; }
    else p->offset=p->anim_from+(p->target-p->anim_from)*ease_out(t);
}

int main(void)
{
    signal(SIGTERM,signal_stop); signal(SIGINT,signal_stop);
    display=wl_display_connect(NULL); if(!display) { fprintf(stderr,"secondary: no wayland\n"); return 1; }
    struct wl_registry *reg=wl_display_get_registry(display); wl_registry_add_listener(reg,&registry_listener,NULL);
    if(wl_display_roundtrip(display)<0 || wl_display_roundtrip(display)<0) return 1;
    for(int i=0;i<count;i++) if(widths[i]==W && heights[i]==H) { if(secondary) { fprintf(stderr,"secondary: ambiguous outputs\n"); return 1; } secondary=outputs[i]; }
    if(!secondary||!compositor||!shm||!wm) { fprintf(stderr,"secondary: missing output or wayland interfaces\n"); return 1; }
    if(FT_Init_FreeType(&ft) || FT_New_Face(ft,SC "/fonts/Inter.ttf",0,&face)) { fprintf(stderr,"secondary: font unavailable\n"); return 1; }
    for (int i = 0; i < NBUF; i++) {
        int fd=memfd_create("secondary-frame",MFD_CLOEXEC); if(fd<0||ftruncate(fd,SIZE)<0) return 1;
        pixel_areas[i]=mmap(NULL,SIZE,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0); if(pixel_areas[i]==MAP_FAILED) return 1;
        struct wl_shm_pool *pool=wl_shm_create_pool(shm,fd,SIZE); buffers[i]=wl_shm_pool_create_buffer(pool,0,W,H,W*4,WL_SHM_FORMAT_XRGB8888); wl_shm_pool_destroy(pool); close(fd);
        wl_buffer_add_listener(buffers[i],&buffer_listener,(void *)(intptr_t)i);
    }
    xdg_wm_base_add_listener(wm,&wm_listener,NULL);
    surface=wl_compositor_create_surface(compositor); wl_surface_add_listener(surface,&surface_listener,NULL); xs=xdg_wm_base_get_xdg_surface(wm,surface); xdg_surface_add_listener(xs,&xs_listener,NULL);
    top=xdg_surface_get_toplevel(xs); xdg_toplevel_add_listener(top,&top_listener,NULL); xdg_toplevel_set_title(top,"StoryCam secondary"); xdg_toplevel_set_fullscreen(top,secondary); wl_surface_commit(surface);
    if(wl_display_roundtrip(display)<0) return 1;
    g_config_path=getenv("STORYCAM_SECONDARY_CONFIG");
    if(!g_config_path || !*g_config_path) g_config_path=SECONDARY_CONFIG_PATH;
    struct secondary_config cfg; secondary_config_read(g_config_path,&cfg);
    char main_bl[128], sub_bl[128]; backlight_paths(main_bl,sizeof main_bl,sub_bl,sizeof sub_bl);
    int saved_sub=sub_bl[0]?read_int(sub_bl,-1):-1;
    char max_path[128]; snprintf(max_path,sizeof max_path,"%s",sub_bl);
    char *last_slash=strrchr(max_path,'/');
    if(last_slash) snprintf(last_slash,(size_t)(max_path+sizeof max_path-last_slash),"/max_brightness");
    sub_max=read_int(max_path,255); if(sub_max<1) sub_max=255;
    panel.offset=-PANEL_H; panel.target=-PANEL_H; panel.animating=0; panel.dragging=0; panel.active_slider=0;
    panel.brightness=cfg.brightness; if(panel.brightness<2) panel.brightness=2; if(panel.brightness>100) panel.brightness=100;
    brightness_value=sub_max*panel.brightness/100; if(brightness_value<1) brightness_value=1;
    /* initial volume follows the desktop's saved value */
    panel.volume=50;
    { FILE *f=fopen(SC "/desktop-settings.cfg","r"); if(f) { char line[64]; int v; while(fgets(line,sizeof line,f)) if(sscanf(line,"volume=%d",&v)==1 && v>=0 && v<=100) { panel.volume=v; break; } fclose(f); } }
    int hardware_sub=-1;
    int main_on=read_int(main_bl,1)>0;
    struct secondary_state state; secondary_init(&state,cfg.enabled,(unsigned)cfg.timeout,main_on,ms());
    int touch=find_touch(); uint64_t next=0, retry=0, render_at=0;
    touch_t tc; touch_init(&tc);
    fprintf(stderr,"secondary: ready %dx%d brightness=%d%% volume=%d%%\n",W,H,panel.brightness,panel.volume);
    while(running) {
        uint64_t now=ms();
        if(now>=next) {
            struct secondary_config fresh; secondary_config_read(g_config_path,&fresh);
            if(fresh.enabled!=cfg.enabled || fresh.timeout!=cfg.timeout) { cfg=fresh; secondary_configure(&state,cfg.enabled,(unsigned)cfg.timeout,now); }
            secondary_primary(&state,read_int(main_bl,1)>0,now);
            secondary_tick(&state,now); next=now+1000;
        }
        panel_animate(&panel,now);
        int wanted=state.lit?brightness_value:0;
        if(wanted!=hardware_sub) {
            if(sub_bl[0] && write_int(sub_bl,wanted)!=0) fprintf(stderr,"secondary: backlight write failed: %s\n",strerror(errno));
            fprintf(stderr,"secondary: lit=%d enabled=%d primary=%d timeout=%u brightness=%d\n",state.lit,state.enabled,state.primary_awake,state.timeout_seconds,brightness_value);
            hardware_sub=wanted;
        }
        int busy_anim=panel.animating||panel.dragging||panel.active_slider;
        if((now>=render_at || state.lit!=last_lit) && configured) {
            render_and_commit(state.lit);
            render_at=now+(busy_anim?16:1000);
        }
        if(touch<0 && now>=retry) { touch=find_touch(); retry=now+3000; }
        struct pollfd p[2]={{wl_display_get_fd(display),POLLIN,0},{touch,POLLIN,0}};
        int rc=poll(p,2,busy_anim?16:100); if(rc<0 && errno!=EINTR) break;
        if(p[0].revents & (POLLERR|POLLHUP)) break;
        if((p[0].revents&POLLIN) && wl_display_dispatch(display)<0) break;
        if(touch>=0 && (p[1].revents & (POLLERR|POLLHUP))) { close(touch); touch=-1; }
        if(touch>=0 && (p[1].revents&POLLIN)) { struct input_event e[64]; ssize_t n=read(touch,e,sizeof e); if(access("/tmp/storycam-screen-locked",F_OK)==0) { memset(&tc,0,sizeof tc); for(int s=0;s<32;s++) tc.slots[s]=-1; tc.primary=-1; panel.dragging=0; panel.active_slider=0; continue; } int ev=touch_process(&tc,e,(int)(n/(ssize_t)sizeof e[0])); if(ev&1) panel_touch_down(&panel,&tc,&state,ms()); if(ev&2) panel_touch_up(&panel,&tc,ms()); if(ev&4) panel_touch_move(&panel,&tc,ms()); }
    }
    if(touch>=0) close(touch);
    if(sub_bl[0] && saved_sub>=0) (void)write_int(sub_bl,saved_sub);
    xdg_toplevel_destroy(top); xdg_surface_destroy(xs); wl_surface_destroy(surface);
    for (int i = 0; i < NBUF; i++) { wl_buffer_destroy(buffers[i]); munmap(pixel_areas[i], SIZE); }
    wl_display_flush(display); wl_display_disconnect(display); FT_Done_Face(face); FT_Done_FreeType(ft); return 0;
}
