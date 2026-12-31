CC ?= gcc
PKG_CONFIG ?= pkg-config

GTK_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtk+-3.0)
GTK_LIBS   := $(shell $(PKG_CONFIG) --libs gtk+-3.0)

CFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter
override CFLAGS += $(GTK_CFLAGS)
override LDFLAGS += $(GTK_LIBS)

TARGET := bcm7429-settings
PREFIX ?= /usr

all: $(TARGET)

$(TARGET): main.c
	$(CC) $(CFLAGS) -o $@ main.c $(LDFLAGS)

install: $(TARGET)
	install -d "$(DESTDIR)$(PREFIX)/bin"
	install -m 0755 $(TARGET) "$(DESTDIR)$(PREFIX)/bin/$(TARGET)"
	install -d "$(DESTDIR)$(PREFIX)/sbin"
	install -m 0755 bcm7429-wifi-mgr "$(DESTDIR)$(PREFIX)/sbin/bcm7429-wifi-mgr"
	install -m 0755 bcm7429-wifi-action "$(DESTDIR)$(PREFIX)/sbin/bcm7429-wifi-action"
	install -m 0755 bcm7429-wifi-udhcpc "$(DESTDIR)$(PREFIX)/sbin/bcm7429-wifi-udhcpc"
	install -d "$(DESTDIR)$(PREFIX)/share/applications"
	install -m 0644 bcm7429-settings.desktop "$(DESTDIR)$(PREFIX)/share/applications/bcm7429-settings.desktop"
	install -d "$(DESTDIR)/etc/udev/rules.d"
	install -m 0644 80-bcm7429-wifi.rules "$(DESTDIR)/etc/udev/rules.d/80-bcm7429-wifi.rules"
	install -d "$(DESTDIR)/etc/init.d"
	install -m 0755 S45wifi "$(DESTDIR)/etc/init.d/S45wifi"

clean:
	rm -f $(TARGET)

.PHONY: all install clean
