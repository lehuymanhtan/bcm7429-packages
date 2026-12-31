################################################################################
#
# bcm7429-settings
#
################################################################################

BCM7429_SETTINGS_VERSION = 1.1.0
BCM7429_SETTINGS_SITE = $(BR2_EXTERNAL_BCM7429_DESKTOP_PATH)/package/bcm7429-settings/src
BCM7429_SETTINGS_SITE_METHOD = local
BCM7429_SETTINGS_LICENSE = MIT
BCM7429_SETTINGS_DEPENDENCIES = host-pkgconf libgtk3

define BCM7429_SETTINGS_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) \
		CC="$(TARGET_CC)" \
		PKG_CONFIG="$(PKG_CONFIG_HOST_BINARY)" \
		CFLAGS="$(TARGET_CFLAGS) -Wall -Wextra -Wno-unused-parameter" \
		LDFLAGS="$(TARGET_LDFLAGS)"
endef

define BCM7429_SETTINGS_INSTALL_TARGET_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) DESTDIR="$(TARGET_DIR)" install
endef

$(eval $(generic-package))
