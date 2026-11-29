#include "dhcp_client.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DHCP_RETRY_MS 4000

/* Each ternary below calls inet_ntoa() at most once before its result is
 * copied out via strlcpy, so there's no risk of the classic bug where two
 * calls in one statement alias inet_ntoa's single shared static buffer. */
static void log_reply(const char *what, const dhcp_reply *r)
{
    struct in_addr yi, mask, gw;
    yi.s_addr = r->yiaddr_be;
    mask.s_addr = r->netmask_be;
    gw.s_addr = r->router_be;

    char yi_s[INET_ADDRSTRLEN], mask_s[INET_ADDRSTRLEN], gw_s[INET_ADDRSTRLEN];
    strlcpy(yi_s, inet_ntoa(yi), sizeof(yi_s));
    strlcpy(mask_s, r->netmask_be ? inet_ntoa(mask) : "(absent)", sizeof(mask_s));
    strlcpy(gw_s, r->router_be ? inet_ntoa(gw) : "(absent)", sizeof(gw_s));

    fprintf(stderr, "dhcp: rx %s yiaddr=%s netmask=%s router=%s\n", what, yi_s, mask_s, gw_s);
}

static uint16_t ip_checksum(const uint8_t *data, size_t len)
{
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < len; i += 2)
        sum += (uint16_t)((data[i] << 8) | data[i + 1]);
    if (len & 1) sum += (uint16_t)(data[len - 1] << 8);
    while (sum >> 16) sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;
}

static uint8_t *put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)(v & 0xFF);
    return p + 2;
}

static uint8_t *put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
    return p + 4;
}

/* Builds the Ethernet+IP+UDP+BOOTP-fixed+magic-cookie envelope common to
 * every DHCP client message, then appends the caller's already-built
 * options block. */
static size_t finish_dhcp_frame(uint8_t *out, size_t cap, const uint8_t mac[6], uint32_t xid,
                                 const uint8_t *options, size_t options_len)
{
    static const uint8_t broadcast_mac[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

    const size_t bootp_len = 236 + 4 + options_len;
    const size_t udp_len = 8 + bootp_len;
    const size_t ip_len = 20 + udp_len;
    const size_t total = 14 + ip_len;

    if (cap < total) return 0;
    memset(out, 0, total);

    uint8_t *p = out;
    memcpy(p, broadcast_mac, 6); p += 6;
    memcpy(p, mac, 6); p += 6;
    p = put_be16(p, 0x0800);

    uint8_t *ip = p;
    ip[0] = 0x45;
    put_be16(ip + 2, (uint16_t)ip_len);
    ip[8] = 64; /* TTL */
    ip[9] = 17; /* UDP */
    put_be32(ip + 12, 0x00000000u); /* src 0.0.0.0 */
    put_be32(ip + 16, 0xFFFFFFFFu); /* dst 255.255.255.255 */
    put_be16(ip + 10, ip_checksum(ip, 20));
    p = ip + 20;

    uint8_t *udp = p;
    put_be16(udp + 0, 68);
    put_be16(udp + 2, 67);
    put_be16(udp + 4, (uint16_t)udp_len);
    p = udp + 8;

    uint8_t *bootp = p;
    bootp[0] = 1; /* op = BOOTREQUEST */
    bootp[1] = 1; /* htype = Ethernet */
    bootp[2] = 6; /* hlen */
    put_be32(bootp + 4, xid);
    put_be16(bootp + 10, 0x8000); /* flags: request a broadcast reply */
    memcpy(bootp + 28, mac, 6);
    memcpy(bootp + 236, "\x63\x82\x53\x63", 4);
    memcpy(bootp + 240, options, options_len);

    return total;
}

size_t dhcp_build_discover(uint8_t *out, size_t cap, const uint8_t mac[6], uint32_t xid)
{
    uint8_t options[] = {
        53, 1, DHCP_MSG_DISCOVER,
        55, 3, 1, 3, 6,
        255,
    };
    return finish_dhcp_frame(out, cap, mac, xid, options, sizeof(options));
}

size_t dhcp_build_request(uint8_t *out, size_t cap, const uint8_t mac[6], uint32_t xid,
                           uint32_t requested_ip_be, uint32_t server_id_be)
{
    uint8_t options[21];
    size_t n = 0;
    options[n++] = 53; options[n++] = 1; options[n++] = DHCP_MSG_REQUEST;
    options[n++] = 50; options[n++] = 4; memcpy(options + n, &requested_ip_be, 4); n += 4;
    options[n++] = 54; options[n++] = 4; memcpy(options + n, &server_id_be, 4); n += 4;
    options[n++] = 55; options[n++] = 3; options[n++] = 1; options[n++] = 3; options[n++] = 6;
    options[n++] = 255;
    return finish_dhcp_frame(out, cap, mac, xid, options, n);
}

void dhcp_parse_reply(const uint8_t *frame, size_t len, uint32_t xid, dhcp_reply *reply)
{
    memset(reply, 0, sizeof(*reply));

    if (len < 14 + 20) return;
    if ((uint16_t)((frame[12] << 8) | frame[13]) != 0x0800) return;

    const uint8_t *ip = frame + 14;
    uint8_t ihl = (uint8_t)((ip[0] & 0x0F) * 4);
    if (ip[9] != 17) return; /* UDP */
    if (len < 14 + (size_t)ihl + 8) return;

    const uint8_t *udp = ip + ihl;
    uint16_t sport = (uint16_t)((udp[0] << 8) | udp[1]);
    uint16_t dport = (uint16_t)((udp[2] << 8) | udp[3]);
    if (!(sport == 67 && dport == 68)) return;

    const uint8_t *bootp = udp + 8;
    size_t bootp_avail = len - (size_t)(bootp - frame);
    if (bootp_avail < 240) return;
    if (memcmp(bootp + 236, "\x63\x82\x53\x63", 4) != 0) return;

    /* xid is generated natively (arc4random(), in dhcp_client_start) but
     * written to the wire big-endian by put_be32 -- unlike the _be address
     * fields, which are opaque blobs shuffled by memcpy on both ends and
     * never compared against a natively-computed value, xid must be
     * reconstructed explicitly to match the value the caller is holding. */
    uint32_t pkt_xid = ((uint32_t)bootp[4] << 24) | ((uint32_t)bootp[5] << 16) |
                        ((uint32_t)bootp[6] << 8) | (uint32_t)bootp[7];
    if (pkt_xid != xid) return;

    memcpy(&reply->yiaddr_be, bootp + 16, 4);

    const uint8_t *opt = bootp + 240;
    const uint8_t *end = frame + len;
    while (opt < end && *opt != 0xFF) {
        uint8_t code = *opt++;
        if (code == 0) continue; /* pad */
        if (opt >= end) break;
        uint8_t olen = *opt++;
        if (opt + olen > end) break;
        switch (code) {
        case 1: if (olen == 4) memcpy(&reply->netmask_be, opt, 4); break;
        case 3: if (olen == 4) memcpy(&reply->router_be, opt, 4); break;
        case 53: if (olen == 1) reply->msg_type = opt[0]; break;
        case 54: if (olen == 4) memcpy(&reply->server_id_be, opt, 4); break;
        default: break;
        }
        opt += olen;
    }
}

void dhcp_client_init(dhcp_client *c, const uint8_t mac[6],
                       void (*send_frame)(const uint8_t *, size_t, void *), void *send_ctx)
{
    memset(c, 0, sizeof(*c));
    memcpy(c->mac, mac, 6);
    c->send_frame = send_frame;
    c->send_ctx = send_ctx;
}

static void send_discover(dhcp_client *c, uint32_t now_ms)
{
    uint8_t frame[350];
    size_t len = dhcp_build_discover(frame, sizeof(frame), c->mac, c->xid);
    if (len) c->send_frame(frame, len, c->send_ctx);
    c->state = DHCP_CLIENT_WAIT_OFFER;
    c->retry_deadline_ms = now_ms + DHCP_RETRY_MS;
}

static void send_request(dhcp_client *c, uint32_t now_ms)
{
    uint8_t frame[350];
    size_t len = dhcp_build_request(frame, sizeof(frame), c->mac, c->xid,
                                     c->bound_ip_be, c->server_id_be);
    if (len) c->send_frame(frame, len, c->send_ctx);
    c->state = DHCP_CLIENT_WAIT_ACK;
    c->retry_deadline_ms = now_ms + DHCP_RETRY_MS;
}

void dhcp_client_start(dhcp_client *c, uint32_t now_ms)
{
    c->xid = arc4random();
    fprintf(stderr, "dhcp: sending DISCOVER\n");
    send_discover(c, now_ms);
}

int dhcp_client_on_frame(dhcp_client *c, const uint8_t *frame, size_t len, uint32_t now_ms)
{
    if (c->state == DHCP_CLIENT_BOUND) return 0;

    dhcp_reply reply;
    dhcp_parse_reply(frame, len, c->xid, &reply);
    if (reply.msg_type == 0) return 0;

    if (c->state == DHCP_CLIENT_WAIT_OFFER && reply.msg_type == DHCP_MSG_OFFER) {
        log_reply("OFFER", &reply);
        c->bound_ip_be = reply.yiaddr_be;
        c->server_id_be = reply.server_id_be;
        c->netmask_be = reply.netmask_be;
        c->router_be = reply.router_be;
        send_request(c, now_ms);
        return 0;
    }

    if (c->state == DHCP_CLIENT_WAIT_ACK) {
        if (reply.msg_type == DHCP_MSG_ACK) {
            log_reply("ACK", &reply);
            c->bound_ip_be = reply.yiaddr_be;
            if (reply.netmask_be) c->netmask_be = reply.netmask_be;
            if (reply.router_be) c->router_be = reply.router_be;
            c->state = DHCP_CLIENT_BOUND;
            return 1;
        }
        if (reply.msg_type == DHCP_MSG_NAK) {
            fprintf(stderr, "dhcp: rx NAK, restarting from DISCOVER\n");
            send_discover(c, now_ms);
        }
    }
    return 0;
}

void dhcp_client_poll(dhcp_client *c, uint32_t now_ms)
{
    if (c->state == DHCP_CLIENT_BOUND) return;
    if ((int32_t)(now_ms - c->retry_deadline_ms) < 0) return;

    fprintf(stderr, "dhcp: no reply, retrying\n");
    if (c->state == DHCP_CLIENT_WAIT_OFFER) send_discover(c, now_ms);
    else send_request(c, now_ms);
}
