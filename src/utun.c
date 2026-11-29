#include "utun.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/if_utun.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/kern_control.h>
#include <sys/sockio.h>
#include <sys/socket.h>
#include <sys/sys_domain.h>
#include <unistd.h>

int utun_open(utun_dev *ut)
{
    memset(ut, 0, sizeof(*ut));
    ut->fd = -1;

    int fd = socket(PF_SYSTEM, SOCK_DGRAM, SYSPROTO_CONTROL);
    if (fd < 0) {
        perror("utun: socket(PF_SYSTEM)");
        return -1;
    }

    struct ctl_info info;
    memset(&info, 0, sizeof(info));
    strlcpy(info.ctl_name, UTUN_CONTROL_NAME, sizeof(info.ctl_name));
    if (ioctl(fd, CTLIOCGINFO, &info) < 0) {
        perror("utun: ioctl(CTLIOCGINFO)");
        close(fd);
        return -1;
    }

    struct sockaddr_ctl addr;
    memset(&addr, 0, sizeof(addr));
    addr.sc_len = sizeof(addr);
    addr.sc_family = AF_SYSTEM;
    addr.ss_sysaddr = AF_SYS_CONTROL;
    addr.sc_id = info.ctl_id;
    addr.sc_unit = 0; /* 0 = let the kernel assign the next free utunN */

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        if (errno == EPERM)
            fprintf(stderr, "utun: connect() failed: Operation not permitted -- "
                            "re-run this program with sudo\n");
        else
            perror("utun: connect");
        close(fd);
        return -1;
    }

    socklen_t name_len = sizeof(ut->name);
    if (getsockopt(fd, SYSPROTO_CONTROL, UTUN_OPT_IFNAME, ut->name, &name_len) < 0) {
        perror("utun: getsockopt(UTUN_OPT_IFNAME)");
        close(fd);
        return -1;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) {
        perror("utun: fcntl(O_NONBLOCK)");
        close(fd);
        return -1;
    }

    ut->fd = fd;
    fprintf(stderr, "utun: created %s\n", ut->name);
    return 0;
}

int utun_set_addr(utun_dev *ut, uint32_t local_be, uint32_t peer_be, uint32_t mask_be)
{
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) {
        perror("utun: socket(AF_INET)");
        return -1;
    }

    struct ifaliasreq ifra;
    memset(&ifra, 0, sizeof(ifra));
    strlcpy(ifra.ifra_name, ut->name, sizeof(ifra.ifra_name));

    struct sockaddr_in *local = (struct sockaddr_in *)&ifra.ifra_addr;
    local->sin_family = AF_INET;
    local->sin_len = sizeof(*local);
    local->sin_addr.s_addr = local_be;

    /* ifra_broadaddr doubles as the point-to-point peer address on BSD. */
    struct sockaddr_in *peer = (struct sockaddr_in *)&ifra.ifra_broadaddr;
    peer->sin_family = AF_INET;
    peer->sin_len = sizeof(*peer);
    peer->sin_addr.s_addr = peer_be;

    struct sockaddr_in *mask = (struct sockaddr_in *)&ifra.ifra_mask;
    mask->sin_family = AF_INET;
    mask->sin_len = sizeof(*mask);
    mask->sin_addr.s_addr = mask_be;

    if (ioctl(s, SIOCAIFADDR, &ifra) < 0) {
        if (errno == EPERM || errno == EACCES)
            fprintf(stderr, "utun: SIOCAIFADDR failed (%s) -- re-run this program with sudo\n",
                    strerror(errno));
        else
            perror("utun: ioctl(SIOCAIFADDR)");
        close(s);
        return -1;
    }
    close(s);

    struct in_addr a, b, m;
    a.s_addr = local_be;
    b.s_addr = peer_be;
    m.s_addr = mask_be;
    char a_s[INET_ADDRSTRLEN], b_s[INET_ADDRSTRLEN], m_s[INET_ADDRSTRLEN];
    strlcpy(a_s, inet_ntoa(a), sizeof(a_s));
    strlcpy(b_s, inet_ntoa(b), sizeof(b_s));
    strlcpy(m_s, inet_ntoa(m), sizeof(m_s));
    fprintf(stderr, "utun: %s configured: %s --> %s netmask %s\n", ut->name, a_s, b_s, m_s);
    return 0;
}

ssize_t utun_read(utun_dev *ut, uint8_t *buf, size_t cap)
{
    uint8_t raw[2048];
    ssize_t n = read(ut->fd, raw, sizeof(raw));
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
        perror("utun: read");
        return -1;
    }
    if ((size_t)n < 4) return 0;

    uint32_t family;
    memcpy(&family, raw, 4);
    family = ntohl(family);
    if (family != AF_INET) return 0; /* e.g. the automatic IPv6 link-local traffic; not ours */

    size_t plen = (size_t)n - 4;
    if (plen > cap) {
        fprintf(stderr, "utun: packet too large (%zu bytes), dropping\n", plen);
        return 0;
    }
    memcpy(buf, raw + 4, plen);
    return (ssize_t)plen;
}

ssize_t utun_write(utun_dev *ut, const uint8_t *buf, size_t len)
{
    uint8_t raw[2048 + 4];
    if (len + 4 > sizeof(raw)) {
        fprintf(stderr, "utun: packet too large to write (%zu bytes)\n", len);
        return -1;
    }

    uint32_t family = htonl(AF_INET);
    memcpy(raw, &family, 4);
    memcpy(raw + 4, buf, len);

    ssize_t n = write(ut->fd, raw, len + 4);
    if (n < 0) {
        perror("utun: write");
        return -1;
    }
    return n - 4;
}

void utun_close(utun_dev *ut)
{
    if (ut->fd >= 0) close(ut->fd);
    ut->fd = -1;
}
