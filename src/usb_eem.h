#ifndef USB_EEM_H
#define USB_EEM_H

#include <stddef.h>
#include <stdint.h>

#include <libusb.h>

typedef struct {
    libusb_context *ctx;
    libusb_device_handle *handle;
    int interface_number;
    uint8_t ep_in;
    uint8_t ep_out;
    uint16_t max_packet_size;

    struct libusb_transfer *rx_transfer;
    uint8_t *rx_buf;
    size_t rx_buf_len;

    void (*on_transfer)(const uint8_t *buf, size_t len, void *ctx);
    void *cb_ctx;

    volatile int stopping;
    volatile int rx_finished;
} usb_eem_dev;

/* Opens the first device matching vid:pid, locates its CDC-EEM interface
 * (class 0x02 / subclass 0x0C / protocol 0x07) by walking descriptors rather
 * than assuming a fixed interface/endpoint numbering, and claims it. */
int usb_eem_open(usb_eem_dev *dev, uint16_t vid, uint16_t pid,
                  void (*on_transfer)(const uint8_t *, size_t, void *), void *cb_ctx);

int usb_eem_start_rx(usb_eem_dev *dev);

/* Fire-and-forget async send; packet contents are copied. */
int usb_eem_send(usb_eem_dev *dev, const uint8_t *packet, size_t len);

void usb_eem_close(usb_eem_dev *dev);

#endif
