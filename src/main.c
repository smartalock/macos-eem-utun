#include <arpa/inet.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "bridge.h"
#include "dhcp_client.h"
#include "eem.h"
#include "host_mac.h"
#include "net_dump.h"
#include "usb_eem.h"
#include "utun.h"

#ifndef EEM_BRIDGE_VERSION
#define EEM_BRIDGE_VERSION "dev"
#endif

/* HID Global OMNIKEY reader -- the device this tool was written for. Any
 * other CDC-EEM device can be selected with -d VID:PID. */
#define DEFAULT_VID 0x076b
#define DEFAULT_PID 0x5127

static volatile sig_atomic_t g_stop = 0;
static void on_sigint(int sig)
{
    (void)sig;
    g_stop = 1;
}

static uint32_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000 + (uint64_t)ts.tv_nsec / 1000000);
}

static utun_dev g_utun;
static bridge_ctx g_bridge;
static int g_utun_ready = 0;
static int g_bridge_ready = 0;

/* Learned from the very first EEM frame we ever see -- which, in practice,
 * is always one of the DHCP OFFER/ACK frames, since those arrive well before
 * the bridge is initialized. Tracked here (not just inside bridge_ctx) so
 * that knowledge survives bridge_init()'s memset instead of forcing the
 * bridge to wait for a fresh post-bind frame before it can send anything. */
static uint8_t g_device_mac[6];
static int g_device_mac_known = 0;

static void learn_device_mac(const uint8_t *frame, size_t len)
{
    if (len < 12) return;
    memcpy(g_device_mac, frame + 6, 6);
    g_device_mac_known = 1;
}

/* Fallback if the DHCP server didn't include a subnet mask option at all --
 * doesn't change routing scope in practice (utun is POINTOPOINT, so BSD
 * routes to the explicit peer address regardless of mask -- confirmed
 * empirically), just needs to be *a* valid mask. */
#define DEFAULT_NETMASK_BE htonl(0xFFFFFF00u) /* 255.255.255.0 */

static void configure_bridge(usb_eem_dev *dev, dhcp_client *dhcp)
{
    uint32_t our_ip_be = dhcp->bound_ip_be;
    /* Prefer the DHCP-supplied router; this device's own server doesn't send
     * one, so fall back to the server identifier (option 54), which is the
     * only address DHCP gives us in that case. */
    uint32_t device_ip_be = dhcp->router_be ? dhcp->router_be : dhcp->server_id_be;
    uint32_t mask_be = dhcp->netmask_be ? dhcp->netmask_be : DEFAULT_NETMASK_BE;

    /* inet_ntoa() returns a pointer into one shared static buffer -- never
     * call it more than once per statement, or both pointers end up
     * aliasing whichever call happened to run last. */
    struct in_addr a, b;
    a.s_addr = our_ip_be;
    b.s_addr = device_ip_be;
    char our_ip[INET_ADDRSTRLEN];
    strlcpy(our_ip, inet_ntoa(a), sizeof(our_ip));
    char device_ip[INET_ADDRSTRLEN];
    strlcpy(device_ip, inet_ntoa(b), sizeof(device_ip));

    printf("main: DHCP bound: address=%s device=%s\n", our_ip, device_ip);

    if (!g_utun_ready) {
        printf("main: utun wasn't available, so the bridge can't work this run "
               "(see the utun error above -- try running with sudo)\n");
        return;
    }

    if (utun_set_addr(&g_utun, our_ip_be, device_ip_be, mask_be) != 0) {
        printf("main: failed to configure %s -- try running with sudo\n", g_utun.name);
        return;
    }

    bridge_init(&g_bridge, dev, &g_utun, our_ip_be);
    if (g_device_mac_known) {
        memcpy(g_bridge.device_mac, g_device_mac, 6);
        g_bridge.device_mac_known = 1;
    }
    g_bridge_ready = 1;

    printf("main: open http://%s/ in your browser\n", device_ip);
}

struct usb_ctx {
    usb_eem_dev *dev;
    dhcp_client *dhcp;
};

static void send_eem_reply(const uint8_t *packet, size_t len, void *ctx)
{
    struct usb_ctx *uc = (struct usb_ctx *)ctx;
    usb_eem_send(uc->dev, packet, len);
}

/* dhcp_client only knows how to hand us a built Ethernet frame; wrapping it
 * for the wire is the same 3 steps as bridge.c's relay path, just for a much
 * smaller/rarer message -- not worth sharing a helper across the two files. */
static void send_via_usb(const uint8_t *frame, size_t len, void *ctx)
{
    usb_eem_dev *dev = (usb_eem_dev *)ctx;
    uint8_t eem_packet[EEM_HEADER_SIZE + 512 + EEM_CRC_LEN + 2];
    size_t eem_len = eem_build_data_packet(frame, len, eem_packet, sizeof(eem_packet));
    if (eem_len == 0) return;
    eem_len = eem_pad_for_transfer(eem_packet, eem_len, dev->max_packet_size);
    usb_eem_send(dev, eem_packet, eem_len);
}

static void on_eth_frame(const uint8_t *frame, size_t len, void *ctx)
{
    struct usb_ctx *uc = (struct usb_ctx *)ctx;

    learn_device_mac(frame, len);

    if (g_bridge_ready) {
        bridge_handle_eem_frame(&g_bridge, frame, len);
        return;
    }

    net_dump_frame(frame, len); /* only during DHCP -- goes quiet once bridging starts */

    if (dhcp_client_on_frame(uc->dhcp, frame, len, now_ms())) {
        configure_bridge(uc->dev, uc->dhcp);
    }
}

static void on_usb_transfer(const uint8_t *buf, size_t len, void *ctx)
{
    eem_parse_transfer(buf, len, on_eth_frame, send_eem_reply, ctx);
}

static void usage(FILE *out, const char *prog)
{
    fprintf(out,
            "Usage: %s [-d VID:PID] [-h] [-V]\n"
            "\n"
            "Bridges a USB CDC-EEM device to a new utun interface: gets an address\n"
            "from the device by DHCP, then relays IPv4 between the two. Must be run\n"
            "with sudo (creating and configuring utun requires root).\n"
            "\n"
            "  -d VID:PID  USB vendor:product ID in hex (default %04x:%04x)\n"
            "  -h          show this help and exit\n"
            "  -V          show the version and exit\n",
            prog, DEFAULT_VID, DEFAULT_PID);
}

/* Parses "076b:5127" (hex, optional 0x prefixes). Returns 0 on success. */
static int parse_vid_pid(const char *s, uint16_t *vid, uint16_t *pid)
{
    char *end;
    unsigned long v = strtoul(s, &end, 16);
    if (end == s || *end != ':' || v > 0xFFFF) return -1;
    const char *p_str = end + 1;
    unsigned long p = strtoul(p_str, &end, 16);
    if (end == p_str || *end != '\0' || p > 0xFFFF) return -1;
    *vid = (uint16_t)v;
    *pid = (uint16_t)p;
    return 0;
}

int main(int argc, char **argv)
{
    uint16_t vid = DEFAULT_VID, pid = DEFAULT_PID;

    int opt;
    while ((opt = getopt(argc, argv, "d:hV")) != -1) {
        switch (opt) {
        case 'd':
            if (parse_vid_pid(optarg, &vid, &pid) != 0) {
                fprintf(stderr, "%s: invalid -d value '%s' (expected VID:PID in hex, e.g. 076b:5127)\n",
                        argv[0], optarg);
                return 2;
            }
            break;
        case 'h':
            usage(stdout, argv[0]);
            return 0;
        case 'V':
            printf("eem-bridge %s\n", EEM_BRIDGE_VERSION);
            return 0;
        default:
            usage(stderr, argv[0]);
            return 2;
        }
    }
    if (optind != argc) {
        usage(stderr, argv[0]);
        return 2;
    }

    /* stdout and stderr are interleaved in the log; keep them in order even
     * when redirected to a file. */
    setvbuf(stdout, NULL, _IOLBF, 0);

    signal(SIGINT, on_sigint);

    static const uint8_t mac[6] = HOST_MAC_BYTES;

    usb_eem_dev dev;
    dhcp_client dhcp;
    struct usb_ctx uc = {&dev, &dhcp};

    if (usb_eem_open(&dev, vid, pid, on_usb_transfer, &uc) != 0)
        return 1;

    if (usb_eem_start_rx(&dev) != 0) {
        usb_eem_close(&dev);
        return 1;
    }

    if (utun_open(&g_utun) == 0) {
        g_utun_ready = 1;
    } else {
        fprintf(stderr, "main: continuing without utun -- the DHCP address will still be shown, "
                        "but the bridge will not work this run\n");
    }

    dhcp_client_init(&dhcp, mac, send_via_usb, &dev);
    dhcp_client_start(&dhcp, now_ms());

    while (!g_stop) {
        struct timeval tv = {0, 100000};
        libusb_handle_events_timeout(dev.ctx, &tv);
        dhcp_client_poll(&dhcp, now_ms());
        if (g_bridge_ready)
            bridge_poll_utun(&g_bridge);
    }

    fprintf(stderr, "main: shutting down\n");
    if (g_utun_ready) utun_close(&g_utun);
    usb_eem_close(&dev);
    return 0;
}
