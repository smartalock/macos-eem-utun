#ifndef EEM_H
#define EEM_H

#include <stddef.h>
#include <stdint.h>

/* USB CDC-EEM (Ethernet Emulation Model), USB-IF CDC_EEM10.pdf Rev 1.0.
 * Header is a 16-bit little-endian value prepended to every EEM packet. */

#define EEM_HEADER_SIZE 2u
#define EEM_MAX_ETH_LEN 0x3FFFu /* 14-bit length field, includes trailing CRC/sentinel */
#define EEM_CRC_LEN 4u

enum eem_cmd {
    EEM_CMD_ECHO = 0,
    EEM_CMD_ECHO_RESPONSE = 1,
    EEM_CMD_SUSPEND_HINT = 2,
    EEM_CMD_RESPONSE_HINT = 3,
    EEM_CMD_RESPONSE_COMPLETE_HINT = 4,
    EEM_CMD_TICKLE = 5,
};

/* Called once per Ethernet frame extracted from a Data packet (CRC/sentinel
 * bytes already stripped). */
typedef void (*eem_frame_fn)(const uint8_t *frame, size_t len, void *ctx);

/* Called with a ready-to-send raw EEM packet (header + payload) that must be
 * written back to the bulk OUT endpoint verbatim, e.g. an Echo response. */
typedef void (*eem_reply_fn)(const uint8_t *packet, size_t len, void *ctx);

/* Parses every EEM packet in one completed bulk-IN transfer. Per spec, a
 * transfer always contains whole EEM packets -- an EEM packet is never split
 * across transfers -- so this never needs to carry state between calls. */
void eem_parse_transfer(const uint8_t *buf, size_t len,
                         eem_frame_fn on_frame, eem_reply_fn on_reply,
                         void *ctx);

/* Wraps an Ethernet frame into an EEM Data packet using a real CRC32 (not the
 * 0xdeadbeef shortcut -- matches Linux's cdc_eem.c, the one implementation
 * known to interoperate with this device). out must have room for
 * frame_len + EEM_HEADER_SIZE + EEM_CRC_LEN bytes. Returns bytes written, or
 * 0 on error (frame too large / buffer too small). */
size_t eem_build_data_packet(const uint8_t *frame, size_t frame_len,
                              uint8_t *out, size_t out_cap);

/* If len is an exact multiple of max_packet_size, appends a 2-byte
 * Zero-Length EEM packet so the final USB wire packet is short, as required
 * by USB 2.0 5.8.3 to terminate the transfer. out must have room for len + 2
 * bytes regardless of whether padding ends up being added. */
size_t eem_pad_for_transfer(uint8_t *buf, size_t len, size_t max_packet_size);

#endif
