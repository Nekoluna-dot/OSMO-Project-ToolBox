/* PAUSED EXPERIMENT, not a working mirror driver. See docs/external-display-copy.md.
 * Single-frame private-xdg GBM color bars were physically confirmed by the user.
 * Continuous capture/mirroring, buffer ownership and cleanup remain unresolved.
 * Never load the rejected client opcode shim into the production desktop.
 */
#define _GNU_SOURCE
#include <wayland-client.h>
#include "xdg_shell_min.h"
#include <gbm.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

struct xout;
static const struct wl_interface xout_if, manager_if, viewport_if, viewporter_if, shooter_if, gbm_if, gbm_params_if, screen_if;
static const struct wl_message screen_req[] = {{"destroy","",NULL},{"create_screen","hhuuui",NULL},{"destroy_screen","",NULL},{"start","",NULL},{"stop","",NULL},{"draw_next","",NULL}};
static const struct wl_message screen_evt[] = {{"created","",NULL},{"failed","",NULL},{"destroyed","",NULL},{"started","",NULL},{"stopped","",NULL},{"buffer_committed","",NULL}};
static const struct wl_interface screen_if = {"screen_capture",1,6,screen_req,6,screen_evt};
static const struct wl_interface *gbm_types[] = {&gbm_params_if};
static const struct wl_message gbm_req[] = {{"destroy","",NULL},{"create_params","n",gbm_types}};
static const struct wl_interface gbm_if = {"gbm_buffer_backend",1,2,gbm_req,0,NULL};
static const struct wl_message gbm_params_req[] = {{"destroy","",NULL},{"create","hhuuui",NULL}};
static const struct wl_interface *gbm_created_types[] = {&wl_buffer_interface};
static const struct wl_message gbm_params_evt[] = {{"created","n",gbm_created_types},{"failed","",NULL}};
static const struct wl_interface gbm_params_if = {"gbm_buffer_params",1,2,gbm_params_req,2,gbm_params_evt};
static const struct wl_interface *xo_types[] = {&xout_if, &wl_output_interface};
static const struct wl_message manager_req[] = {{"destroy","",NULL},{"get_xdg_output","no",xo_types}};
static const struct wl_interface manager_if = {"zxdg_output_manager_v1",2,2,manager_req,0,NULL};
static const struct wl_message xo_req[] = {{"destroy","",NULL}};
static const struct wl_message xo_evt[] = {{"logical_position","ii",NULL},{"logical_size","ii",NULL},
    {"done","",NULL},{"name","2s",NULL},{"description","2s",NULL}};
static const struct wl_interface xout_if = {"zxdg_output_v1",2,1,xo_req,5,xo_evt};
static const struct wl_interface *vp_types[] = {&viewport_if, &wl_surface_interface};
static const struct wl_message vper_req[] = {{"destroy","",NULL},{"get_viewport","no",vp_types}};
static const struct wl_interface viewporter_if = {"wp_viewporter",1,2,vper_req,0,NULL};
static const struct wl_message vp_req[] = {{"destroy","",NULL},{"set_source","ffff",NULL},{"set_destination","ii",NULL}};
static const struct wl_interface viewport_if = {"wp_viewport",1,3,vp_req,0,NULL};
static const struct wl_interface *shot_types[] = {&wl_output_interface,&wl_buffer_interface};
static const struct wl_message shot_req[] = {{"take_shot","oo",shot_types}};
static const struct wl_message shot_evt[] = {{"done","",NULL}};
static const struct wl_interface shooter_if = {"weston_screenshooter",1,1,shot_req,1,shot_evt};

struct output { uint32_t id; struct wl_output *wl; struct wl_proxy *xdg; char name[128];
    int x,y,w,h,mw,mh,transform,scale,removed; };
struct frame { struct wl_buffer *wl; void *map; size_t bytes; int busy; };
static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_subcompositor *subcompositor;
static struct wl_shell *shell;
static struct xdg_wm_base *wm;
static struct wl_shm *shm;
static struct wl_proxy *manager,*viewporter,*shooter,*gbm_backend,*screen_capture;
static struct wl_registry *registry; static uint32_t shooter_id;
static struct output outputs[16];
static int noutputs, failed, sync_done, configured, outstanding=-1, frame_ready=1;
static volatile sig_atomic_t running=1;
static struct wl_surface *parent,*image,*damage_surface;
static struct wl_shell_surface *shell_surface,*damage_shell;
static struct wl_buffer *damage_buffer; static void *damage_map;
static struct wl_subsurface *sub;
static struct wl_proxy *parent_vp,*image_vp;
static struct frame frames[3],black;
struct gframe { struct wl_buffer *wl; struct gbm_bo *bo; uint8_t *pixels; uint32_t stride; int busy; };
static struct gframe gframes[4];
static struct gbm_device *gbm_dev;
static struct gbm_bo *gbm_bos[4];
static int sc_ready;
static struct wl_buffer *gbm_created_buf;
static int gbm_failed, black_w,black_h;
static struct output *source,*target;
static int target_w,target_h,active_frame=-1;
static uint64_t submitted,completed;
static int64_t shot_started;
static const char *test_path;

static int64_t now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (int64_t)t.tv_sec*1000+t.tv_nsec/1000000; }
static void stop(int sig) { (void)sig; running=0; }
static int pump(int ms) {
    while(wl_display_prepare_read(display)!=0) if(wl_display_dispatch_pending(display)<0) return -1;
    int flush=wl_display_flush(display);
    if(flush<0 && errno!=EAGAIN) {wl_display_cancel_read(display); return -1;}
    struct pollfd p={wl_display_get_fd(display), POLLIN | (flush<0 ? POLLOUT : 0),0};
    int r=poll(&p,1,ms);
    if(r>0 && (p.revents&POLLIN)) { if(wl_display_read_events(display)<0) return -1; }
    else wl_display_cancel_read(display);
    if(r>0 && (p.revents&(POLLERR|POLLHUP|POLLNVAL))) return -1;
    return wl_display_dispatch_pending(display);
}
static void sync_cb(void*d,struct wl_callback*c,uint32_t s) {(void)d;(void)s;wl_callback_destroy(c);sync_done=1;}
static const struct wl_callback_listener sync_l={sync_cb};
static int roundtrip_bounded(void) {
    sync_done=0; struct wl_callback *c=wl_display_sync(display);
    wl_callback_add_listener(c,&sync_l,NULL); int64_t end=now_ms()+1200;
    while(running && !sync_done && now_ms()<end) if(pump(30)<0) return -1;
    return sync_done ? 0 : -1;
}
static void gbm_created(void*d,struct wl_proxy*p,struct wl_buffer*b){(void)d;(void)p;gbm_created_buf=b;}
static void gbm_create_failed(void*d,struct wl_proxy*p){(void)d;(void)p;gbm_failed=1;}
static const struct {void(*created)(void*,struct wl_proxy*,struct wl_buffer*);void(*failed)(void*,struct wl_proxy*);} gbm_l={gbm_created,gbm_create_failed};

/* GBM allocation/import parameters came from stock wayland_client_test.
 * Failed SHM experiments do NOT prove DP cannot display SHM surfaces. */
extern int gbm_perform(int operation,...);
static int create_gbm_frame(int i,int w,int h) {
    if(i<0||i>=4||w<1||h<1) return -1;
    int dfd=open("/dev/dri/card0",O_RDWR|O_CLOEXEC);
    if(dfd<0){fprintf(stderr,"gbm open card0 failed: %s\n",strerror(errno));return -1;}
    if(!gbm_dev)gbm_dev=gbm_create_device(dfd);
    if(!gbm_dev){fprintf(stderr,"gbm_create_device failed\n");close(dfd);return -1;}
    struct gbm_bo*bo=gbm_bo_create(gbm_dev,w,h,GBM_FORMAT_ABGR8888,4);
    if(!bo){fprintf(stderr,"gbm_bo_create failed\n");close(dfd);return -1;}
    uint32_t stride=gbm_bo_get_stride(bo);
    int fd=gbm_bo_get_fd(bo);
    int meta_fd=-1;void *map=NULL;
    if(gbm_perform(0x24,bo,&meta_fd)!=0||meta_fd<0)meta_fd=fd;
    if(gbm_perform(0x6,bo,&map)!=0||!map){fprintf(stderr,"gbm CPU map failed fd=%d stride=%u\n",fd,stride);gbm_bo_destroy(bo);close(fd);close(dfd);return -1;}
    struct wl_proxy*params=wl_proxy_marshal_constructor(gbm_backend,1,&gbm_params_if,NULL);
    if(!params){fprintf(stderr,"gbm params proxy failed\n");gbm_bo_destroy(bo);close(dfd);return -1;}
    wl_proxy_add_listener(params,(void(**)(void))&gbm_l,NULL);
    gbm_created_buf=NULL;gbm_failed=0;
    /* fd, metadata fd, width, height, ABGR8888, GBM_BO_USE_RENDERING. */
    wl_proxy_marshal(params,1,fd,meta_fd,w,h,(uint32_t)GBM_FORMAT_ABGR8888,4);
    fprintf(stderr,"gbm create sent fd=%d meta=%d %dx%d stride=%u\n",fd,meta_fd,w,h,stride);
    int rt=roundtrip_bounded();
    fprintf(stderr,"gbm create rt=%d failed=%d buf=%p\n",rt,gbm_failed,(void*)gbm_created_buf);
    if(rt<0||gbm_failed||!gbm_created_buf){wl_proxy_destroy(params);gbm_bo_destroy(bo);close(fd);close(dfd);return -1;}
    wl_proxy_destroy(params);
    memset(map,0,(size_t)stride*h);
    gbm_bos[i]=bo;gframes[i].wl=gbm_created_buf;gframes[i].bo=bo;gframes[i].pixels=map;gframes[i].stride=stride;gframes[i].busy=0;
    if(meta_fd>=0)close(meta_fd);close(fd);close(dfd);return 0;
}
static int sc_created,sc_failed,sc_started,sc_committed;
static void sc_created_cb(void*d,struct wl_proxy*p){(void)d;(void)p;sc_created=1;}
static void sc_failed_cb(void*d,struct wl_proxy*p){(void)d;(void)p;sc_failed=1;}
static void sc_destroyed_cb(void*d,struct wl_proxy*p){(void)d;(void)p;}
static void sc_started_cb(void*d,struct wl_proxy*p){(void)d;(void)p;sc_started=1;}
static void sc_stopped_cb(void*d,struct wl_proxy*p){(void)d;(void)p;}
static void sc_committed_cb(void*d,struct wl_proxy*p){(void)d;(void)p;sc_committed=1;}
static const struct {void(*created)(void*,struct wl_proxy*);void(*failed)(void*,struct wl_proxy*);void(*destroyed)(void*,struct wl_proxy*);void(*started)(void*,struct wl_proxy*);void(*stopped)(void*,struct wl_proxy*);void(*committed)(void*,struct wl_proxy*);} screen_l={sc_created_cb,sc_failed_cb,sc_destroyed_cb,sc_started_cb,sc_stopped_cb,sc_committed_cb};
static int run_screen_test(const char*path) {
    if(!screen_capture||!gbm_backend)return 6;
    if(create_gbm_frame(0,448,712)<0)return 7;
    int fd=gbm_bo_get_fd(gframes[0].bo);int meta=-1;gbm_perform(0x24,gframes[0].bo,&meta);
    wl_proxy_add_listener(screen_capture,(void(**)(void))&screen_l,NULL);
    sc_created=sc_failed=sc_started=sc_committed=0;
    wl_proxy_marshal(screen_capture,1,fd,meta,448,712,(uint32_t)GBM_FORMAT_ABGR8888,4);
    if(roundtrip_bounded()<0||!sc_created||sc_failed){fprintf(stderr,"screen create failed failed=%d created=%d\n",sc_failed,sc_created);return 8;}
    wl_proxy_marshal(screen_capture,3);
    if(roundtrip_bounded()<0||!sc_started){fprintf(stderr,"screen start failed\n");return 8;}
    wl_proxy_marshal(screen_capture,5);
    int64_t end=now_ms()+2500;
    while(!sc_committed&&now_ms()<end){if(pump(20)<0)break;}
    if(!sc_committed){fprintf(stderr,"screen draw timeout started=%d failed=%d\n",sc_started,sc_failed);return 8;}
    FILE*f=fopen(path,"wb");if(!f){fprintf(stderr,"screen output open failed\n");return 8;}
    fprintf(f,"P6\n448 712\n255\n");uint32_t*p=gframes[0].pixels;
    for(int y=0;y<712;y++)for(int x=0;x<448;x++){uint32_t c=p[(size_t)y*gframes[0].stride/4+x];unsigned char rgb[3]={c&255,(c>>8)&255,(c>>16)&255};fwrite(rgb,1,3,f);}
    fclose(f);return 0;
}
static int setup_sc_capture(int w,int h){
    if(!screen_capture||create_gbm_frame(3,w,h)<0)return -1;
    int fd=gbm_bo_get_fd(gframes[3].bo);int meta=-1;gbm_perform(0x24,gframes[3].bo,&meta);
    wl_proxy_add_listener(screen_capture,(void(**)(void))&screen_l,NULL);
    sc_created=sc_failed=sc_started=sc_committed=0;
    wl_proxy_marshal(screen_capture,1,fd,meta,w,h,(uint32_t)GBM_FORMAT_ABGR8888,4);
    if(roundtrip_bounded()<0||!sc_created||sc_failed){fprintf(stderr,"screen create failed\n");return -1;}
    wl_proxy_marshal(screen_capture,3);
    if(roundtrip_bounded()<0||!sc_started){fprintf(stderr,"screen start failed\n");return -1;}
    sc_ready=1;return 0;
}
static int draw_sc_capture(void){
    if(!sc_ready)return -1;
    sc_committed=0;wl_proxy_marshal(screen_capture,5);
    int64_t end=now_ms()+2500;while(!sc_committed&&now_ms()<end)if(pump(10)<0)break;
    return sc_committed?0:-1;
}
static void geometry(void*d,struct wl_output*o,int32_t x,int32_t y,int32_t pw,int32_t ph,int32_t sp,const char*make,const char*model,int32_t tr) {
    (void)o;(void)pw;(void)ph;(void)sp;(void)make;(void)model;struct output*p=d;p->x=x;p->y=y;p->transform=tr;
}
static void mode(void*d,struct wl_output*o,uint32_t flags,int32_t w,int32_t h,int32_t refresh) {
    (void)o;(void)refresh; if(flags&WL_OUTPUT_MODE_CURRENT) {struct output*p=d;p->mw=w;p->mh=h;}
}
static void odone(void*d,struct wl_output*o){(void)d;(void)o;}
static void scale(void*d,struct wl_output*o,int32_t s){(void)o;((struct output*)d)->scale=s;}
static const struct wl_output_listener out_l={.geometry=geometry,.mode=mode,.done=odone,.scale=scale};
static void xpos(void*d,struct wl_proxy*p,int32_t x,int32_t y){(void)p;struct output*o=d;o->x=x;o->y=y;}
static void xsize(void*d,struct wl_proxy*p,int32_t w,int32_t h){(void)p;struct output*o=d;o->w=w;o->h=h;}
static void xdone(void*d,struct wl_proxy*p){(void)d;(void)p;}
static void xname(void*d,struct wl_proxy*p,const char*n){(void)p;snprintf(((struct output*)d)->name,128,"%s",n);}
static void xdesc(void*d,struct wl_proxy*p,const char*n){(void)d;(void)p;(void)n;}
static const struct {void(*pos)(void*,struct wl_proxy*,int32_t,int32_t);void(*size)(void*,struct wl_proxy*,int32_t,int32_t);void(*done)(void*,struct wl_proxy*);void(*name)(void*,struct wl_proxy*,const char*);void(*desc)(void*,struct wl_proxy*,const char*);} xo_l={xpos,xsize,xdone,xname,xdesc};
static void global(void*d,struct wl_registry*r,uint32_t n,const char*i,uint32_t v) {
    (void)d;
    if(!strcmp(i,"wl_compositor")) compositor=wl_registry_bind(r,n,&wl_compositor_interface,v<4?v:4);
    else if(!strcmp(i,"wl_subcompositor")) subcompositor=wl_registry_bind(r,n,&wl_subcompositor_interface,1);
    else if(!strcmp(i,"wl_shell")) shell=wl_registry_bind(r,n,&wl_shell_interface,1);
    else if(!strcmp(i,"xdg_wm_base")) wm=wl_registry_bind(r,n,&xdg_wm_base_interface,1);
    else if(!strcmp(i,"wl_shm")) shm=wl_registry_bind(r,n,&wl_shm_interface,1);
    else if(!strcmp(i,"zxdg_output_manager_v1")) manager=wl_registry_bind(r,n,&manager_if,v<2?v:2);
    else if(!strcmp(i,"wp_viewporter")) viewporter=wl_registry_bind(r,n,&viewporter_if,1);
    else if(!strcmp(i,"weston_screenshooter")) {shooter_id=n;registry=r;shooter=wl_registry_bind(r,n,&shooter_if,1);}
    else if(!strcmp(i,"gbm_buffer_backend")) gbm_backend=wl_registry_bind(r,n,&gbm_if,1);
    else if(!strcmp(i,"screen_capture")) screen_capture=wl_registry_bind(r,n,&screen_if,1);
    else if(!strcmp(i,"wl_output") && noutputs<16) {struct output*o=&outputs[noutputs++];o->id=n;o->scale=1;o->wl=wl_registry_bind(r,n,&wl_output_interface,v<2?v:2);wl_output_add_listener(o->wl,&out_l,o);}
}
static void removed(void*d,struct wl_registry*r,uint32_t n) {(void)d;(void)r;for(int i=0;i<noutputs;i++) if(outputs[i].id==n){outputs[i].removed=1;if(&outputs[i]==source||&outputs[i]==target) running=0;}}
static const struct wl_registry_listener reg_l={global,removed};
static void json_string(const char*s){putchar('"');for(;*s;s++){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<32||c>=127)printf("\\u%04x",c);else putchar(c);}putchar('"');}
static int inventory(void) {
    printf("{\"capture\":%s,\"mirror\":%s,\"outputs\":[",shooter?"true":"false",shell&&viewporter&&subcompositor?"true":"false");int comma=0;
    for(int i=0;i<noutputs;i++){struct output*o=&outputs[i];if(o->removed)continue;if(comma++)putchar(',');printf("{\"name\":");json_string(o->name);
        printf(",\"id\":%u,\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d,\"native_width\":%d,\"native_height\":%d,\"transform\":%d,\"scale\":%d}",o->id,o->x,o->y,o->w,o->h,o->mw,o->mh,o->transform,o->scale);}
    puts("]}");return 0;
}
static void release(void*d,struct wl_buffer*b){(void)b;((struct frame*)d)->busy=0;}
static const struct wl_buffer_listener buffer_l={release};
static int alloc_frame(struct frame*f,int w,int h) {
    if(w<1||h<1||w>8192||h>8192||(size_t)w*h>16777216) return -1;
    f->bytes=(size_t)w*h*4;int fd=memfd_create("storycam-mirror",MFD_CLOEXEC);if(fd<0)return -1;
    if(ftruncate(fd,(off_t)f->bytes)<0){close(fd);return -1;}
    f->map=mmap(NULL,f->bytes,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);if(f->map==MAP_FAILED){close(fd);return -1;}
    struct wl_shm_pool*pool=wl_shm_create_pool(shm,fd,(int)f->bytes);close(fd);
    f->wl=wl_shm_pool_create_buffer(pool,0,w,h,w*4,WL_SHM_FORMAT_XRGB8888);wl_shm_pool_destroy(pool);
    wl_buffer_add_listener(f->wl,&buffer_l,f);return 0;
}
static int alloc_damage_buffer(void){
    int fd=memfd_create("storycam-damage",MFD_CLOEXEC);
    if(fd<0)return -1;
    if(ftruncate(fd,4)<0){close(fd);return -1;}
    damage_map=mmap(NULL,4,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    if(damage_map==MAP_FAILED){close(fd);return -1;}
    *(uint32_t*)damage_map=0;
    struct wl_shm_pool*pool=wl_shm_create_pool(shm,fd,4);close(fd);
    damage_buffer=wl_shm_pool_create_buffer(pool,0,1,1,4,WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);return damage_buffer?0:-1;
}
static void rebind_shooter(void);
static void release_frame(struct frame*f){
    if(f->wl){wl_buffer_destroy(f->wl);f->wl=NULL;}
    if(f->map&&f->map!=MAP_FAILED){munmap(f->map,f->bytes);f->map=NULL;}
    f->bytes=0;f->busy=0;
}
static struct wl_proxy*viewport(struct wl_surface*s){return wl_proxy_marshal_constructor(viewporter,1,&viewport_if,NULL,s);}
static void destination(struct wl_proxy*p,int w,int h){wl_proxy_marshal(p,2,w,h);}
static void source_rect(struct wl_proxy*p,int x,int y,int w,int h){wl_proxy_marshal(p,1,wl_fixed_from_double(x),wl_fixed_from_double(y),wl_fixed_from_double(w),wl_fixed_from_double(h));}
static void layout(int w,int h) {
    if(w<1||h<1||w>8192||h>8192){failed=1;return;}
    target_w=w;target_h=h;
    int iw=w,ih=(int)((int64_t)w*source->h/source->w);
    if(ih>h){ih=h;iw=(int)((int64_t)h*source->w/source->h);}if(iw<1)iw=1;if(ih<1)ih=1;
    /* One surface, no SHM parent: DP needs the GBM buffer attached by the
     * first shot before it can complete a frame. */
    destination(parent_vp,iw,ih);
    wl_surface_damage(parent,0,0,w,h);wl_surface_commit(parent);
    printf("{\"event\":\"layout\",\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d}\n",(w-iw)/2,(h-ih)/2,iw,ih);fflush(stdout);
}
static void ping(void*d,struct wl_shell_surface*s,uint32_t serial){(void)d;wl_shell_surface_pong(s,serial);}
static void configure(void*d,struct wl_shell_surface*s,uint32_t edges,int32_t w,int32_t h){(void)d;(void)s;(void)edges;configured=1;layout(w,h);}
static void damage_ping(void*d,struct wl_shell_surface*s,uint32_t serial){(void)d;wl_shell_surface_pong(s,serial);}
static void damage_cfg(void*d,struct wl_shell_surface*s,uint32_t edges,int32_t w,int32_t h){(void)d;(void)s;(void)edges;(void)w;(void)h;}
static void damage_popup(void*d,struct wl_shell_surface*s){(void)d;(void)s;}
static const struct wl_shell_surface_listener damage_shell_l={damage_ping,damage_cfg,damage_popup};
static void popup_done(void*d,struct wl_shell_surface*s){(void)d;(void)s;running=0;}
static const struct wl_shell_surface_listener shell_l={ping,configure,popup_done};
static void frame_done(void*d,struct wl_callback*c,uint32_t ms){(void)d;(void)ms;wl_callback_destroy(c);
    /* FIXME: a frame callback is NOT wl_buffer.release. This experimental
     * reuse policy is unsafe and must be replaced before enabling mirroring. */
    if(active_frame>=0){gframes[active_frame].busy=0;active_frame=-1;}
    frame_ready=1;completed++;}
static const struct wl_callback_listener frame_l={frame_done};
static void shot_done(void*d,struct wl_proxy*s) {
    (void)d;(void)s;if(outstanding<0){failed=1;return;}int index=outstanding;struct frame*f=&frames[index];outstanding=-1;fprintf(stderr,"shot done frame=%d\n",index);
    if(!running){release_frame(&frames[index]);return;}
    if(test_path){
        FILE*out=fopen(test_path,"wb");if(!out){failed=1;running=0;return;}
        fprintf(out,"P6\n%d %d\n255\n",source->mw,source->mh);
        uint32_t*p=f->map;
        for(int y=0;y<source->mh;y++)for(int x=0;x<source->mw;x++){uint32_t c=p[(size_t)y*source->mw+x];unsigned char rgb[3]={c>>16,c>>8,c};if(fwrite(rgb,1,3,out)!=3)failed=1;}
        if(fclose(out))failed=1;running=0;return;
    }
    /* Copy the captured native frame into a GBM dmabuf. DP scanout on this
     * vendor backend does not complete for wl_shm surfaces. */
    uint32_t *src=f->map,*dst=(uint32_t*)gframes[index].pixels;
    if(!src||!dst){failed=1;return;}
    for(int y=0;y<source->mh;y++)for(int x=0;x<source->mw;x++){
        uint32_t p=src[(size_t)y*source->mw+x];
        /* wl_shm XRGB bytes B,G,R,X -> GBM ABGR bytes R,G,B,A. */
        dst[(size_t)y*gframes[index].stride/4+x]=((p&0xffu)<<16)|(p&0xff00u)|((p>>16)&0xffu)|0xff000000u;
    }
    release_frame(&frames[index]);
    rebind_shooter();
    gframes[index].busy=1;active_frame=index;
    wl_surface_attach(parent,gframes[index].wl,0,0);
    wl_surface_damage(parent,0,0,source->w,source->h);
    wl_surface_damage(parent,0,0,target_w,target_h);
    struct wl_callback*c=wl_surface_frame(parent);wl_callback_add_listener(c,&frame_l,NULL);frame_ready=0;
    wl_surface_commit(parent);submitted++;
    if(submitted==1 || submitted%30==0){printf("{\"event\":\"frames\",\"submitted\":%llu,\"completed\":%llu}\n",(unsigned long long)submitted,(unsigned long long)completed);fflush(stdout);}
}
static const struct {void(*done)(void*,struct wl_proxy*);} shot_l={shot_done};
/* Weston's screenshot resource does not answer a second take_shot from the
 * same client.  Each frame therefore gets a fresh short-lived Wayland client;\n * it writes a PPM into tmpfs and the long-lived mirror copies that to GBM. */
static int capture_helper(int index){
    char self[256],path[]="/tmp/storycam-mirror-frame.ppm";
    ssize_t n=readlink("/proc/self/exe",self,sizeof self-1);if(n<=0)return -1;self[n]=0;
    unlink(path);
    pid_t pid=fork();if(pid<0)return -1;
    if(pid==0){
        int fd=open("/dev/null",O_RDWR);if(fd>=0){dup2(fd,0);dup2(fd,1);dup2(fd,2);if(fd>2)close(fd);}
        execl(self,self,"--source",source->name,"--capture-test",path,(char*)NULL);
        _exit(127);
    }
    int status=0;int64_t end=now_ms()+2000;int done=0;
    while(now_ms()<end){pid_t r=waitpid(pid,&status,WNOHANG);if(r==pid){done=1;break;}if(r<0)break;usleep(10000);}
    if(!done){kill(pid,SIGKILL);waitpid(pid,&status,0);}
    if(!done||!WIFEXITED(status)||WEXITSTATUS(status)!=0){unlink(path);return -1;}
    FILE*f=fopen(path,"rb");if(!f){unlink(path);return -1;}
    int w=0,h=0,max=0;if(fscanf(f,"P6 %d %d %d",&w,&h,&max)!=3||w!=source->mw||h!=source->mh||max!=255){fclose(f);unlink(path);return -1;}
    int ch=fgetc(f);if(ch!=EOF&&ch!='\n'&&ch!='\r'){}while(ch!=EOF&&ch!='\n')ch=fgetc(f);
    uint8_t*rgb=malloc((size_t)w*h*3);
    if(!rgb||fread(rgb,1,(size_t)w*h*3,f)!=(size_t)w*h*3){free(rgb);fclose(f);unlink(path);return -1;}
    fclose(f);unlink(path);
    uint32_t*dst=gframes[index].pixels;
    for(int y=0;y<h;y++)for(int x=0;x<w;x++){uint8_t*r=&rgb[((size_t)y*w+x)*3];dst[(size_t)y*gframes[index].stride/4+x]=(uint32_t)r[0]|((uint32_t)r[1]<<8)|((uint32_t)r[2]<<16)|0xff000000u;}
    free(rgb);return 0;
}
static void rebind_shooter(void){
    if(shooter)wl_proxy_destroy(shooter);
    shooter=NULL;
    if(registry&&shooter_id){shooter=wl_registry_bind(registry,shooter_id,&shooter_if,1);wl_proxy_add_listener(shooter,(void(**)(void))&shot_l,NULL);}
}

static void dp_cfg(void*d,struct wl_shell_surface*s,uint32_t edges,int32_t w,int32_t h){(void)d;(void)s;(void)edges;(void)w;(void)h;}
static const struct wl_shell_surface_listener dp_shell_l={damage_ping,dp_cfg,damage_popup};
static int dp_configured;
static void dp_xs_cfg(void*d,struct xdg_surface*s,uint32_t serial){(void)d;xdg_surface_ack_configure(s,serial);dp_configured=1;fprintf(stderr,"dp xdg configure\n");}
static const struct xdg_surface_listener dp_xs_listener={dp_xs_cfg};
static void dp_top_cfg(void*d,struct xdg_toplevel*t,int32_t w,int32_t h,struct wl_array*states){(void)d;(void)t;(void)states;fprintf(stderr,"dp toplevel configure %dx%d\n",w,h);}
static void dp_top_close(void*d,struct xdg_toplevel*t){(void)d;(void)t;running=0;}
static const struct xdg_toplevel_listener dp_top_listener={dp_top_cfg,dp_top_close,NULL,NULL};
static void dp_wm_ping(void*d,struct xdg_wm_base*m,uint32_t serial){(void)d;xdg_wm_base_pong(m,serial);}
static const struct xdg_wm_base_listener dp_wm_listener={dp_wm_ping};
static int run_dp_test(void){
    if(!target||!compositor||!shell||!gbm_backend||target->w<1||target->h<1){fprintf(stderr,"DP test target absent\n");return 5;}
    if(create_gbm_frame(0,target->w,target->h)<0){fprintf(stderr,"DP test GBM failed\n");return 7;}
    uint32_t*dst=(uint32_t*)gframes[0].pixels;uint32_t colors[]={0xff0000ff,0xff00ff00,0xffff0000,0xffffffff,0xff00ffff,0xffffff00,0xffff00ff};
    for(int y=0;y<target->h;y++)for(int x=0;x<target->w;x++)dst[(size_t)y*gframes[0].stride/4+x]=colors[(x*7)/target->w];
    parent=wl_compositor_create_surface(compositor);
    struct wl_region*empty=wl_compositor_create_region(compositor);wl_surface_set_input_region(parent,empty);wl_region_destroy(empty);
    shell_surface=wl_shell_get_shell_surface(shell,parent);wl_shell_surface_add_listener(shell_surface,&dp_shell_l,NULL);
    wl_shell_surface_set_title(shell_surface,"StoryCam DP test");wl_shell_surface_set_class(shell_surface,"storycam-dp-test");
    wl_shell_surface_set_toplevel(shell_surface);
    wl_surface_attach(parent,gframes[0].wl,0,0);
    wl_surface_damage(parent,0,0,target->w,target->h);
    struct wl_callback*c=wl_surface_frame(parent);wl_callback_add_listener(c,&frame_l,NULL);frame_ready=0;
    wl_surface_commit(parent);
    wl_shell_surface_set_fullscreen(shell_surface,WL_SHELL_SURFACE_FULLSCREEN_METHOD_DEFAULT,0,target->wl);
    int64_t end=now_ms()+20000,last=0;
    printf("{\"event\":\"dp-test\",\"size\":[%d,%d]}\n",target->w,target->h);fflush(stdout);
    while(running&&now_ms()<end){if(pump(20)<0)break;if(now_ms()-last>=1000){printf("{\"event\":\"dp-test-heartbeat\",\"frame_ready\":%d,\"completed\":%llu}\n",frame_ready,(unsigned long long)completed);fflush(stdout);last=now_ms();}}
    return 0;
}


static int run_dp_private(void){
    if(!target||!compositor||!wm||target->w<1||target->h<1){fprintf(stderr,"DP private target absent\n");return 5;}
    if(create_gbm_frame(0,target->w,target->h)<0)return 7;
    uint32_t*dst=(uint32_t*)gframes[0].pixels;uint32_t colors[]={0xff0000ff,0xff00ff00,0xffff0000,0xffffffff,0xff00ffff,0xffffff00,0xffff00ff};
    for(int y=0;y<target->h;y++)for(int x=0;x<target->w;x++)dst[(size_t)y*gframes[0].stride/4+x]=colors[(x*7)/target->w];
    parent=wl_compositor_create_surface(compositor);
    struct wl_region*empty=wl_compositor_create_region(compositor);wl_surface_set_input_region(parent,empty);wl_region_destroy(empty);
    struct xdg_surface*xs=xdg_wm_base_get_xdg_surface(wm,parent);xdg_surface_add_listener(xs,&dp_xs_listener,xs);
    struct xdg_toplevel*top=xdg_surface_get_toplevel(xs);xdg_toplevel_add_listener(top,&dp_top_listener,NULL);
    xdg_toplevel_set_title(top,"StoryCam DP private");
    wl_surface_commit(parent);
    if(roundtrip_bounded()<0||!dp_configured){fprintf(stderr,"DP private configure missing\n");return 8;}
    xdg_toplevel_set_position(top,target->x,target->y);
    wl_surface_attach(parent,gframes[0].wl,0,0);wl_surface_damage(parent,0,0,target->w,target->h);
    struct wl_callback*c=wl_surface_frame(parent);wl_callback_add_listener(c,&frame_l,NULL);frame_ready=0;
    wl_surface_commit(parent);
    int64_t end=now_ms()+20000,last=0;
    printf("{\"event\":\"dp-private\",\"position\":[%d,%d],\"size\":[%d,%d]}\n",target->x,target->y,target->w,target->h);fflush(stdout);
    while(running&&now_ms()<end){if(pump(20)<0)break;if(now_ms()-last>=1000){printf("{\"event\":\"dp-private-heartbeat\",\"frame_ready\":%d,\"completed\":%llu}\n",frame_ready,(unsigned long long)completed);fflush(stdout);last=now_ms();}}
    return 0;
}

int main(int argc,char**argv) {
    const char*src="DSI-1",*dst="DP";int list=0,fps=10;const char*screen_test=NULL;int dp_test=0,dp_private=0;
    for(int i=1;i<argc;i++) {
        if(!strcmp(argv[i],"--inventory")) list=1;
        else if(!strcmp(argv[i],"--capture-test")&&i+1<argc)test_path=argv[++i];
        else if(!strcmp(argv[i],"--screen-test")&&i+1<argc)screen_test=argv[++i];
        else if(!strcmp(argv[i],"--dp-test"))dp_test=1;
        else if(!strcmp(argv[i],"--dp-private"))dp_private=1;
        else if(!strcmp(argv[i],"--source")&&i+1<argc)src=argv[++i];
        else if(!strcmp(argv[i],"--target")&&i+1<argc)dst=argv[++i];
        else if(!strcmp(argv[i],"--fps")&&i+1<argc)fps=atoi(argv[++i]);
        else {fprintf(stderr,"invalid argument\n");return 2;}
    }
#ifdef XDG_SHELL_STANDARD
    if(dp_private){fprintf(stderr,"private xdg requires separate -Private build and stock Weston\n");return 2;}
#else
    if(!list&&!dp_private){fprintf(stderr,"private build only supports --inventory or --dp-private\n");return 2;}
#endif
    if(fps<1||fps>20)return 2;signal(SIGTERM,stop);signal(SIGINT,stop);
    display=wl_display_connect(NULL);if(!display){perror("wayland connect");return 3;}
    struct wl_registry*reg=wl_display_get_registry(display);wl_registry_add_listener(reg,&reg_l,NULL);
    if(roundtrip_bounded()<0||!manager){fprintf(stderr,"output inventory unavailable\n");return 4;}
    for(int i=0;i<noutputs;i++){struct output*o=&outputs[i];o->xdg=wl_proxy_marshal_constructor(manager,1,&xout_if,NULL,o->wl);wl_proxy_add_listener(o->xdg,(void(**)(void))&xo_l,o);}
    if(roundtrip_bounded()<0||roundtrip_bounded()<0)return 4;
    if(wm)xdg_wm_base_add_listener(wm,&dp_wm_listener,NULL);
    if(list)return inventory();
    if(screen_test)return run_screen_test(screen_test);
    for(int i=0;i<noutputs;i++){struct output*o=&outputs[i];if(o->removed)continue;
        if(!strcmp(o->name,src))source=o; if(!strcmp(o->name,dst))target=o;}
    if((dp_test||dp_private)&&!target)for(int i=0;i<noutputs;i++){struct output*o=&outputs[i];if(!o->removed&&!strncmp(o->name,"DP",2)){target=o;break;}}
    if(dp_private)return run_dp_private();
    if(dp_test)return run_dp_test();
    if(test_path){
        if(!source||!shooter||!shm||strncmp(source->name,"DSI-1",5)||alloc_frame(&frames[0],source->mw,source->mh)<0)return 7;
        wl_proxy_add_listener(shooter,(void(**)(void))&shot_l,NULL);outstanding=0;
        fprintf(stderr,"test shot source=%s %dx%d\n",source->name,source->mw,source->mh);
        wl_proxy_marshal(shooter,0,source->wl,frames[0].wl);int64_t end=now_ms()+4000;
        while(running&&!failed&&now_ms()<end)if(pump(20)<0){failed=1;fprintf(stderr,"test pump failed\n");break;}
        if(outstanding>=0){fprintf(stderr,"test shot timeout\n");failed=1;}wl_display_disconnect(display);return failed?8:0;
    }
    /* Name matching is exact in mirror mode: never fall back to the small screen. */
    if(!source||!target||source==target||strncmp(source->name,"DSI-1",5)||strncmp(target->name,"DP",2)) {fprintf(stderr,"source/DP target absent\n");return 5;}
    if(!compositor||!subcompositor||!shell||!shm||!shooter||!viewporter||!gbm_backend||source->w<=0||source->h<=0||source->scale!=1) {fprintf(stderr,"mirror protocol unavailable\n");return 6;}
    wl_proxy_add_listener(shooter,(void(**)(void))&shot_l,NULL);
    int sw=(source->transform&1)?source->mh:source->mw,sh=(source->transform&1)?source->mw:source->mh;
    if(source->scale!=1||sw!=source->w||sh!=source->h){fprintf(stderr,"unsupported capture transform/scale\n");return 6;}
    for(int i=0;i<3;i++)if(alloc_frame(&frames[i],source->mw,source->mh)<0)return 7;
    for(int i=0;i<3;i++)if(create_gbm_frame(i,(source->mw+63)&~63,source->mh)<0){fprintf(stderr,"GBM buffer create failed\n");return 7;}
    if(setup_sc_capture((source->mw+63)&~63,source->mh)<0){fprintf(stderr,"screen capture setup failed\n");return 8;}
    parent=wl_compositor_create_surface(compositor);
    parent_vp=viewport(parent);
    wl_surface_set_buffer_transform(parent,source->transform);
    /* Empty Wayland input region: mirroring must not steal main-screen input.
     * External raw HID routing is a separate, explicitly unfinished feature. */
    struct wl_region*empty=wl_compositor_create_region(compositor);wl_surface_set_input_region(parent,empty);
    damage_surface=wl_compositor_create_surface(compositor);
    if(alloc_damage_buffer()<0)return 7;
    wl_surface_set_input_region(damage_surface,empty);
    damage_shell=wl_shell_get_shell_surface(shell,damage_surface);
    wl_shell_surface_add_listener(damage_shell,&damage_shell_l,NULL);
    wl_shell_surface_set_title(damage_shell,"StoryCam repaint");
    wl_shell_surface_set_toplevel(damage_shell);
    wl_surface_attach(damage_surface,damage_buffer,0,0);
    wl_surface_damage(damage_surface,0,0,1,1);
    wl_surface_commit(damage_surface);
    wl_region_destroy(empty);
    shell_surface=wl_shell_get_shell_surface(shell,parent);wl_shell_surface_add_listener(shell_surface,&shell_l,NULL);
    wl_shell_surface_set_title(shell_surface,"StoryCam mirror");wl_shell_surface_set_class(shell_surface,"storycam-mirror");
    /* wl_shell needs a mapped toplevel before the fullscreen request; the
     * previous order left the surface absent from the DP scene entirely. */
    wl_shell_surface_set_toplevel(shell_surface);
    wl_surface_attach(parent,gframes[0].wl,0,0);
    /* The viewport source must be validated against an attached buffer. */
    wl_surface_damage(parent,0,0,source->w,source->h);
    wl_surface_commit(parent);
    wl_shell_surface_set_fullscreen(shell_surface,WL_SHELL_SURFACE_FULLSCREEN_METHOD_DEFAULT,0,target->wl);
    layout(target->w,target->h);
    int64_t next=now_ms(),last_frame=now_ms(),last_status=now_ms(),next_damage=0;
    while(running&&!failed){
        if(pump(10)<0){fprintf(stderr,"compositor disconnected\n");failed=1;break;}
        int64_t now=now_ms();
        if(now>=next_damage){
            wl_surface_attach(damage_surface,damage_buffer,0,0);
            wl_surface_damage(damage_surface,0,0,1,1);
            wl_surface_commit(damage_surface);
            next_damage=now+100;
        }
        if(outstanding>=0&&now-shot_started>8000){fprintf(stderr,"capture timeout; stopping without compositor restart\n");failed=1;break;}
        if(!frame_ready&&now-last_frame>3000){fprintf(stderr,"DP frame callback timeout\n");failed=1;break;}
        if(frame_ready)last_frame=now;
        if(configured&&frame_ready&&active_frame<0&&now>=next){
            if(draw_sc_capture()<0){fprintf(stderr,"screen capture frame failed\n");failed=1;}
            else for(int i=0;i<3;i++)if(!gframes[i].busy){
                memcpy(gframes[i].pixels,gframes[3].pixels,(size_t)gframes[3].stride*source->mh);
                gframes[i].busy=1;active_frame=i;
                wl_surface_attach(parent,gframes[i].wl,0,0);
                wl_surface_damage(parent,0,0,source->w,source->h);
                wl_surface_damage(parent,0,0,target_w,target_h);
                struct wl_callback*c=wl_surface_frame(parent);wl_callback_add_listener(c,&frame_l,NULL);frame_ready=0;
                wl_surface_commit(parent);submitted++;next=now+1000/fps;break;
            }
        }
        if(!running){if(outstanding>=0){int64_t grace=now+1500;while(running==0&&outstanding>=0&&now_ms()<grace)if(pump(20)<0)break;}break;}
        if(!configured&&now-next>2000){fprintf(stderr,"DP window configure timeout\n");failed=1;break;}
        if(now-last_status>=1000){printf("{\"event\":\"heartbeat\",\"submitted\":%llu,\"completed\":%llu}\n",(unsigned long long)submitted,(unsigned long long)completed);fprintf(stderr,"dbg ready=%d cfg=%d out=%d busy=%d/%d/%d wl=%p/%p/%p\n",frame_ready,configured,outstanding,frames[0].busy,frames[1].busy,frames[2].busy,(void*)frames[0].wl,(void*)frames[1].wl,(void*)frames[2].wl);fflush(stderr);last_status=now;}
    }
    /* Disconnect releases all surfaces/buffers. Never write output state. */
    wl_display_disconnect(display);
    for(int i=0;i<3;i++)if(frames[i].map)munmap(frames[i].map,frames[i].bytes);
    if(black.map)munmap(black.map,black.bytes);
    return failed?8:0;
}
