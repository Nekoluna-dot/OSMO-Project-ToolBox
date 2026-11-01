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
static void rect(int x,int y,int w,int h,uint32_t color)
{ for(int yy=y; yy<y+h && yy<H; yy++) for(int xx=x;xx<x+w && xx<W;xx++) if(xx>=0 && yy>=0) fb[yy*W+xx]=color; }
static void rounded_rect(int x,int y,int w,int h,int radius,uint32_t color)
{
    for(int yy=0;yy<h;yy++) for(int xx=0;xx<w;xx++) {
        int dx=xx<radius?radius-1-xx:(xx>=w-radius?xx-(w-radius):0);
        int dy=yy<radius?radius-1-yy:(yy>=h-radius?yy-(h-radius):0);
        if(dx*dx+dy*dy<=radius*radius) rect(x+xx,y+yy,1,1,color);
    }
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
static void draw(int lit, uint32_t *dst)
{
    fb=dst;
    memset(fb,0,SIZE);
    if (!lit) return;
    char kernel[16]={0}; FILE *f=fopen(SC "/ui-kernel.cfg","r"); if(f) { (void)fgets(kernel,sizeof kernel,f); fclose(f); }
    int slint=!strncmp(kernel,"slint",5);
    uint32_t accent=slint?0x78b5ff:0xdca44c;
    time_t now=time(NULL); struct tm t; localtime_r(&now,&t);
    drawn_hour=t.tm_hour; drawn_min=t.tm_min;
    char b[64];
    if(slint) { rect(0,0,W,H,0x0c111b); rounded_rect(12,12,318,318,16,0x192331); }
    text(25,39,18,accent,"STORYCAM"); rect(25,52,292,2,slint?0x39495e:0x333333);
    snprintf(b,sizeof b,"%02d:%02d",t.tm_hour,t.tm_min); text(25,142,76,0xf3f1ec,b);
    snprintf(b,sizeof b,"%04d / %02d / %02d",t.tm_year+1900,t.tm_mon+1,t.tm_mday); text(28,177,20,0x999999,b);
    rect(25,202,292,2,0x333333);
    int battery=read_int("/sys/class/power_supply/battery/capacity",-1);
    int temp=read_int("/sys/class/power_supply/battery/temp",-999);
    text(28,238,16,0x999999,"BATTERY");
    if(battery>=0) snprintf(b,sizeof b,"%d%%",battery); else snprintf(b,sizeof b,"--");
    text(28,282,34,0xf3f1ec,b);
    text(188,238,16,0x999999,"TEMP");
    if(temp>-500 && temp<2000) snprintf(b,sizeof b,"%d.%d C",temp/10,abs(temp%10)); else snprintf(b,sizeof b,"-- C");
    text(188,282,26,0xf3f1ec,b);
    text(28,322,13,0x777777,"TOUCH TO WAKE");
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
    const char *config_path=getenv("STORYCAM_SECONDARY_CONFIG");
    if(!config_path || !*config_path) config_path=SECONDARY_CONFIG_PATH;
    struct secondary_config cfg; secondary_config_read(config_path,&cfg);
    char main_bl[128], sub_bl[128]; backlight_paths(main_bl,sizeof main_bl,sub_bl,sizeof sub_bl);
    int saved_sub=sub_bl[0]?read_int(sub_bl,-1):-1;
    char max_path[128]; snprintf(max_path,sizeof max_path,"%s",sub_bl);
    char *last_slash=strrchr(max_path,'/');
    if(last_slash) snprintf(last_slash,(size_t)(max_path+sizeof max_path-last_slash),"/max_brightness");
    int maximum=read_int(max_path,255); if(maximum<1) maximum=255;
    int restore_on=saved_sub>0?saved_sub:(int)((long long)maximum*96/255);
    if(restore_on<1) restore_on=1;
    if(restore_on>maximum) restore_on=maximum;
    int hardware_lit=-1;
    int main_on=read_int(main_bl,1)>0;
    struct secondary_state state; secondary_init(&state,cfg.enabled,(unsigned)cfg.timeout,main_on,ms());
    int touch=find_touch(); uint64_t next=0, retry=0;
    fprintf(stderr,"secondary: ready %dx%d\n",W,H);
    while(running) {
        uint64_t now=ms();
        if(now>=next) {
            struct secondary_config fresh; secondary_config_read(config_path,&fresh);
            if(fresh.enabled!=cfg.enabled || fresh.timeout!=cfg.timeout) { cfg=fresh; secondary_configure(&state,cfg.enabled,(unsigned)cfg.timeout,now); }
            secondary_primary(&state,read_int(main_bl,1)>0,now);
            secondary_tick(&state,now); next=now+1000;
            if(configured) render_and_commit(state.lit);
        }
        if(state.lit!=hardware_lit) {
            /* sysfs only: never send dangerous DCS commands. The panel may
             * ignore sysfs on some firmware; the black frame is the fallback. */
            if(sub_bl[0] && write_int(sub_bl,state.lit?restore_on:0)!=0) fprintf(stderr,"secondary: backlight write failed: %s\n",strerror(errno));
            fprintf(stderr,"secondary: lit=%d enabled=%d primary=%d timeout=%u\n",state.lit,state.enabled,state.primary_awake,state.timeout_seconds);
            hardware_lit=state.lit;
        }
        if(state.lit!=last_lit && configured) render_and_commit(state.lit);
        if(touch<0 && now>=retry) { touch=find_touch(); retry=now+3000; }
        struct pollfd p[2]={{wl_display_get_fd(display),POLLIN,0},{touch,POLLIN,0}};
        int rc=poll(p,2,100); if(rc<0 && errno!=EINTR) break;
        if(p[0].revents & (POLLERR|POLLHUP)) break;
        if((p[0].revents&POLLIN) && wl_display_dispatch(display)<0) break;
        if(touch>=0 && (p[1].revents & (POLLERR|POLLHUP))) { close(touch); touch=-1; }
        if(touch>=0 && (p[1].revents&POLLIN)) { struct input_event e[32]; ssize_t n=read(touch,e,sizeof e); for(ssize_t i=0;i<n/(ssize_t)sizeof e[0];i++) if((e[i].type==EV_KEY && e[i].code==BTN_TOUCH && e[i].value==1) || (e[i].type==EV_ABS && e[i].code==ABS_MT_TRACKING_ID && e[i].value>=0)) secondary_touch(&state,ms()); }
    }
    if(touch>=0) close(touch);
    if(sub_bl[0] && saved_sub>=0) (void)write_int(sub_bl,saved_sub);
    xdg_toplevel_destroy(top); xdg_surface_destroy(xs); wl_surface_destroy(surface);
    for (int i = 0; i < NBUF; i++) { wl_buffer_destroy(buffers[i]); munmap(pixel_areas[i], SIZE); }
    wl_display_flush(display); wl_display_disconnect(display); FT_Done_Face(face); FT_Done_FreeType(ft); return 0;
}
