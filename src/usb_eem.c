#include "usb_eem.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EEM_SUBCLASS 0x0C
#define EEM_PROTOCOL 0x07

static int find_eem_interface(libusb_device *device,
                               int *out_iface, uint8_t *out_ep_in,
                               uint8_t *out_ep_out, uint16_t *out_max_packet)
{
    struct libusb_config_descriptor *cfg;
    if (libusb_get_active_config_descriptor(device, &cfg) != 0)
        return -1;

    int found = -1;
    for (int i = 0; i < cfg->bNumInterfaces && found < 0; i++) {
        const struct libusb_interface *iface = &cfg->interface[i];
        for (int a = 0; a < iface->num_altsetting; a++) {
            const struct libusb_interface_descriptor *alt = &iface->altsetting[a];
            if (alt->bInterfaceClass != LIBUSB_CLASS_COMM ||
                alt->bInterfaceSubClass != EEM_SUBCLASS ||
                alt->bInterfaceProtocol != EEM_PROTOCOL)
                continue;

            uint8_t ep_in = 0, ep_out = 0;
            uint16_t max_packet = 0;
            for (int e = 0; e < alt->bNumEndpoints; e++) {
                const struct libusb_endpoint_descriptor *ep = &alt->endpoint[e];
                if ((ep->bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) != LIBUSB_TRANSFER_TYPE_BULK)
                    continue;
                if (ep->bEndpointAddress & LIBUSB_ENDPOINT_IN)
                    ep_in = ep->bEndpointAddress;
                else
                    ep_out = ep->bEndpointAddress;
                max_packet = ep->wMaxPacketSize;
            }
            if (ep_in && ep_out) {
                found = alt->bInterfaceNumber;
                *out_ep_in = ep_in;
                *out_ep_out = ep_out;
                *out_max_packet = max_packet;
            }
            break;
        }
    }

    libusb_free_config_descriptor(cfg);
    if (found < 0) return -1;
    *out_iface = found;
    return 0;
}

static void LIBUSB_CALL on_rx_complete(struct libusb_transfer *xfer)
{
    usb_eem_dev *dev = (usb_eem_dev *)xfer->user_data;

    if (dev->stopping) {
        dev->rx_finished = 1;
        return;
    }

    if (xfer->status == LIBUSB_TRANSFER_COMPLETED && xfer->actual_length > 0) {
        if (dev->on_transfer)
            dev->on_transfer(xfer->buffer, (size_t)xfer->actual_length, dev->cb_ctx);
    } else if (xfer->status != LIBUSB_TRANSFER_COMPLETED) {
        fprintf(stderr, "usb_eem: rx transfer failed: %s\n", libusb_error_name(xfer->status));
    }

    if (libusb_submit_transfer(xfer) != 0)
        fprintf(stderr, "usb_eem: failed to resubmit rx transfer\n");
}

static void LIBUSB_CALL on_tx_complete(struct libusb_transfer *xfer)
{
    if (xfer->status != LIBUSB_TRANSFER_COMPLETED)
        fprintf(stderr, "usb_eem: tx transfer failed: %s\n", libusb_error_name(xfer->status));
    free(xfer->buffer);
    libusb_free_transfer(xfer);
}

int usb_eem_open(usb_eem_dev *dev, uint16_t vid, uint16_t pid,
                  void (*on_transfer)(const uint8_t *, size_t, void *), void *cb_ctx)
{
    memset(dev, 0, sizeof(*dev));
    dev->on_transfer = on_transfer;
    dev->cb_ctx = cb_ctx;

    if (libusb_init(&dev->ctx) != 0) {
        fprintf(stderr, "usb_eem: libusb_init failed\n");
        return -1;
    }

    libusb_device **list;
    ssize_t n = libusb_get_device_list(dev->ctx, &list);
    if (n < 0) {
        fprintf(stderr, "usb_eem: libusb_get_device_list failed\n");
        libusb_exit(dev->ctx);
        return -1;
    }

    libusb_device *target = NULL;
    int iface = -1;
    uint8_t ep_in = 0, ep_out = 0;
    uint16_t max_packet = 0;

    for (ssize_t i = 0; i < n; i++) {
        struct libusb_device_descriptor desc;
        if (libusb_get_device_descriptor(list[i], &desc) != 0) continue;
        if (desc.idVendor != vid || desc.idProduct != pid) continue;
        if (find_eem_interface(list[i], &iface, &ep_in, &ep_out, &max_packet) == 0) {
            target = list[i];
            break;
        }
    }

    if (!target) {
        fprintf(stderr, "usb_eem: no %04x:%04x device with a CDC-EEM interface found\n", vid, pid);
        libusb_free_device_list(list, 1);
        libusb_exit(dev->ctx);
        return -1;
    }

    int rc = libusb_open(target, &dev->handle);
    libusb_free_device_list(list, 1);
    if (rc != 0) {
        fprintf(stderr, "usb_eem: libusb_open failed: %s\n", libusb_error_name(rc));
        libusb_exit(dev->ctx);
        return -1;
    }

    rc = libusb_claim_interface(dev->handle, iface);
    if (rc != 0) {
        fprintf(stderr, "usb_eem: libusb_claim_interface(%d) failed: %s\n", iface, libusb_error_name(rc));
        libusb_close(dev->handle);
        libusb_exit(dev->ctx);
        return -1;
    }

    dev->interface_number = iface;
    dev->ep_in = ep_in;
    dev->ep_out = ep_out;
    dev->max_packet_size = max_packet;

    fprintf(stderr, "usb_eem: claimed interface %d (ep_in=0x%02x ep_out=0x%02x max_packet=%u)\n",
            iface, ep_in, ep_out, max_packet);
    return 0;
}

int usb_eem_start_rx(usb_eem_dev *dev)
{
    /* Comfortably above EEM_MAX_ETH_LEN so one transfer is never truncated. */
    dev->rx_buf_len = 17000;
    dev->rx_buf = malloc(dev->rx_buf_len);
    if (!dev->rx_buf) return -1;

    dev->rx_transfer = libusb_alloc_transfer(0);
    if (!dev->rx_transfer) return -1;

    libusb_fill_bulk_transfer(dev->rx_transfer, dev->handle, dev->ep_in,
                               dev->rx_buf, (int)dev->rx_buf_len,
                               on_rx_complete, dev, 0);

    int rc = libusb_submit_transfer(dev->rx_transfer);
    if (rc != 0) {
        fprintf(stderr, "usb_eem: failed to submit initial rx transfer: %s\n", libusb_error_name(rc));
        return -1;
    }
    return 0;
}

int usb_eem_send(usb_eem_dev *dev, const uint8_t *packet, size_t len)
{
    uint8_t *copy = malloc(len);
    if (!copy) return -1;
    memcpy(copy, packet, len);

    struct libusb_transfer *xfer = libusb_alloc_transfer(0);
    if (!xfer) {
        free(copy);
        return -1;
    }

    libusb_fill_bulk_transfer(xfer, dev->handle, dev->ep_out,
                               copy, (int)len, on_tx_complete, NULL, 0);

    int rc = libusb_submit_transfer(xfer);
    if (rc != 0) {
        fprintf(stderr, "usb_eem: failed to submit tx transfer: %s\n", libusb_error_name(rc));
        free(copy);
        libusb_free_transfer(xfer);
        return -1;
    }
    return 0;
}

void usb_eem_close(usb_eem_dev *dev)
{
    dev->stopping = 1;

    if (dev->rx_transfer) {
        libusb_cancel_transfer(dev->rx_transfer);
        struct timeval tv = {0, 50000};
        int waited_ms = 0;
        while (!dev->rx_finished && waited_ms < 1000) {
            libusb_handle_events_timeout(dev->ctx, &tv);
            waited_ms += 50;
        }
        libusb_free_transfer(dev->rx_transfer);
    }

    if (dev->handle) {
        libusb_release_interface(dev->handle, dev->interface_number);
        libusb_close(dev->handle);
    }

    free(dev->rx_buf);
    if (dev->ctx) libusb_exit(dev->ctx);
}
