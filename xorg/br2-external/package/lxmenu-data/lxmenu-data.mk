################################################################################
#
# lxmenu-data
#
################################################################################

LXMENU_DATA_VERSION = 0.1.7
LXMENU_DATA_SITE = $(call github,lxde,lxmenu-data,$(LXMENU_DATA_VERSION))
LXMENU_DATA_LICENSE = LGPL-2.1+
LXMENU_DATA_LICENSE_FILES = COPYING
LXMENU_DATA_DEPENDENCIES = host-pkgconf host-intltool host-libglib2
LXMENU_DATA_AUTORECONF = YES

define LXMENU_DATA_RUN_INTLTOOLIZE
	cd $(@D) && $(TARGET_MAKE_ENV) $(HOST_DIR)/bin/intltoolize --force --copy --automake
endef
LXMENU_DATA_PRE_CONFIGURE_HOOKS += LXMENU_DATA_RUN_INTLTOOLIZE

$(eval $(autotools-package))
