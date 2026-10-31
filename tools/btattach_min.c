/* btattach_min.c — 最小 btattach：把 /dev/ttyHSx 挂成 HCI 传输
 *
 * 为什么要自己写：这台机上没有 bluez（btattach/hciconfig/bluetoothd 全无），
 * 而内核的 hci_uart + btbcm 是**在的**（/sys/module/hci_uart、btbcm 都有），
 * 只缺一个用户态把 tty 的线路规程切到 N_HCI 并把协议告诉内核。
 *
 * 用法:
 *   btattach_min /dev/ttyHS0 bcm 3000000    # 博通（会触发 btbm 固件下载）
 *   btattach_min /dev/ttyHS0 h4  3000000    # 裸 H4
 *   btattach_min /dev/ttyHS0 qca 3000000    # 高通
 *
 * 行为：设置波特率/raw -> TIOCSETD N_HCI -> HCIUARTSETPROTO -> 打印 hci 序号，
 *      然后**一直挂着**（fd 必须保持打开，关掉内核就注销这个 hci 设备）。
 *      收到 HCI 事件按十六进制打到 stdout，方便判断芯片到底有没有回话。
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/select.h>

#ifndef N_HCI
#define N_HCI 15
#endif

#define HCIUARTSETPROTO   _IOW('U', 200, int)
#define HCIUARTGETPROTO   _IOR('U', 201, int)
#define HCIUARTGETDEVICE  _IOR('U', 202, int)

enum { HCI_UART_H4 = 0, HCI_UART_BCSP = 1, HCI_UART_3WIRE = 2, HCI_UART_H4DS = 3,
       HCI_UART_LL = 4, HCI_UART_ATH3K = 5, HCI_UART_INTEL = 6,
       HCI_UART_BCM = 7, HCI_UART_QCA = 8, HCI_UART_AG6XX = 9 };

static volatile sig_atomic_t stop;

static void on_sig(int s) { (void)s; stop = 1; }

static speed_t baud_of(int baud)
{
    switch (baud) {
    case 9600:    return B9600;
    case 19200:   return B19200;
    case 38400:   return B38400;
    case 57600:   return B57600;
    case 115200:  return B115200;
    case 230400:  return B230400;
    case 460800:  return B460800;
    case 500000:  return B500000;
    case 921600:  return B921600;
    case 1000000: return B1000000;
    case 1500000: return B1500000;
    case 2000000: return B2000000;
    case 3000000: return B3000000;
    default:      return B3000000;
    }
}

int main(int argc, char **argv)
{
    const char *dev = argc > 1 ? argv[1] : "/dev/ttyHS0";
    const char *pname = argc > 2 ? argv[2] : "bcm";
    int baud = argc > 3 ? atoi(argv[3]) : 3000000;
    int proto;

    if      (!strcmp(pname, "h4"))   proto = HCI_UART_H4;
    else if (!strcmp(pname, "bcm"))  proto = HCI_UART_BCM;
    else if (!strcmp(pname, "qca"))  proto = HCI_UART_QCA;
    else if (!strcmp(pname, "3wire"))proto = HCI_UART_3WIRE;
    else { fprintf(stderr, "未知协议: %s\n", pname); return 2; }

    signal(SIGINT, on_sig);
    signal(SIGTERM, on_sig);

    int fd = open(dev, O_RDWR | O_NOCTTY);
    if (fd < 0) { fprintf(stderr, "open %s: %s\n", dev, strerror(errno)); return 1; }

    struct termios ti;
    if (tcgetattr(fd, &ti) < 0) { fprintf(stderr, "tcgetattr: %s\n", strerror(errno)); return 1; }
    cfmakeraw(&ti);
    ti.c_cflag |= CLOCAL | CREAD;
    ti.c_cflag &= ~CRTSCTS;
    cfsetospeed(&ti, baud_of(baud));
    cfsetispeed(&ti, baud_of(baud));
    if (tcsetattr(fd, TCSANOW, &ti) < 0) { fprintf(stderr, "tcsetattr: %s\n", strerror(errno)); return 1; }
    tcflush(fd, TCIOFLUSH);

    int ldisc = N_HCI;
    if (ioctl(fd, TIOCSETD, &ldisc) < 0) {
        fprintf(stderr, "TIOCSETD N_HCI: %s（内核没编译 hci_uart 的 tty 线路规程？）\n", strerror(errno));
        return 1;
    }

    int p = proto;
    if (ioctl(fd, HCIUARTSETPROTO, &p) < 0) {
        fprintf(stderr, "HCIUARTSETPROTO %d: %s\n", proto, strerror(errno));
        return 1;
    }

    int idx = -1;
    if (ioctl(fd, HCIUARTGETDEVICE, &idx) < 0)
        fprintf(stderr, "HCIUARTGETDEVICE: %s\n", strerror(errno));
    else
        printf("attached: %s proto=%s baud=%d -> hci%d\n", dev, pname, baud, idx);
    fflush(stdout);

    /* 挂着并把收到的字节打出来（有回话 = 芯片活着） */
    unsigned char buf[512];
    while (!stop) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(fd, &rf);
        struct timeval tv = { 1, 0 };
        int r = select(fd + 1, &rf, NULL, NULL, &tv);
        if (r <= 0) continue;
        ssize_t n = read(fd, buf, sizeof buf);
        if (n <= 0) continue;
        printf("rx %zd:", n);
        for (ssize_t i = 0; i < n && i < 32; i++) printf(" %02x", buf[i]);
        printf("\n");
        fflush(stdout);
    }

    printf("detach\n");
    close(fd);
    return 0;
}
