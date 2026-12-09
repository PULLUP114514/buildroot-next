################################################################################
#
# epass_applications
#
################################################################################

# Pin the eprv branch. F1C uses master in the same repository.
EPASS_APPLICATIONS_VERSION = ab00dde76a7df164ba050665c97c9ce966cc70a0
EPASS_APPLICATIONS_SITE = $(call github,rhodesepass,epass-applications,$(EPASS_APPLICATIONS_VERSION))
EPASS_APPLICATIONS_DEPENDENCIES = \
	dosfstools \
	e2fsprogs \
	epass-fonts \
	freetype \
	libdrm \
	libpng \
	lvgl \
	srgnvdec
EPASS_APPLICATIONS_CONF_OPTS = \
	-DBUILD_SHARED_LIBS=OFF \
	-DEPASS_PLATFORM=d1s \
	--fresh

define EPASS_APPLICATIONS_INSTALL_TARGET_CMDS
	DESTDIR=$(TARGET_DIR) $(BR2_CMAKE) \
		--install $(@D) \
		--prefix /app \
		--component applications
endef

$(eval $(cmake-package))
