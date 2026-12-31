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
	install -d "$(DESTDIR)$(PREFIX)/share/applications"
	install -m 0644 bcm7429-settings.desktop "$(DESTDIR)$(PREFIX)/share/applications/bcm7429-settings.desktop"

clean:
	rm -f $(TARGET)

.PHONY: all install clean
