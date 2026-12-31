################################################################################
#
# lxtask
#
################################################################################

LXTASK_VERSION = 0.1.12
LXTASK_SITE = $(call github,lxde,lxtask,$(LXTASK_VERSION))
LXTASK_LICENSE = GPL-2.0+
LXTASK_LICENSE_FILES = COPYING
LXTASK_AUTORECONF = YES
LXTASK_DEPENDENCIES = \
	host-pkgconf \
	host-intltool \
	host-libglib2 \
	libglib2 \
	libgtk3 \
	$(TARGET_NLS_DEPENDENCIES)

LXTASK_CONF_ENV = \
	CFLAGS="$(TARGET_CFLAGS) -Wno-error=incompatible-pointer-types -Wno-error=int-conversion -Wno-error=implicit-function-declaration" \
	LIBS="$(TARGET_NLS_LIBS)"

LXTASK_CONF_OPTS = \
	--enable-gtk3

define LXTASK_PREPARE_BUILD
	cd $(@D) && $(TARGET_MAKE_ENV) $(HOST_DIR)/bin/intltoolize --force --copy --automake
endef
LXTASK_PRE_CONFIGURE_HOOKS += LXTASK_PREPARE_BUILD

$(eval $(autotools-package))
