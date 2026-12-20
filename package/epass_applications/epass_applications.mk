################################################################################
#
# epass_applications
#
################################################################################

# Pin the eprv branch. F1C uses master in the same repository.
EPASS_APPLICATIONS_VERSION = 353e42a133124a7d00e8d6f56b4ba5964d20069d
EPASS_APPLICATIONS_SITE = $(call github,rhodesepass,epass-applications,$(EPASS_APPLICATIONS_VERSION))
EPASS_APPLICATIONS_DEPENDENCIES = \
	dosfstools \
	e2fsprogs \
	epass-fonts \
	epass-ime \
	epass-tools \
	freetype \
	jansson \
	jpeg \
	libdrm \
	libpng \
	lvgl \
	srgnvdec \
	tinyalsa
EPASS_APPLICATIONS_CONF_OPTS = \
	-DBUILD_SHARED_LIBS=OFF \
	-DEPASS_PLATFORM=d1s \
	-DEPASS_REMOTE_DISPLAY_ENTRY=$(if $(BR2_PACKAGE_EPASS_REMOTE_DISP),ON,OFF) \
	--fresh

EPASS_APPLICATIONS_INSTALL_STAGING = YES

define EPASS_APPLICATIONS_INSTALL_STAGING_CMDS
	DESTDIR=$(STAGING_DIR) $(BR2_CMAKE) \
		--install $(@D) \
		--prefix /usr \
		--component app_common
endef

define EPASS_APPLICATIONS_INSTALL_TARGET_CMDS
	$(RM) -r $(TARGET_DIR)/app
	DESTDIR=$(TARGET_DIR) $(BR2_CMAKE) \
		--install $(@D) \
		--prefix /app \
		--component applications
endef

$(eval $(cmake-package))
