################################################################################
#
# charge-init
#
################################################################################

CHARGE_INIT_VERSION = 1
CHARGE_INIT_SITE = $(abspath $(TOPDIR)/../packages/charge-init)
CHARGE_INIT_SITE_METHOD = local
CHARGE_INIT_OVERRIDE_SRCDIR_RSYNC_EXCLUSIONS = --exclude='/build/'
CHARGE_INIT_DEPENDENCIES = host-pkgconf libdrm

define CHARGE_INIT_BUILD_CMDS
	$(TARGET_MAKE_ENV) $(MAKE) $(TARGET_CONFIGURE_OPTS) -C $(@D)
endef

define CHARGE_INIT_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/build/charge-init $(TARGET_DIR)/sbin/charge-init
endef

$(eval $(generic-package))
