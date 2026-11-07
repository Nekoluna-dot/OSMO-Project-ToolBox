/* Experimental BSA scan probe. Preload ONLY into this device's bt_bsa_app.
 * Uses its exported client ABI without copying firmware into the repository.
 * Constructor never enters DJI main or touches its private command sockets.
 * No pairing/adapter configuration/power operations. Existing server required.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <stdatomic.h>
#include <time.h>

int storycam_bsa_probe_version(void) { return 1; }
static volatile sig_atomic_t stopped;
static _Atomic unsigned counts[32];
static _Atomic int completed;
/* Prefix verified against THIS firmware's app_disc_display_devices:
 * address at +0, class at +6, bounded name at +9. The launcher SHA256-gates
 * the vendor executable; never assume this layout on another firmware. */
struct device_prefix { unsigned char address[6], device_class[3], name[249]; };
static void stop(int sig) { (void)sig; stopped=1; }
static void discovered(int event, void *data) {
    if ((unsigned)event < 32) atomic_fetch_add(&counts[event], 1);
    if (event == 0 && data) {
        const struct device_prefix *dev=data;
        flockfile(stdout);
        printf("SC_BT_DEVICE ");
        for(int i=0;i<6;i++) printf("%s%02X",i?":":"",dev->address[i]);
        printf(" ");
        for(int i=0;i<249 && dev->name[i];i++) printf("%02x",dev->name[i]);
        printf("\n");
        funlockfile(stdout);
    }
    if(event == 1) atomic_store(&completed,1);
}
static void *symbol(const char *name) {
    void *p=dlsym(RTLD_DEFAULT,name);
    if(!p) { fprintf(stderr,"BSA_PROBE missing symbol: %s\n",name); _exit(2); }
    return p;
}
static void audio_probe_event(int event, void *data) {
    (void)data;
    printf("SC_BT_AUDIO callback=%d\n",event);
}
static int audio_probe(void) {
    /* Layouts audited against the SHA-gated firmware's exported functions. */
    _Alignas(16) unsigned char enable[4096]={0}, reg[4096]={0}, stopbuf[4096]={0};
    int (*ei)(void *)=symbol("BSA_AvEnableInit"), (*en)(void *)=symbol("BSA_AvEnable");
    int (*ri)(void *)=symbol("BSA_AvRegisterInit"), (*regfn)(void *)=symbol("BSA_AvRegister");
    int (*di)(void *)=symbol("BSA_AvDisableInit"), (*disable)(void *)=symbol("BSA_AvDisable");
    int (*dri)(void *)=symbol("BSA_AvDeregisterInit"), (*dereg)(void *)=symbol("BSA_AvDeregister");
    ei(enable);
    void (*cb)(int,void *)=audio_probe_event;
    memcpy(enable+32,&cb,sizeof cb);
    int rc=en(enable);
    printf("SC_BT_AUDIO enable=%d\n",rc);
    if(rc) return rc;
    ri(reg);
    memcpy(reg+4,"StoryCam Bluetooth Audio",24);
    rc=regfn(reg);
    printf("SC_BT_AUDIO register=%d handle=%u uipc=%u\n",rc,reg[2],reg[3]);
    if(!rc) { dri(stopbuf); stopbuf[0]=reg[2]; printf("SC_BT_AUDIO deregister=%d\n",dereg(stopbuf)); }
    di(stopbuf); printf("SC_BT_AUDIO disable=%d\n",disable(stopbuf));
    return rc;
}
__attribute__((constructor)) static void probe(void) {
    const char *action=getenv("STORYCAM_BSA_PROBE");
    if(!action || (strcmp(action,"scan") && strcmp(action,"audio-check") && strcmp(action,"pair"))) return;
    int check_audio=!strcmp(action,"audio-check"), pair=!strcmp(action,"pair");
    unsigned char target[6]={0}; const char *address=getenv("STORYCAM_BSA_ADDR");
    if(pair) {
        if(!address || sscanf(address,"%2hhx:%2hhx:%2hhx:%2hhx:%2hhx:%2hhx",target,target+1,target+2,target+3,target+4,target+5)!=6) _exit(2);
    }
    /* Vendor helpers spawn shell commands: never inject into their children. */
    unsetenv("LD_PRELOAD");
    unsetenv("STORYCAM_BSA_PROBE");
    char exe[256]; ssize_t n=readlink("/proc/self/exe",exe,sizeof exe-1);
    if(n<0) _exit(2);
    exe[n]=0;
    const char *base=strrchr(exe,'/');
    if(!base || strcmp(base+1,"bt_bsa_app")) _exit(2);
    setvbuf(stdout,NULL,_IOLBF,0);
    signal(SIGTERM,stop); signal(SIGINT,stop);
    int (*init)(void)=symbol("app_mgt_init");
    int (*open_mgt)(const char *, void *)=symbol("app_mgt_open");
    int (*close_mgt)(void)=symbol("app_mgt_close");
    int (*scan)(void (*)(int,void *))=symbol("app_disc_start_regular");
    int (*abort_scan)(void)=symbol("app_disc_abort");
    init();
    int rc=open_mgt("/data/misc/bluetooth/",NULL);
    printf("BSA_PROBE open=%d\n",rc);
    if(rc) _exit(3);
    if(check_audio) {
        rc=audio_probe(); close_mgt(); fflush(NULL); _exit(rc?5:0);
    }
    if(pair) {
        int (*bond)(const unsigned char *)=symbol("app_mgr_sec_bond_by_bdaddr");
        rc=scan(discovered);
        printf("SC_BT_PAIR scan=%d\n",rc);
        if(!rc) {
            struct timespec pause={0,100000000};
            for(int i=0;i<60 && !atomic_load(&completed) && !stopped;i++) nanosleep(&pause,NULL);
            int brc=bond(target);
            printf("SC_BT_PAIR bond=%d\n",brc);
            for(int i=0;i<200 && !stopped;i++) nanosleep(&pause,NULL);
            abort_scan();
            close_mgt(); fflush(NULL); _exit(brc?6:0);
        }
        close_mgt(); fflush(NULL); _exit(6);
    }
    rc=scan(discovered);
    printf("BSA_PROBE scan=%d\n",rc);
    if(!rc) {
        struct timespec pause={0,100000000};
        for(int i=0;i<120 && !stopped && !atomic_load(&completed);i++) nanosleep(&pause,NULL);
        if(!atomic_load(&completed)) abort_scan();
    }
    for(int i=0;i<32;i++) if(atomic_load(&counts[i]))
        printf("BSA_PROBE event=%d count=%u\n",i,atomic_load(&counts[i]));
    printf("SC_BT_COMPLETE %d\n",atomic_load(&completed));
    close_mgt();
    fflush(NULL);
    _exit(rc || !atomic_load(&completed)?4:0);
}
