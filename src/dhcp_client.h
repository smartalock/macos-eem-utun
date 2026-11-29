#ifndef DHCP_CLIENT_H
#define DHCP_CLIENT_H

#include <stddef.h>
#include <stdint.h>

enum {
    DHCP_MSG_DISCOVER = 1,
    DHCP_MSG_OFFER = 2,
    DHCP_MSG_REQUEST = 3,
    DHCP_MSG_ACK = 5,
    DHCP_MSG_NAK = 6,
};

/* Result of parsing a candidate DHCP reply frame. msg_type is 0 if the frame
 * isn't a DHCP reply matching the xid we asked about. */
typedef struct {
    uint8_t msg_type;
    uint32_t yiaddr_be;
    uint32_t server_id_be;
    uint32_t netmask_be; /* 0 if option 1 absent */
    uint32_t router_be;  /* 0 if option 3 absent */
} dhcp_reply;

/* Pure packet building/parsing -- no I/O, no state. Returns bytes written,
 * or 0 on error (buffer too small). */
size_t dhcp_build_discover(uint8_t *out, size_t cap, const uint8_t mac[6], uint32_t xid);
size_t dhcp_build_request(uint8_t *out, size_t cap, const uint8_t mac[6], uint32_t xid,
                           uint32_t requested_ip_be, uint32_t server_id_be);
void dhcp_parse_reply(const uint8_t *frame, size_t len, uint32_t xid, dhcp_reply *reply);

typedef enum {
    DHCP_CLIENT_WAIT_OFFER,
    DHCP_CLIENT_WAIT_ACK,
    DHCP_CLIENT_BOUND,
} dhcp_client_state;

/* One-shot DORA client for a single point-to-point peer: no lease renewal,
 * just DISCOVER -> OFFER -> REQUEST -> ACK, with a plain retry-on-timeout
 * for the in-flight message. */
typedef struct {
    dhcp_client_state state;
    uint8_t mac[6];
    uint32_t xid;
    uint32_t retry_deadline_ms;

    uint32_t bound_ip_be;
    uint32_t server_id_be;
    uint32_t netmask_be;
    uint32_t router_be;

    void (*send_frame)(const uint8_t *frame, size_t len, void *ctx);
    void *send_ctx;
} dhcp_client;

void dhcp_client_init(dhcp_client *c, const uint8_t mac[6],
                       void (*send_frame)(const uint8_t *, size_t, void *), void *send_ctx);

/* Sends the initial DISCOVER. now_ms is the current monotonic time. */
void dhcp_client_start(dhcp_client *c, uint32_t now_ms);

/* Feed every received Ethernet frame here. Returns 1 exactly once -- the
 * call where the client transitions to BOUND -- so the caller can act on
 * bound_ip_be/server_id_be/etc; returns 0 otherwise (including every call
 * after that). */
int dhcp_client_on_frame(dhcp_client *c, const uint8_t *frame, size_t len, uint32_t now_ms);

/* Call every main-loop tick with the current monotonic time; resends the
 * in-flight message if we've waited too long for a reply. */
void dhcp_client_poll(dhcp_client *c, uint32_t now_ms);

#endif
