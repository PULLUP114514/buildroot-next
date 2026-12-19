################################################################################
#
# srgnboot
#
################################################################################

SRGNBOOT_VERSION = 9234f9ee3d5954baaa2c559afc3015f59edaf796
SRGNBOOT_SITE = ssh://git@github.com/rhodesepass/srgnboot.git
SRGNBOOT_SITE_METHOD = git
SRGNBOOT_OVERRIDE_SRCDIR_RSYNC_EXCLUSIONS = --exclude='/build/' --exclude='__pycache__/'
SRGNBOOT_DEPENDENCIES = toolchain host-python3 host-dtc libzlib ch32-touch-firmware
SRGNBOOT_INSTALL_TARGET = NO
SRGNBOOT_INSTALL_IMAGES = YES

define SRGNBOOT_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) -C $(@D) CROSS_COMPILE="$(TARGET_CROSS)" \
		IMAGES_DIR="$(BINARIES_DIR)" HOST_DIR="$(HOST_DIR)" PYTHON="$(HOST_DIR)/bin/python3" \
		ZLIB_DIR="$(LIBZLIB_DIR)" LIBFDT_DIR="$(HOST_DTC_DIR)/libfdt"
endef

define SRGNBOOT_INSTALL_IMAGES_CMDS
	$(INSTALL) -D -m 0644 $(@D)/build/srgnboot.bin $(BINARIES_DIR)/srgnboot.bin
endef

$(eval $(generic-package))
