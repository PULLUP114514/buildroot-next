EPASS_APK_VERSION = 3.0.5
EPASS_APK_SOURCE = apk-$(EPASS_APK_VERSION).tar.zst
EPASS_APK_SITE = https://sources.openwrt.org
EPASS_APK_LICENSE = GPL-2.0-only
EPASS_APK_LICENSE_FILES = LICENSE
EPASS_APK_DEPENDENCIES = epass-crypto zlib host-pkgconf
HOST_EPASS_APK_DEPENDENCIES = host-openssl host-zlib host-pkgconf
EPASS_APK_COMMON = -Ddocs=disabled -Dhelp=disabled -Dlua=disabled -Dpython=disabled \
	-Dtests=disabled -Dzstd=disabled -Durl_backend=wget --default-library=static
EPASS_APK_CONF_OPTS = $(EPASS_APK_COMMON) -Dminimal=true -Dcrypto_backend=mbedtls -Db_lto=true
EPASS_APK_LDFLAGS = $(TARGET_LDFLAGS) -Wl,--gc-sections
HOST_EPASS_APK_CONF_OPTS = $(EPASS_APK_COMMON) -Dcrypto_backend=openssl

define EPASS_APK_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/buildroot-build/src/apk $(TARGET_DIR)/usr/bin/apk
endef

define HOST_EPASS_APK_INSTALL_CMDS
	$(INSTALL) -D -m 0755 $(@D)/buildroot-build/src/apk $(HOST_DIR)/bin/apk
endef

$(eval $(meson-package))
$(eval $(host-meson-package))
