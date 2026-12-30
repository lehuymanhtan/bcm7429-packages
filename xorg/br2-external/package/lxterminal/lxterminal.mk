################################################################################
#
# lxterminal
#
################################################################################

LXTERMINAL_VERSION = 0.4.1
LXTERMINAL_SITE = $(call github,lxde,lxterminal,$(LXTERMINAL_VERSION))
LXTERMINAL_LICENSE = GPL-2.0+
LXTERMINAL_LICENSE_FILES = COPYING
LXTERMINAL_AUTORECONF = YES
LXTERMINAL_DEPENDENCIES = \
	host-pkgconf \
	host-intltool \
	host-libglib2 \
	libglib2 \
	libgtk3 \
	vte \
	pcre2 \
	xlib_libX11 \
	$(TARGET_NLS_DEPENDENCIES)

LXTERMINAL_CONF_ENV = \
	CFLAGS="$(TARGET_CFLAGS) -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=implicit-function-declaration" \
	LIBS="$(TARGET_NLS_LIBS)"

LXTERMINAL_CONF_OPTS = \
	--enable-gtk3 \
	--disable-man

define LXTERMINAL_PREPARE_BUILD
	touch $(@D)/man/lxterminal.1
	cd $(@D) && $(TARGET_MAKE_ENV) $(HOST_DIR)/bin/intltoolize --force --copy --automake
endef
LXTERMINAL_PRE_CONFIGURE_HOOKS += LXTERMINAL_PREPARE_BUILD

$(eval $(autotools-package))
