#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/dhcp_client.h"
#include "../src/eem.h"

static uint8_t captured_frame[2048];
static size_t captured_len;
static int frame_count;

static void capture_frame(const uint8_t *frame, size_t len, void *ctx)
{
    (void)ctx;
    frame_count++;
    if (len <= sizeof(captured_frame)) {
        memcpy(captured_frame, frame, len);
        captured_len = len;
    }
}

static uint8_t captured_reply[64];
static size_t captured_reply_len;

static void capture_reply(const uint8_t *packet, size_t len, void *ctx)
{
    (void)ctx;
    if (len <= sizeof(captured_reply)) {
        memcpy(captured_reply, packet, len);
        captured_reply_len = len;
    }
}

static const uint8_t TEST_MAC[6] = {0x02, 0x00, 0x00, 0xAA, 0xBB, 0xCC};

static void test_round_trip_dhcp_discover(void)
{
    uint8_t eth[600];
    size_t eth_len = dhcp_build_discover(eth, sizeof(eth), TEST_MAC, 0x12345678);
    assert(eth_len > 0);

    uint8_t eem[700];
    size_t eem_len = eem_build_data_packet(eth, eth_len, eem, sizeof(eem));
    assert(eem_len == eth_len + EEM_HEADER_SIZE + EEM_CRC_LEN);

    frame_count = 0;
    captured_len = 0;
    eem_parse_transfer(eem, eem_len, capture_frame, NULL, NULL);

    assert(frame_count == 1);
    assert(captured_len == eth_len);
    assert(memcmp(captured_frame, eth, eth_len) == 0);

    printf("PASS: round-trip DHCPDISCOVER through eem_build_data_packet/eem_parse_transfer\n");
}

static void test_zle_padding_and_skip(void)
{
    uint8_t eth[10];
    for (int i = 0; i < 10; i++) eth[i] = (uint8_t)i;

    uint8_t eem[64];
    size_t eem_len = eem_build_data_packet(eth, sizeof(eth), eem, sizeof(eem));
    assert(eem_len == sizeof(eth) + EEM_HEADER_SIZE + EEM_CRC_LEN); /* 16 bytes */

    /* Force the padding path by pretending max_packet_size == eem_len exactly. */
    size_t padded_len = eem_pad_for_transfer(eem, eem_len, eem_len);
    assert(padded_len == eem_len + EEM_HEADER_SIZE);
    assert(eem[eem_len] == 0 && eem[eem_len + 1] == 0);

    frame_count = 0;
    eem_parse_transfer(eem, padded_len, capture_frame, NULL, NULL);
    assert(frame_count == 1); /* the trailing ZLE must not be seen as a second frame */

    /* Not a multiple of max_packet_size: no padding should be added. */
    size_t unpadded_len = eem_pad_for_transfer(eem, eem_len, eem_len + 1);
    assert(unpadded_len == eem_len);

    printf("PASS: ZLE padding added only when needed, and skipped correctly on receive\n");
}

static void test_bundled_packets(void)
{
    uint8_t eth_a[20], eth_b[30];
    memset(eth_a, 0xAA, sizeof(eth_a));
    memset(eth_b, 0xBB, sizeof(eth_b));

    uint8_t buf[128];
    size_t off = 0;
    off += eem_build_data_packet(eth_a, sizeof(eth_a), buf + off, sizeof(buf) - off);
    off += eem_build_data_packet(eth_b, sizeof(eth_b), buf + off, sizeof(buf) - off);

    frame_count = 0;
    eem_parse_transfer(buf, off, capture_frame, NULL, NULL);
    assert(frame_count == 2);
    assert(captured_len == sizeof(eth_b));
    assert(memcmp(captured_frame, eth_b, sizeof(eth_b)) == 0);

    printf("PASS: two bundled EEM data packets in one transfer are both delivered\n");
}

static void test_echo_command(void)
{
    uint8_t payload[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    uint16_t hdr_val = 0x8000u | ((uint16_t)EEM_CMD_ECHO << 11) | (uint16_t)sizeof(payload);

    uint8_t cmd[2 + sizeof(payload)];
    cmd[0] = (uint8_t)(hdr_val & 0xFF);
    cmd[1] = (uint8_t)(hdr_val >> 8);
    memcpy(cmd + 2, payload, sizeof(payload));

    captured_reply_len = 0;
    eem_parse_transfer(cmd, sizeof(cmd), NULL, capture_reply, NULL);

    assert(captured_reply_len == sizeof(cmd));
    uint16_t reply_hdr = (uint16_t)(captured_reply[0] | (captured_reply[1] << 8));
    assert((reply_hdr & 0x8000) != 0);
    assert(((reply_hdr >> 11) & 0x7) == EEM_CMD_ECHO_RESPONSE);
    assert((reply_hdr & 0x7FF) == sizeof(payload));
    assert(memcmp(captured_reply + 2, payload, sizeof(payload)) == 0);

    printf("PASS: Echo command answered with a correct EchoResponse\n");
}

/* Builds a synthetic server reply (OFFER or ACK) using the same big-endian
 * wire encoding a real DHCP server would use -- deliberately independent of
 * dhcp_client.c's own encoder, so these tests can't pass just because both
 * sides share the same (possibly buggy) byte-order logic. */
static size_t build_server_reply(uint8_t *out, const uint8_t client_mac[6], uint32_t xid,
                                  uint8_t msg_type, uint32_t yiaddr_be, uint32_t server_id_be,
                                  uint32_t netmask_be, uint32_t router_be)
{
    static const uint8_t server_mac[6] = {0xaa, 0xbb, 0xcc, 0x00, 0x11, 0x22};
    static const uint8_t bcast_mac[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};

    uint8_t options[3 + 6 + 6 + 6 + 1];
    size_t n = 0;
    options[n++] = 53; options[n++] = 1; options[n++] = msg_type;
    options[n++] = 1; options[n++] = 4; memcpy(options + n, &netmask_be, 4); n += 4;
    options[n++] = 3; options[n++] = 4; memcpy(options + n, &router_be, 4); n += 4;
    options[n++] = 54; options[n++] = 4; memcpy(options + n, &server_id_be, 4); n += 4;
    options[n++] = 255;

    size_t bootp_len = 236 + 4 + n;
    size_t udp_len = 8 + bootp_len;
    size_t ip_len = 20 + udp_len;
    size_t total = 14 + ip_len;

    memset(out, 0, total);
    uint8_t *p = out;
    memcpy(p, bcast_mac, 6); p += 6;
    memcpy(p, server_mac, 6); p += 6;
    p[0] = 0x08; p[1] = 0x00; p += 2;

    uint8_t *ip = p;
    ip[0] = 0x45;
    ip[2] = (uint8_t)(ip_len >> 8); ip[3] = (uint8_t)ip_len;
    ip[9] = 17;
    p = ip + 20;

    uint8_t *udp = p;
    udp[0] = 0; udp[1] = 67;
    udp[2] = 0; udp[3] = 68;
    udp[4] = (uint8_t)(udp_len >> 8); udp[5] = (uint8_t)udp_len;
    p = udp + 8;

    uint8_t *bootp = p;
    bootp[0] = 2; /* op = BOOTREPLY */
    bootp[1] = 1; bootp[2] = 6;
    bootp[4] = (uint8_t)(xid >> 24); bootp[5] = (uint8_t)(xid >> 16);
    bootp[6] = (uint8_t)(xid >> 8);  bootp[7] = (uint8_t)xid;
    memcpy(bootp + 16, &yiaddr_be, 4);
    memcpy(bootp + 28, client_mac, 6);
    memcpy(bootp + 236, "\x63\x82\x53\x63", 4);
    memcpy(bootp + 240, options, n);

    return total;
}

static uint32_t be_addr(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    uint8_t bytes[4] = {a, b, c, d};
    uint32_t v;
    memcpy(&v, bytes, 4);
    return v;
}

static void test_dhcp_parse_reply_xid_mismatch(void)
{
    uint8_t frame[400];
    /* An asymmetric xid: on a little-endian host, a naive memcpy-based
     * comparison (rather than an explicit big-endian reconstruction) would
     * silently fail this even for a correctly-echoed xid. */
    size_t len = build_server_reply(frame, TEST_MAC, 0x12345678, DHCP_MSG_OFFER,
                                     be_addr(192, 168, 7, 50), be_addr(192, 168, 7, 1),
                                     be_addr(255, 255, 255, 0), be_addr(192, 168, 7, 1));

    dhcp_reply reply;
    dhcp_parse_reply(frame, len, 0x12345678, &reply);
    assert(reply.msg_type == DHCP_MSG_OFFER);

    dhcp_parse_reply(frame, len, 0x87654321, &reply); /* wrong xid */
    assert(reply.msg_type == 0);

    printf("PASS: dhcp_parse_reply matches xid correctly (byte-order-sensitive check)\n");
}

static void test_dhcp_parse_reply_fields(void)
{
    uint32_t yiaddr = be_addr(192, 168, 7, 50);
    uint32_t server_id = be_addr(192, 168, 7, 1);
    uint32_t netmask = be_addr(255, 255, 255, 0);
    uint32_t router = be_addr(192, 168, 7, 1);

    uint8_t frame[400];
    size_t len = build_server_reply(frame, TEST_MAC, 0xAABBCCDD, DHCP_MSG_ACK,
                                     yiaddr, server_id, netmask, router);

    dhcp_reply reply;
    dhcp_parse_reply(frame, len, 0xAABBCCDD, &reply);

    assert(reply.msg_type == DHCP_MSG_ACK);
    assert(reply.yiaddr_be == yiaddr);
    assert(reply.server_id_be == server_id);
    assert(reply.netmask_be == netmask);
    assert(reply.router_be == router);

    printf("PASS: dhcp_parse_reply extracts yiaddr/server-id/netmask/router correctly\n");
}

static int g_sent_count;
static uint8_t g_last_sent[400];
static size_t g_last_sent_len;

static void capture_sent_frame(const uint8_t *frame, size_t len, void *ctx)
{
    (void)ctx;
    g_sent_count++;
    memcpy(g_last_sent, frame, len);
    g_last_sent_len = len;
}

static void test_dhcp_client_full_handshake(void)
{
    dhcp_client c;
    dhcp_client_init(&c, TEST_MAC, capture_sent_frame, NULL);

    g_sent_count = 0;
    dhcp_client_start(&c, 1000);
    assert(g_sent_count == 1);
    assert(c.state == DHCP_CLIENT_WAIT_OFFER);
    /* The DISCOVER's own message-type option should say DISCOVER. */
    assert(g_last_sent[14 + 20 + 8 + 240 + 2] == DHCP_MSG_DISCOVER);

    uint32_t offered_ip = be_addr(192, 168, 7, 50);
    uint32_t server_id = be_addr(192, 168, 7, 1);
    uint32_t netmask = be_addr(255, 255, 255, 0);
    uint32_t router = be_addr(192, 168, 7, 1);

    uint8_t offer[400];
    size_t offer_len = build_server_reply(offer, TEST_MAC, c.xid, DHCP_MSG_OFFER,
                                           offered_ip, server_id, netmask, router);

    int just_bound = dhcp_client_on_frame(&c, offer, offer_len, 1100);
    assert(just_bound == 0);
    assert(c.state == DHCP_CLIENT_WAIT_ACK);
    assert(g_sent_count == 2); /* DISCOVER, then REQUEST */
    assert(g_last_sent[14 + 20 + 8 + 240 + 2] == DHCP_MSG_REQUEST);

    uint8_t ack[400];
    size_t ack_len = build_server_reply(ack, TEST_MAC, c.xid, DHCP_MSG_ACK,
                                         offered_ip, server_id, netmask, router);

    just_bound = dhcp_client_on_frame(&c, ack, ack_len, 1200);
    assert(just_bound == 1);
    assert(c.state == DHCP_CLIENT_BOUND);
    assert(c.bound_ip_be == offered_ip);
    assert(c.server_id_be == server_id);

    /* Bound is sticky: feeding the same ACK again must not re-trigger. */
    just_bound = dhcp_client_on_frame(&c, ack, ack_len, 1300);
    assert(just_bound == 0);

    printf("PASS: full DISCOVER->OFFER->REQUEST->ACK handshake binds exactly once\n");
}

static void test_dhcp_client_retries_on_timeout(void)
{
    dhcp_client c;
    dhcp_client_init(&c, TEST_MAC, capture_sent_frame, NULL);

    g_sent_count = 0;
    dhcp_client_start(&c, 0);
    assert(g_sent_count == 1);

    dhcp_client_poll(&c, 500); /* well before the retry deadline */
    assert(g_sent_count == 1);

    dhcp_client_poll(&c, 10000); /* past it */
    assert(g_sent_count == 2);

    printf("PASS: dhcp_client resends DISCOVER after the retry timeout\n");
}

int main(void)
{
    test_round_trip_dhcp_discover();
    test_zle_padding_and_skip();
    test_bundled_packets();
    test_echo_command();
    test_dhcp_parse_reply_xid_mismatch();
    test_dhcp_parse_reply_fields();
    test_dhcp_client_full_handshake();
    test_dhcp_client_retries_on_timeout();
    printf("all self-tests passed\n");
    return 0;
}
