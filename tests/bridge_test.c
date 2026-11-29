/* Offline (no USB, no real utun) checks of src/bridge.c: the proxy-ARP
 * responder, device-MAC learning, and the two relay directions. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/bridge.h"
#include "../src/eem.h"
#include "../src/host_mac.h"
#include "../src/usb_eem.h"
#include "fake_utun.h"

extern uint8_t g_last_tx[];
extern size_t g_last_tx_len;

static const uint8_t HOST_MAC[6] = HOST_MAC_BYTES;
static const uint8_t DEVICE_MAC[6] = {0xaa, 0xbb, 0xcc, 0x00, 0x11, 0x22};

/* bridge_init only needs a usb_eem_dev for its max_packet_size field --
 * everything in these tests goes through the fake usb_eem_send instead of
 * real USB, so a zeroed dummy is enough. */
static usb_eem_dev *fake_dev(void)
{
    static usb_eem_dev d;
    d.max_packet_size = 64;
    return &d;
}

static uint32_t be_addr(uint8_t a, uint8_t b, uint8_t c, uint8_t d)
{
    uint8_t bytes[4] = {a, b, c, d};
    uint32_t v;
    memcpy(&v, bytes, 4);
    return v;
}

/* Unwraps the last thing bridge.c sent over "EEM", returning a pointer to
 * the Ethernet frame and its length via *out_len. */
static const uint8_t *unwrap_last_tx(size_t *out_len)
{
    assert(g_last_tx_len > EEM_HEADER_SIZE + EEM_CRC_LEN);
    uint16_t hdr = (uint16_t)(g_last_tx[0] | (g_last_tx[1] << 8));
    assert((hdr & 0x8000) == 0);
    *out_len = (size_t)(hdr & 0x3FFF) - EEM_CRC_LEN;
    return g_last_tx + EEM_HEADER_SIZE;
}

static void build_arp_request(uint8_t *out, const uint8_t sender_mac[6], uint32_t sender_ip_be,
                               uint32_t target_ip_be)
{
    static const uint8_t bcast[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    static const uint8_t zero_mac[6] = {0, 0, 0, 0, 0, 0};

    memcpy(out, bcast, 6);
    memcpy(out + 6, sender_mac, 6);
    out[12] = 0x08; out[13] = 0x06;
    out[14] = 0x00; out[15] = 0x01;
    out[16] = 0x08; out[17] = 0x00;
    out[18] = 6;    out[19] = 4;
    out[20] = 0x00; out[21] = 0x01; /* request */
    memcpy(out + 22, sender_mac, 6);
    memcpy(out + 28, &sender_ip_be, 4);
    memcpy(out + 32, zero_mac, 6);
    memcpy(out + 38, &target_ip_be, 4);
}

static void test_arp_proxy_reply_and_mac_learning(void)
{
    bridge_ctx b;
    uint32_t utun_ip = be_addr(192, 168, 7, 51);
    bridge_init(&b, fake_dev(), NULL, utun_ip);

    uint32_t requester_ip = be_addr(192, 168, 7, 1); /* the "device" is asking */
    uint8_t req[42];
    build_arp_request(req, DEVICE_MAC, requester_ip, utun_ip);

    g_last_tx_len = 0;
    bridge_handle_eem_frame(&b, req, sizeof(req));

    assert(b.device_mac_known);
    assert(memcmp(b.device_mac, DEVICE_MAC, 6) == 0);

    size_t reply_len;
    const uint8_t *reply = unwrap_last_tx(&reply_len);
    assert(reply_len == 42);
    assert(memcmp(reply, DEVICE_MAC, 6) == 0);       /* eth dst = original requester */
    assert(memcmp(reply + 6, HOST_MAC, 6) == 0);     /* eth src = us */
    assert(reply[12] == 0x08 && reply[13] == 0x06);
    assert(reply[20] == 0x00 && reply[21] == 0x02);  /* oper = reply */
    assert(memcmp(reply + 22, HOST_MAC, 6) == 0);              /* sender hw = us */
    assert(memcmp(reply + 28, &utun_ip, 4) == 0);              /* sender ip = utun ip */
    assert(memcmp(reply + 32, DEVICE_MAC, 6) == 0);            /* target hw = requester */
    assert(memcmp(reply + 38, &requester_ip, 4) == 0);         /* target ip = requester */

    printf("PASS: ARP request for the utun address gets a correct proxy reply, device MAC learned\n");
}

static void test_arp_for_other_address_is_ignored(void)
{
    bridge_ctx b;
    uint32_t utun_ip = be_addr(192, 168, 7, 51);
    bridge_init(&b, fake_dev(), NULL, utun_ip);

    uint32_t someone_else = be_addr(192, 168, 7, 99); /* nothing we own */
    uint8_t req[42];
    build_arp_request(req, DEVICE_MAC, be_addr(192, 168, 7, 1), someone_else);

    g_last_tx_len = 0;
    bridge_handle_eem_frame(&b, req, sizeof(req));
    assert(g_last_tx_len == 0); /* no reply -- utun can't carry ARP either way */

    printf("PASS: ARP request for an address we don't own gets no reply\n");
}

static void test_ip_relay_is_unconditional(void)
{
    /* Strict point-to-point link: any IPv4 packet from the device goes to
     * utun regardless of its destination address -- there's nothing else on
     * this link it could be for. */
    bridge_ctx b;
    uint32_t utun_ip = be_addr(192, 168, 7, 51);
    bridge_init(&b, fake_dev(), NULL, utun_ip);

    uint8_t frame[14 + 20 + 8];
    memset(frame, 0, sizeof(frame));
    memcpy(frame, HOST_MAC, 6);
    memcpy(frame + 6, DEVICE_MAC, 6);
    frame[12] = 0x08; frame[13] = 0x00; /* IPv4 */
    frame[14] = 0x45; /* version/IHL */
    uint32_t src_ip = be_addr(192, 168, 7, 1);
    uint32_t some_other_dst = be_addr(8, 8, 8, 8); /* not utun_ip, not us -- irrelevant now */
    memcpy(frame + 14 + 12, &src_ip, 4);
    memcpy(frame + 14 + 16, &some_other_dst, 4);

    bridge_handle_eem_frame(&b, frame, sizeof(frame));
    assert(g_utun_last_write_len == sizeof(frame) - 14);
    assert(memcmp(g_utun_last_write, frame + 14, sizeof(frame) - 14) == 0);

    printf("PASS: IPv4 packet is relayed to utun unconditionally, regardless of destination\n");
}

static void test_utun_to_device_relay(void)
{
    bridge_ctx b;
    uint32_t utun_ip = be_addr(192, 168, 7, 51);
    bridge_init(&b, fake_dev(), NULL, utun_ip);
    memcpy(b.device_mac, DEVICE_MAC, 6);
    b.device_mac_known = 1;

    uint8_t ip_pkt[20];
    memset(ip_pkt, 0x42, sizeof(ip_pkt));
    fake_utun_queue_read(ip_pkt, sizeof(ip_pkt));

    g_last_tx_len = 0;
    bridge_poll_utun(&b);

    size_t frame_len;
    const uint8_t *frame = unwrap_last_tx(&frame_len);
    assert(frame_len == 14 + sizeof(ip_pkt));
    assert(memcmp(frame, DEVICE_MAC, 6) == 0);   /* eth dst = device */
    assert(memcmp(frame + 6, HOST_MAC, 6) == 0); /* eth src = us */
    assert(frame[12] == 0x08 && frame[13] == 0x00);
    assert(memcmp(frame + 14, ip_pkt, sizeof(ip_pkt)) == 0);

    printf("PASS: a packet read from utun is relayed to the device, framed with the learned MAC\n");
}

int main(void)
{
    test_arp_proxy_reply_and_mac_learning();
    test_arp_for_other_address_is_ignored();
    test_ip_relay_is_unconditional();
    test_utun_to_device_relay();
    printf("all bridge tests passed\n");
    return 0;
}
