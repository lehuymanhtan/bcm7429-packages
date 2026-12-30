################################################################################
#
# lxappearance
#
################################################################################

LXAPPEARANCE_VERSION = 0.6.4
LXAPPEARANCE_SITE = $(call github,lxde,lxappearance,$(LXAPPEARANCE_VERSION))
LXAPPEARANCE_LICENSE = GPL-2.0+
LXAPPEARANCE_LICENSE_FILES = COPYING
LXAPPEARANCE_AUTORECONF = YES
LXAPPEARANCE_DEPENDENCIES = \
	host-pkgconf \
	host-intltool \
	host-libglib2 \
	libglib2 \
	libgtk3 \
	dbus \
	xlib_libX11 \
	$(TARGET_NLS_DEPENDENCIES)

LXAPPEARANCE_CONF_ENV = \
	CFLAGS="$(TARGET_CFLAGS) -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=implicit-function-declaration" \
	LIBS="$(TARGET_NLS_LIBS)"

LXAPPEARANCE_CONF_OPTS = \
	--enable-gtk3 \
	--enable-dbus \
	--disable-man

define LXAPPEARANCE_PREPARE_BUILD
	$(SED) 's/-Werror//g' $(@D)/configure.ac
	touch $(@D)/man/lxappearance.1
	cd $(@D) && $(TARGET_MAKE_ENV) $(HOST_DIR)/bin/intltoolize --force --copy --automake
endef
LXAPPEARANCE_PRE_CONFIGURE_HOOKS += LXAPPEARANCE_PREPARE_BUILD

$(eval $(autotools-package))
