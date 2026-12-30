################################################################################
#
# lxpanel
#
################################################################################

LXPANEL_VERSION = 0.11.1
LXPANEL_SITE = $(call github,lxde,lxpanel,$(LXPANEL_VERSION))
LXPANEL_LICENSE = GPL-2.0+
LXPANEL_LICENSE_FILES = COPYING
LXPANEL_AUTORECONF = YES
LXPANEL_DEPENDENCIES = \
	host-pkgconf \
	host-intltool \
	host-libglib2 \
	libglib2 \
	libgtk3 \
	libfm \
	menu-cache \
	libwnck3 \
	keybinder3 \
	libxml2 \
	alsa-lib \
	xlib_libX11 \
	$(TARGET_NLS_DEPENDENCIES)

LXPANEL_CONF_ENV = \
	CFLAGS="$(TARGET_CFLAGS) -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=implicit-function-declaration" \
	LIBS="$(TARGET_NLS_LIBS)"

LXPANEL_CONF_OPTS = \
	--enable-gtk3 \
	--enable-alsa \
	--disable-indicator-support \
	--with-plugins=volumealsa,cpu,deskno,monitors,netstatus,kbled,xkb,thermal,cpufreq

define LXPANEL_RUN_INTLTOOLIZE
	mkdir -p $(@D)/m4
	cd $(@D) && $(TARGET_MAKE_ENV) $(HOST_DIR)/bin/intltoolize --force --copy --automake
endef
LXPANEL_PRE_CONFIGURE_HOOKS += LXPANEL_RUN_INTLTOOLIZE

$(eval $(autotools-package))
