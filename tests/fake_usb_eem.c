/* Stand-in for src/usb_eem.c's usb_eem_send, used only by the offline
 * bridge test so bridge.c's send path can be exercised without any real
 * USB device. Must not be linked alongside src/usb_eem.c (duplicate
 * symbol). */
#include <string.h>

#include "../src/usb_eem.h"

uint8_t g_last_tx[2048];
size_t g_last_tx_len;

int usb_eem_send(usb_eem_dev *dev, const uint8_t *packet, size_t len)
{
    (void)dev;
    if (len <= sizeof(g_last_tx)) {
        memcpy(g_last_tx, packet, len);
        g_last_tx_len = len;
    }
    return 0;
}
