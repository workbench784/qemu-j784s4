/*
 * hwts15.so: LD_PRELOAD shim for linuxptp on TI's am65-cpsw-nuss driver
 * of ti-linux-6.12.y (SDK 11.02, kernel 6.12.57-ti, commit ca77f7291a4f).
 *
 * OURS, not TI's.  TI's driver answers SIOCSHWTSTAMP and SIOCGHWTSTAMP
 * with rx_filter = HWTSTAMP_FILTER_PTP_V2_EVENT | HWTSTAMP_FILTER_PTP_V1_L4_EVENT
 * (12 | 3 = 15, the enum value of HWTSTAMP_FILTER_NTP_ALL) for every PTP
 * filter (drivers/net/ethernet/ti/am65-cpsw-nuss.c, hwtstamp_set/_get;
 * TI commit d21961c "FROMLIST: net: ti: am65-cpsw: Update hw timestamping
 * filter for PTPv1 RX packets", mainline 97248adb5a3b).  linuxptp's
 * sk.c hwts_init() then says "The current filter does not match the
 * required" and the port goes FAULTY.  Mainline fixed the driver in
 * 840c9d13cb1c "net: ethernet: ti: am65-cpsw-nuss: Fix rx_filter value
 * for PTP support": it answers PTP_V2_EVENT (12) for the v2 filters and
 * PTP_V1_L4_EVENT (3) for the v1 ones.  This shim gives ptp4l the answer
 * of the fixed driver: an answered 15 becomes 3 if the last filter asked
 * for was a PTPv1 one, else 12.  Nothing else of the ioctl is changed;
 * the kernel's time stamping is as TI's driver set it up.
 *
 * Freestanding (no libc headers, no libc at link time; errno through
 * the C library's __errno_location at run time):
 *   aarch64-linux-gnu-gcc -O2 -fPIC -shared -nostdlib -ffreestanding \
 *       -Wall -Wl,-z,max-page-size=4096 -Wl,-z,noseparate-code \
 *       -Wl,--build-id=none -s -o hwts15.so hwts15.c
 * Use: LD_PRELOAD=/hwts15.so ptp4l ...
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#define SIOCSHWTSTAMP 0x89b0
#define SIOCGHWTSTAMP 0x89b1
#define NR_ioctl 29                 /* arm64 */
#define FILTER_PTP_V1_L4_EVENT 3
#define FILTER_PTP_V1_L4_DELAY_REQ 5
#define FILTER_PTP_V2_EVENT 12
#define FILTER_TI_BOTH 15           /* 12 | 3, TI's answer */

struct hwtstamp_config {
    int flags;
    int tx_type;
    int rx_filter;
};

struct ifreq_data {                 /* struct ifreq: name, then the union */
    char name[16];
    struct hwtstamp_config *data;
};

extern int *__errno_location(void);

static int asked_v1;

int ioctl(int fd, unsigned long request, ...)
{
    __builtin_va_list ap;
    void *arg;
    int hwts = request == SIOCSHWTSTAMP || request == SIOCGHWTSTAMP;
    struct hwtstamp_config *cfg = 0;

    __builtin_va_start(ap, request);
    arg = __builtin_va_arg(ap, void *);
    __builtin_va_end(ap);

    if (hwts && arg) {
        cfg = ((struct ifreq_data *)arg)->data;
        if (cfg && request == SIOCSHWTSTAMP) {
            asked_v1 = cfg->rx_filter >= FILTER_PTP_V1_L4_EVENT &&
                       cfg->rx_filter <= FILTER_PTP_V1_L4_DELAY_REQ;
        }
    }

    register long x8 __asm__("x8") = NR_ioctl;
    register long x0 __asm__("x0") = fd;
    register long x1 __asm__("x1") = (long)request;
    register long x2 __asm__("x2") = (long)arg;
    __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2)
                     : "memory", "cc");
    if (x0 < 0) {
        *__errno_location() = (int)-x0;
        return -1;
    }
    if (cfg && cfg->rx_filter == FILTER_TI_BOTH) {
        cfg->rx_filter = asked_v1 ? FILTER_PTP_V1_L4_EVENT
                                  : FILTER_PTP_V2_EVENT;
    }
    return (int)x0;
}
