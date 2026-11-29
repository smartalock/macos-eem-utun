# eem-bridge: bridges a USB CDC-EEM device to a macOS utun interface.
#
#   make              build ./eem-bridge against the system libusb (pkg-config)
#   make test         build and run the offline unit tests (no hardware needed)
#   make install      install to $(PREFIX)/bin (default /usr/local/bin)
#   make clean        remove build output
#
# For a self-contained universal binary (libusb linked statically), use
# scripts/build-release.sh instead -- that is what the GitHub release uses.

CC         ?= cc
PKG_CONFIG ?= pkg-config
PREFIX     ?= /usr/local
BUILD      ?= build
BIN        ?= eem-bridge

# User-tunable flags (optimisation, -arch, -mmacosx-version-min, ...).
CFLAGS  ?= -O2 -g
LDFLAGS ?=

ifndef VERSION
VERSION := $(shell git describe --tags --always --dirty 2>/dev/null || echo dev)
endif
ifndef LIBUSB_CFLAGS
LIBUSB_CFLAGS := $(shell $(PKG_CONFIG) --cflags libusb-1.0)
endif
ifndef LIBUSB_LIBS
LIBUSB_LIBS := $(shell $(PKG_CONFIG) --libs libusb-1.0)
endif

# Flags the code always needs, regardless of what the caller passes in CFLAGS.
ALL_CFLAGS = -std=c11 -Wall -Wextra -MMD -MP \
             -DEEM_BRIDGE_VERSION='"$(VERSION)"' $(LIBUSB_CFLAGS) $(CFLAGS)

APP_SRC = src/main.c src/eem.c src/usb_eem.c src/dhcp_client.c src/net_dump.c \
          src/utun.c src/bridge.c

# Pure packet building/parsing (EEM framing, DHCP) -- no I/O.
SELFTEST_SRC = tests/selftest.c src/eem.c src/dhcp_client.c

# Offline check of src/bridge.c (proxy ARP, MAC learning, both relay
# directions): fakes both usb_eem_send and utun_read/utun_write, so it must
# never link src/usb_eem.c or src/utun.c.
BRIDGETEST_SRC = tests/bridge_test.c tests/fake_usb_eem.c tests/fake_utun.c \
                 src/eem.c src/bridge.c

objs = $(addprefix $(BUILD)/,$(1:.c=.o))

APP_OBJ        = $(call objs,$(APP_SRC))
SELFTEST_OBJ   = $(call objs,$(SELFTEST_SRC))
BRIDGETEST_OBJ = $(call objs,$(BRIDGETEST_SRC))

SELFTEST_BIN   = $(BUILD)/eem-selftest
BRIDGETEST_BIN = $(BUILD)/eem-bridge-test

all: $(BIN)

$(BIN): $(APP_OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) $^ -o $@ $(LIBUSB_LIBS) -lz

test: $(SELFTEST_BIN) $(BRIDGETEST_BIN)
	$(SELFTEST_BIN)
	$(BRIDGETEST_BIN)

$(SELFTEST_BIN): $(SELFTEST_OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) $^ -o $@ -lz

$(BRIDGETEST_BIN): $(BRIDGETEST_OBJ)
	$(CC) $(CFLAGS) $(LDFLAGS) $^ -o $@ -lz

$(BUILD)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(ALL_CFLAGS) -c $< -o $@

install: $(BIN)
	install -d $(DESTDIR)$(PREFIX)/bin
	install -m 755 $(BIN) $(DESTDIR)$(PREFIX)/bin/$(BIN)

clean:
	rm -rf $(BUILD) dist $(BIN)

-include $(APP_OBJ:.o=.d) $(SELFTEST_OBJ:.o=.d) $(BRIDGETEST_OBJ:.o=.d)

.PHONY: all test install clean
