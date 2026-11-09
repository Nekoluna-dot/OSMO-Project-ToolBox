/* Temporary H4 hand-off probe. Existing BSA firmware remains loaded.
 * Restores the UART line discipline and termios on normal exit/signals.
 * Never writes GPIO, controller patchram, camera partitions or baudrate.
 */
#define _DEFAULT_SOURCE
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <termios.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>

#define N_HCI 15
#define HCIUARTSETPROTO _IOW('U', 200, int)
#define HCIUARTSETFLAGS _IOW('U', 203, int)
#define HCIUARTGETDEVICE _IOR('U', 202, int)
static volatile sig_atomic_t done;
static void stop(int n) { (void)n; done=1; }
int main(int argc, char **argv) {
    int hold_seconds=5;
    if(argc<2 || strcmp(argv[1],"--probe-existing-firmware")) {
        fprintf(stderr,"Explicit --probe-existing-firmware [--hold seconds] required; stop BSA first.\n"); return 2;
    }
    if(argc==4 && !strcmp(argv[2],"--hold")) { hold_seconds=atoi(argv[3]); if(hold_seconds<1)hold_seconds=1; }
    else if(argc!=2) { fprintf(stderr,"invalid arguments\n"); return 2; }
    setvbuf(stdout,NULL,_IOLBF,0);
    signal(SIGTERM,stop);signal(SIGINT,stop);
    int fd=open("/dev/ttyHS0",O_RDWR|O_NOCTTY|O_CLOEXEC);
    if(fd<0){perror("open uart");return 1;}
    struct termios saved, raw;
    int old=0, changed=0, rc=1;
    if(tcgetattr(fd,&saved)<0 || ioctl(fd,TIOCGETD,&old)<0){perror("read uart state");goto out;}
    printf("UART speed_code=%lu original_ldisc=%d hold=%ds\n",(unsigned long)cfgetospeed(&saved),old,hold_seconds);
    if(old!=0){fprintf(stderr,"UART already owned by another line discipline\n");goto out;}
    printf("UART cflag=0x%lx hardware_flow=%d\n", (unsigned long)saved.c_cflag, !!(saved.c_cflag & CRTSCTS));
    /* Preserve the vendor's hardware-flow setting instead of forcing RTS/CTS. */
    raw=saved;cfmakeraw(&raw);raw.c_cflag|=CLOCAL|CREAD;
    if(tcsetattr(fd,TCSANOW,&raw)<0){perror("set raw");goto out;}
    int disc=N_HCI;
    if(ioctl(fd,TIOCSETD,&disc)<0){perror("set HCI ldisc");goto restore;}
    changed=1;
    /* Request HCI Reset during Linux initialization rather than only on close.
     * This changes controller runtime state, but does not download firmware. */
    if(ioctl(fd,HCIUARTSETFLAGS,1UL<<1)<0){perror("reset-on-init flag");goto restore;}
    if(ioctl(fd,HCIUARTSETPROTO,0)<0){perror("set H4 protocol");goto restore;}
    int index=ioctl(fd,HCIUARTGETDEVICE);
    printf("HCI registered index=%d\n",index);
    int ctl=socket(31,SOCK_RAW|SOCK_CLOEXEC,1); /* AF_BLUETOOTH / BTPROTO_HCI */
    if(ctl>=0 && index>=0) {
        int result=-1;
        for(int i=0;i<20 && !done;i++) {
            result=ioctl(ctl,_IOW('H',201,int),index);
            if(result==0 || errno==EALREADY) { result=0; break; }
            if(errno!=EBUSY) break;
            usleep(200000);
        }
        if(result<0)perror("HCI power up");
        else { printf("HCI controller initialized successfully\n"); rc=0; }
        close(ctl);
    }
    for(int i=0;i<hold_seconds*10 && !done;i++)usleep(100000);
restore:
    if(changed && ioctl(fd,TIOCSETD,&old)<0)perror("restore ldisc");
    if(tcsetattr(fd,TCSANOW,&saved)<0)perror("restore termios");
out:
    close(fd);return rc;
}
