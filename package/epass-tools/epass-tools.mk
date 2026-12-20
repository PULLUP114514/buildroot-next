################################################################################
#
# epass-tools
#
################################################################################

EPASS_TOOLS_VERSION = 1.0
EPASS_TOOLS_SITE = $(TOPDIR)/board/rhodesisland/epass-next/src
EPASS_TOOLS_SITE_METHOD = local
EPASS_TOOLS_LICENSE = proprietary
EPASS_TOOLS_INSTALL_STAGING = YES
EPASS_TOOLS_DEPENDENCIES = srgnboot libdrm jpeg zlib host-pkgconf host-mtd
ifeq ($(BR2_PACKAGE_EPASS_OPERATORS),y)
EPASS_TOOLS_DEPENDENCIES += epass-operators
EPASS_TOOLS_OPERATOR_CFLAGS = -DEPASS_OPERATOR_CATALOG
endif

define EPASS_TOOLS_INSTALL_STAGING_CMDS
	$(INSTALL) -D -m 0644 $(@D)/epass_pass_inbox.h $(STAGING_DIR)/usr/include/epass_pass_inbox.h
	$(INSTALL) -D -m 0644 \
		$(SRGNBOOT_DIR)/boot-common/epass_chip.h \
		$(STAGING_DIR)/usr/include/epass_chip.h
endef

EPASS_TOOLS_PROBES = cedrus-probe rot-probe vectest epnfiles input-gesture

define EPASS_TOOLS_BUILD_CMDS
	$(HOST_DIR)/sbin/mkfs.ubifs -m 2048 -e 126976 -c 4096 -x lzo -F -o $(@D)/grow.ubifs
	gzip -n -9 -c $(@D)/grow.ubifs > $(@D)/grow.ubifs.gz
	$(foreach probe,$(EPASS_TOOLS_PROBES), \
		$(TARGET_CC) $(TARGET_CFLAGS) $(EPASS_TOOLS_OPERATOR_CFLAGS) $(TARGET_LDFLAGS) \
			$(@D)/$(probe).c -o $(@D)/$(probe)$(sep))
	$(TARGET_CC) $(TARGET_CFLAGS) $(EPASS_TOOLS_OPERATOR_CFLAGS) $(TARGET_LDFLAGS) \
		$(@D)/epnbmc.c -lz -o $(@D)/epnbmc
	$(TARGET_CC) $(TARGET_CPPFLAGS) $(TARGET_CFLAGS) \
		`$(PKG_CONFIG_HOST_BINARY) --cflags libdrm` \
		$(@D)/epass-screenshot.c $(TARGET_LDFLAGS) \
		-ldrm -ljpeg -o $(@D)/epass-screenshot
endef

define EPASS_TOOLS_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/grow.ubifs.gz $(TARGET_DIR)/usr/share/epass/grow.ubifs.gz
	$(foreach probe,$(EPASS_TOOLS_PROBES) epnbmc epass-screenshot, \
		$(INSTALL) -D -m 0755 $(@D)/$(probe) \
			$(TARGET_DIR)/usr/bin/$(probe)$(sep))
endef

$(eval $(generic-package))
