EPASS_PACKAGES_VERSION = 1
EPASS_PACKAGES_SITE = $(TOPDIR)/package/epass-packages/src
EPASS_PACKAGES_SITE_METHOD = local
EPASS_PACKAGES_DEPENDENCIES = epass-apk host-epass-apk jansson libpng jpeg srgnboot

define EPASS_PACKAGES_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) -Os -Wall -Wextra \
		-I$(SRGNBOOT_DIR) -I$(TOPDIR)/package/epass-operators/src \
		$(@D)/*.c $(SRGNBOOT_DIR)/sha256.c $(TOPDIR)/package/epass-operators/src/thumbnail.c \
		$(TARGET_LDFLAGS) -ljansson -lpng -ljpeg -o $(@D)/epass-packages
endef

define EPASS_PACKAGES_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/epass-packages $(TARGET_DIR)/usr/bin/epass-packages
endef

$(eval $(generic-package))
