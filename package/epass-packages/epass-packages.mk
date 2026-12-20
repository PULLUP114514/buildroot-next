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

# Capture the ID inside mkfs.ubifs' private fakeroot tree. Other filesystem
# targets also run package-root.py and may rewrite images/packages later.
ifeq ($(BR2_PACKAGE_EPASS_PACKAGES),y)
EPASS_IMAGE_IDENTITY = $(TOPDIR)/board/rhodesisland/epass-next/scripts/image_identity.py
define EPASS_CAPTURE_ROOTFS_ID
	cp $(TARGET_DIR)/usr/lib/epass/rootfs-id $(ROOTFS_UBIFS_DIR)/rootfs-id
endef
define EPASS_RECORD_UBIFS
	python3 $(EPASS_IMAGE_IDENTITY) ubifs $(BINARIES_DIR) $(ROOTFS_UBIFS_DIR)/rootfs-id
endef
define EPASS_RECORD_UBI
	python3 $(EPASS_IMAGE_IDENTITY) ubi $(BINARIES_DIR)
endef
ROOTFS_UBIFS_PRE_GEN_HOOKS += EPASS_CAPTURE_ROOTFS_ID
ROOTFS_UBIFS_POST_GEN_HOOKS += EPASS_RECORD_UBIFS
ROOTFS_UBI_POST_GEN_HOOKS += EPASS_RECORD_UBI
endif

$(eval $(generic-package))
