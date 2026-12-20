################################################################################
#
# epass-remote-disp
#
################################################################################

EPASS_REMOTE_DISP_VERSION = c621a959b123d18cc095bad6999aa2e1c74cb514
EPASS_REMOTE_DISP_SITE = ssh://git@github.com/rhodesepass/epass-remote-disp.git
EPASS_REMOTE_DISP_SITE_METHOD = git
EPASS_REMOTE_DISP_OVERRIDE_SRCDIR_RSYNC_EXCLUSIONS = --exclude=/android/
EPASS_REMOTE_DISP_DEPENDENCIES = epass_applications epass-ime epass-tools usb_aio_handler host-upx host-xorriso
EPASS_REMOTE_DISP_CONF_OPTS = \
	-DCAST_UPX=$(HOST_DIR)/bin/upx \
	-DCAST_XORRISO=$(HOST_DIR)/bin/xorriso

$(eval $(cmake-package))
