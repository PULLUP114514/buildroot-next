################################################################################
#
# uopbridge
#
################################################################################

UOPBRIDGE_VERSION = 10a3ae51c713dbaf7c167fc5ef6c5b9ae04ca89d
UOPBRIDGE_SITE = ssh://git@github.com/rhodesepass/uopbridge.git
UOPBRIDGE_SITE_METHOD = git
UOPBRIDGE_OVERRIDE_SRCDIR_RSYNC_EXCLUSIONS = --exclude='/build-*/' \
	--exclude='/host/build/' --exclude='__pycache__/' \
	--exclude='/diagnostics/' --exclude='/analysis/' --exclude='/spi_probe/' \
	--exclude='/.agents/' --exclude='/.codex/' \
	--exclude='*.o' --exclude='*.elf' --exclude='*.bin' --exclude='*.map' --exclude='/test-*'
UOPBRIDGE_DEPENDENCIES = toolchain host-python3 srgnboot
UOPBRIDGE_INSTALL_TARGET = NO
UOPBRIDGE_INSTALL_IMAGES = YES

define UOPBRIDGE_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) CROSS_COMPILE="$(TARGET_CROSS)" \
		PYTHON="$(HOST_DIR)/bin/python3" \
		BOOT_COMMON="$(SRGNBOOT_DIR)/boot-common" all recovery
endef

define UOPBRIDGE_INSTALL_IMAGES_CMDS
	$(INSTALL) -D -m 0644 $(@D)/bridge-srgncity.bin \
		$(BINARIES_DIR)/uopbridge/bridge-srgncity.bin
	$(INSTALL) -D -m 0644 $(@D)/build-recovery/d1s-recovery-spl.bin \
		$(BINARIES_DIR)/uopbridge/d1s-recovery-spl.bin
endef

$(eval $(generic-package))
