################################################################################
#
# gpicview
#
################################################################################

GPICVIEW_VERSION = 0.3.1
GPICVIEW_SITE = $(call github,lxde,gpicview,$(GPICVIEW_VERSION))
GPICVIEW_LICENSE = GPL-2.0+
GPICVIEW_LICENSE_FILES = COPYING
GPICVIEW_AUTORECONF = YES
GPICVIEW_DEPENDENCIES = \
	host-pkgconf \
	host-intltool \
	host-libglib2 \
	libglib2 \
	libgtk3 \
	jpeg \
	xlib_libX11 \
	$(TARGET_NLS_DEPENDENCIES)

GPICVIEW_CONF_ENV = \
	CFLAGS="$(TARGET_CFLAGS) -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=implicit-function-declaration" \
	LIBS="$(TARGET_NLS_LIBS)"

GPICVIEW_CONF_OPTS = \
	--enable-gtk3

define GPICVIEW_PREPARE_BUILD
	mkdir -p $(@D)/m4
	$(SED) 's/-Werror//g' $(@D)/configure.ac
	cd $(@D) && $(TARGET_MAKE_ENV) $(HOST_DIR)/bin/intltoolize --force --copy --automake
endef
GPICVIEW_PRE_CONFIGURE_HOOKS += GPICVIEW_PREPARE_BUILD

$(eval $(autotools-package))
