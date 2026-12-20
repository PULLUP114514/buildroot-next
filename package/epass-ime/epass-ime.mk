################################################################################
#
# epass-ime
#
################################################################################

EPASS_IME_VERSION = 1.0
EPASS_IME_SITE = $(TOPDIR)/package/epass-ime/src
EPASS_IME_SITE_METHOD = local
EPASS_IME_DEPENDENCIES = host-pkgconf lvgl epass-fonts epass-ime-data
EPASS_IME_INSTALL_STAGING = YES
EPASS_IME_INSTALL_TARGET = NO
EPASS_IME_CONF_OPTS = -DBUILD_TESTING=OFF

$(eval $(cmake-package))
