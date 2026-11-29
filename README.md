# macos-eem-utun

[![build](https://github.com/smartalock/macos-eem-utun/actions/workflows/build.yml/badge.svg)](https://github.com/smartalock/macos-eem-utun/actions/workflows/build.yml)

`eem-bridge` gives a Mac network access to a USB device that speaks
**CDC-EEM** (USB Ethernet Emulation Model).

macOS has no driver for CDC-EEM, so these devices never appear as a network
interface. `eem-bridge` claims the device's EEM interface through libusb, gets
an IPv4 address from the device over DHCP, and connects the device to a new
`utun` interface. You can then reach the device with ordinary tools: a
browser, `curl`, `ping` and so on.

It was written for the **HID OMNIKEY** reader (USB ID `076b:5127`), which
serves a web interface over CDC-EEM, and that is the default device. Other
CDC-EEM devices can be selected with `-d VID:PID`.

## Install

Download the latest release. It is a universal binary for Apple silicon and
Intel Macs running macOS 11 or later, with no other dependencies.

```bash
curl -fLO https://github.com/smartalock/macos-eem-utun/releases/latest/download/eem-bridge-macos-universal.tar.gz
tar -xzf eem-bridge-macos-universal.tar.gz
sudo install -m 755 eem-bridge/eem-bridge /usr/local/bin/
```

You can also download it from the
[Releases page](https://github.com/smartalock/macos-eem-utun/releases). The
binary is not notarized, so if you download it with a web browser macOS will
refuse to run it. Clear the quarantine flag first (downloads made with `curl`
are not quarantined):

```bash
xattr -d com.apple.quarantine eem-bridge/eem-bridge
```

## Usage

Plug in the device, then run:

```bash
sudo eem-bridge
```

Root is needed to create and configure the `utun` interface. When DHCP
completes, `eem-bridge` prints the address it was given and the device's
address, for example:

```
main: open http://<device-address>/ in your browser
```

Leave it running while you use the device. Press Ctrl-C to stop; the `utun`
interface is removed when the process exits.

```
-d VID:PID  USB vendor:product ID in hex (default 076b:5127)
-h          show help and exit
-V          show the version and exit
```

## How it works

```
 Mac apps ── IPv4 ──▶ utunN ◀────▶ eem-bridge ◀── libusb ──▶ CDC-EEM device
                 (point-to-point)               (Ethernet frames in EEM packets)
```

1. `src/usb_eem.c` finds the device's CDC-EEM interface (class 02, subclass
   0C, protocol 07) by walking its USB descriptors, claims it, and keeps a
   bulk-IN transfer in flight.
2. `src/eem.c` unpacks EEM packets into Ethernet frames and answers EEM Echo
   commands. Outgoing frames are wrapped with a real CRC32.
3. `src/dhcp_client.c` runs a minimal DISCOVER / OFFER / REQUEST / ACK
   exchange with the device, using a fixed locally administered MAC
   (`02:00:00:aa:bb:cc`).
4. `src/utun.c` creates a `utun` interface and configures it point-to-point:
   the DHCP address on our side, and the device's address (the DHCP router,
   or the DHCP server if no router is given) as the peer.
5. `src/bridge.c` relays IPv4 in both directions, removing and adding
   Ethernet headers. It also answers the device's ARP requests for our
   address, because `utun` cannot carry ARP.

## Building from source

You need the Xcode command line tools, plus libusb and pkg-config from
Homebrew:

```bash
brew install libusb pkgconf
make
make test        # offline unit tests, no hardware needed
sudo ./eem-bridge
```

`make install` copies the binary to `/usr/local/bin` (set `PREFIX` to
change it).

This build links Homebrew's libusb dynamically, so it only runs on Macs that
have it installed. To build the self-contained universal binary that releases
ship, with libusb compiled from source and linked statically:

```bash
scripts/build-release.sh    # writes dist/eem-bridge-macos-universal.tar.gz
```

## Releases

GitHub Actions builds and tests every push and pull request, and attaches the
binary to each run as an artifact. Pushing a version tag also publishes a
GitHub Release with the binary attached:

```bash
git tag v1.0.0
git push origin v1.0.0
```

## Limitations

- IPv4 only. IPv6 traffic is not relayed.
- One device at a time: the first one that matches the VID:PID.
- No DNS or default route is configured, so only the device itself is
  reachable through the bridge.
- The DHCP lease is never renewed, and unplugging the device is not detected.
  If the device restarts or is unplugged, stop `eem-bridge` and start it again.

## Troubleshooting

- **`no 076b:5127 device with a CDC-EEM interface found`**: check that the
  device is connected and that its USB ID matches (`system_profiler
  SPUSBDataType`). Use `-d` for a different device.
- **`libusb_claim_interface(...) failed`**: another process, or a second copy
  of `eem-bridge`, already has the interface.
- **`utun: connect() failed: Operation not permitted`**: run with `sudo`.

## License

MIT, see [LICENSE](LICENSE). Copyright © 2026 Agile Workspace Ltd.

Written by Daniel Hope &lt;daniel.hope@smartalock.com&gt;.
