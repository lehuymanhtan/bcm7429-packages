################################################################################
#
# keybinder3
#
################################################################################

KEYBINDER3_VERSION = 0.3.2
KEYBINDER3_SOURCE = keybinder-3.0-$(KEYBINDER3_VERSION).tar.gz
KEYBINDER3_SITE = https://github.com/kupferlauncher/keybinder/releases/download/keybinder-3.0-v$(KEYBINDER3_VERSION)
KEYBINDER3_LICENSE = MIT
KEYBINDER3_LICENSE_FILES = COPYING
KEYBINDER3_INSTALL_STAGING = YES
KEYBINDER3_DEPENDENCIES = host-pkgconf libgtk3 xlib_libX11
KEYBINDER3_CONF_OPTS = \
	--disable-introspection \
	--disable-gtk-doc \
	--disable-gtk-doc-html \
	--disable-gtk-doc-pdf

$(eval $(autotools-package))
