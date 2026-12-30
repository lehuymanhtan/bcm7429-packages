CC ?= gcc
PKG_CONFIG ?= pkg-config
SYSROOT ?= $(shell $(CC) -print-sysroot)

XORG_CFLAGS := $(shell $(PKG_CONFIG) --cflags xorg-server pixman-1 2>/dev/null)
ifeq ($(strip $(XORG_CFLAGS)),)
XORG_CFLAGS := -I$(SYSROOT)/usr/include/xorg -I$(SYSROOT)/usr/include/pixman-1
endif

CFLAGS ?= -O2 -Wall -Wextra -Wno-unused-parameter
override CFLAGS += -fPIC -shared -fvisibility=hidden $(XORG_CFLAGS) -I.

TARGET := bcm7429_drv.so
MODDIR ?= /usr/lib/xorg/modules/drivers

all: $(TARGET)

$(TARGET): bcm7429_drv.c bcm7429_fb_uapi.h
	$(CC) $(CFLAGS) -o $@ bcm7429_drv.c

install: $(TARGET)
	install -d "$(DESTDIR)$(MODDIR)"
	install -m 0755 $(TARGET) "$(DESTDIR)$(MODDIR)/$(TARGET)"

clean:
	rm -f $(TARGET)

.PHONY: all install clean
