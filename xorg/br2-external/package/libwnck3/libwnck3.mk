################################################################################
#
# libwnck3
#
################################################################################

LIBWNCK3_VERSION = 43.2
LIBWNCK3_SOURCE = libwnck-$(LIBWNCK3_VERSION).tar.xz
LIBWNCK3_SITE = https://download.gnome.org/sources/libwnck/43
LIBWNCK3_LICENSE = LGPL-2.0+
LIBWNCK3_LICENSE_FILES = COPYING
LIBWNCK3_INSTALL_STAGING = YES
LIBWNCK3_DEPENDENCIES = \
	host-pkgconf \
	host-libglib2 \
	libgtk3 \
	cairo \
	gdk-pixbuf \
	pango \
	xlib_libX11 \
	xlib_libXi

LIBWNCK3_CONF_OPTS = \
	-Dintrospection=disabled \
	-Dgtk_doc=false \
	-Dstartup_notification=disabled \
	-Dinstall_tools=false

$(eval $(meson-package))
