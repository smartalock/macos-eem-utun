#include "eem.h"

#include <stdio.h>
#include <string.h>
#include <zlib.h>

#define HDR_TYPE_CMD_BIT 0x8000u
#define HDR_BIT14 0x4000u /* bmCRC on Data packets, bmReserved on Command packets */
#define HDR_DATA_LEN_MASK 0x3FFFu
#define HDR_CMD_SHIFT 11
#define HDR_CMD_MASK 0x0007u
#define HDR_CMD_PARAM_MASK 0x07FFu

static uint16_t read_le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void write_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}

static void write_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static size_t build_echo_response(const uint8_t *payload, size_t payload_len,
                                   uint8_t *out, size_t out_cap)
{
    if (payload_len > HDR_CMD_PARAM_MASK || out_cap < EEM_HEADER_SIZE + payload_len)
        return 0;
    uint16_t hdr = HDR_TYPE_CMD_BIT | (EEM_CMD_ECHO_RESPONSE << HDR_CMD_SHIFT) | (uint16_t)payload_len;
    write_le16(out, hdr);
    memcpy(out + EEM_HEADER_SIZE, payload, payload_len);
    return EEM_HEADER_SIZE + payload_len;
}

void eem_parse_transfer(const uint8_t *buf, size_t len,
                         eem_frame_fn on_frame, eem_reply_fn on_reply,
                         void *ctx)
{
    size_t off = 0;

    while (off + EEM_HEADER_SIZE <= len) {
        uint16_t hdr = read_le16(buf + off);

        if (hdr == 0) { /* Zero-Length EEM: pure padding, no payload */
            off += EEM_HEADER_SIZE;
            continue;
        }

        if (hdr & HDR_TYPE_CMD_BIT) {
            if (hdr & HDR_BIT14) {
                fprintf(stderr, "eem: command packet has bmReserved=1, discarding rest of transfer\n");
                return;
            }

            unsigned cmd = (hdr >> HDR_CMD_SHIFT) & HDR_CMD_MASK;
            unsigned param = hdr & HDR_CMD_PARAM_MASK;

            switch (cmd) {
            case EEM_CMD_ECHO: {
                if (off + EEM_HEADER_SIZE + param > len) {
                    fprintf(stderr, "eem: truncated Echo command, stopping\n");
                    return;
                }
                const uint8_t *payload = buf + off + EEM_HEADER_SIZE;
                fprintf(stderr, "eem: rx Echo (%u bytes), replying\n", param);
                if (on_reply) {
                    uint8_t reply[EEM_HEADER_SIZE + HDR_CMD_PARAM_MASK];
                    size_t n = build_echo_response(payload, param, reply, sizeof(reply));
                    if (n) on_reply(reply, n, ctx);
                }
                off += EEM_HEADER_SIZE + param;
                break;
            }
            case EEM_CMD_ECHO_RESPONSE:
                fprintf(stderr, "eem: rx EchoResponse (%u bytes)\n", param);
                off += EEM_HEADER_SIZE + param;
                break;
            case EEM_CMD_SUSPEND_HINT:
                fprintf(stderr, "eem: rx SuspendHint\n");
                off += EEM_HEADER_SIZE;
                break;
            case EEM_CMD_RESPONSE_HINT:
                fprintf(stderr, "eem: rx ResponseHint (%u ms)\n", param);
                off += EEM_HEADER_SIZE;
                break;
            case EEM_CMD_RESPONSE_COMPLETE_HINT:
                fprintf(stderr, "eem: rx ResponseCompleteHint (%u s)\n", param);
                off += EEM_HEADER_SIZE;
                break;
            case EEM_CMD_TICKLE:
                fprintf(stderr, "eem: rx Tickle\n");
                off += EEM_HEADER_SIZE;
                break;
            default:
                fprintf(stderr, "eem: rx reserved command opcode %u, ignoring\n", cmd);
                off += EEM_HEADER_SIZE;
                break;
            }
            continue;
        }

        /* Data packet */
        size_t frame_len = hdr & HDR_DATA_LEN_MASK;

        if (off + EEM_HEADER_SIZE + frame_len > len) {
            fprintf(stderr, "eem: truncated data packet (declared %zu bytes), stopping\n", frame_len);
            return;
        }
        if (frame_len < EEM_CRC_LEN) {
            fprintf(stderr, "eem: data packet shorter than CRC field, skipping\n");
            off += EEM_HEADER_SIZE + frame_len;
            continue;
        }

        /* bmCRC (hdr & HDR_BIT14) isn't checked: USB is already a reliable
         * transport (spec Appendix F), so a mismatch here isn't actionable. */
        const uint8_t *eth = buf + off + EEM_HEADER_SIZE;
        size_t eth_len = frame_len - EEM_CRC_LEN;

        if (on_frame) on_frame(eth, eth_len, ctx);
        off += EEM_HEADER_SIZE + frame_len;
    }
}

size_t eem_build_data_packet(const uint8_t *frame, size_t frame_len,
                              uint8_t *out, size_t out_cap)
{
    size_t total_payload = frame_len + EEM_CRC_LEN;
    if (total_payload > EEM_MAX_ETH_LEN) return 0;
    if (out_cap < EEM_HEADER_SIZE + total_payload) return 0;

    uint16_t hdr = HDR_BIT14 | (uint16_t)total_payload;
    write_le16(out, hdr);
    memcpy(out + EEM_HEADER_SIZE, frame, frame_len);

    /* zlib's crc32(0, ...) applies the standard init/final XOR internally,
     * making it bit-identical to Linux's crc32_le(~0, ...) followed by ~crc. */
    uint32_t crc = (uint32_t)crc32(0L, frame, (uInt)frame_len);
    write_le32(out + EEM_HEADER_SIZE + frame_len, crc);

    return EEM_HEADER_SIZE + total_payload;
}

size_t eem_pad_for_transfer(uint8_t *buf, size_t len, size_t max_packet_size)
{
    if (max_packet_size != 0 && len % max_packet_size == 0) {
        write_le16(buf + len, 0);
        return len + EEM_HEADER_SIZE;
    }
    return len;
}
