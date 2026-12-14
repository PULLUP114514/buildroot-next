EPASS_OPERATORS_VERSION = 1
EPASS_OPERATORS_SITE = $(TOPDIR)/package/epass-operators/src
EPASS_OPERATORS_SITE_METHOD = local
EPASS_OPERATORS_DEPENDENCIES = jansson libpng jpeg srgnboot
EPASS_OPERATORS_INSTALL_STAGING = YES

define EPASS_OPERATORS_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) \
		-I$(SRGNBOOT_DIR) $(@D)/catalog.c $(@D)/package.c $(@D)/thumbnail.c \
		$(SRGNBOOT_DIR)/sha256.c $(TARGET_LDFLAGS) \
		-ljansson -lpng -ljpeg -o $(@D)/epass-operators
endef

define EPASS_OPERATORS_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0644 $(@D)/epass_operator_client.h \
		$(STAGING_DIR)/usr/include/epass_operator_client.h
endef

define EPASS_OPERATORS_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/epass-operators $(TARGET_DIR)/usr/bin/epass-operators
endef

$(eval $(generic-package))
