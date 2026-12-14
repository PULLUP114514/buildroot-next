################################################################################
#
# ePass Next srgncity RAM factory QC image
#
################################################################################

ifneq ($(filter y epass-factory-qc,$(BR2_TARGET_EPASS_FACTORY_QC) $(MAKECMDGOALS)),)
EPASS_QC_DIR := $(TOPDIR)/factory-qc
EPASS_QC_BUNDLE := $(BINARIES_DIR)/epass-srgncity-qc.zip
EPASS_QC_PACKAGES := linux opensbi busybox epass-tools epass-fonts srgnvdec srgnboot \
	libdrm tinyalsa faad2 freetype libpng libzlib mtd host-dtc host-pkgconf \
	host-python-fonttools host-esp-idf host-wch-riscv-toolchain
EPASS_QC_STAMPS := $(foreach p,$(EPASS_QC_PACKAGES),$($(call UPPERCASE,$(p))_TARGET_INSTALL))
EPASS_QC_SRGNBOOT_DIR := $(or $(SRGNBOOT_OVERRIDE_SRCDIR),$(SRGNBOOT_DIR))
EPASS_QC_SOURCE_FILES := $(shell find $(EPASS_QC_DIR) \
	$(wildcard $(EPASS_QC_SRGNBOOT_DIR)) \
	$(TOPDIR)/board/rhodesisland/epass-next/devicetree/linux \
	-type d \( -name .git -o -name build -o -name __pycache__ \) -prune -o -type f -print)
EPASS_QC_REFERENCE_STATE := $(BASE_DIR)/factory-qc/reference-inputs

.PHONY: epass-factory-qc epass-qc-check-references
epass-factory-qc: $(EPASS_QC_BUNDLE)

# Treat release files as read-only inputs. Making rootfs.ubi a prerequisite
# would execute Buildroot's filesystem recipe on a QC-only invocation.
$(EPASS_QC_REFERENCE_STATE): epass-qc-check-references
	$(Q)mkdir -p "$(@D)"
	$(Q)(if test -n "$(EPASS_QC_REFERENCE_DIR)"; then cd "$(EPASS_QC_REFERENCE_DIR)" && \
		sha256sum opensbi.itb boot.itb rootfs.ubi && \
		{ test ! -f release-manifest.json || sha256sum release-manifest.json; }; fi) > "$@.tmp"
	$(Q)if cmp -s "$@" "$@.tmp"; then rm -f "$@.tmp"; else mv -f "$@.tmp" "$@"; fi

ifeq ($(BR2_TARGET_EPASS_FACTORY_QC),y)
world: epass-factory-qc
ifneq ($(MAKECMDGOALS),epass-factory-qc)
# Hashes for a release build must come from the completed release images.
$(EPASS_QC_BUNDLE) $(EPASS_QC_REFERENCE_STATE): | target-post-image
endif
endif
ifeq ($(BR2_PER_PACKAGE_DIRECTORIES),y)
$(EPASS_QC_BUNDLE): | target-finalize staging-finalize
endif

$(EPASS_QC_BUNDLE): $(EPASS_QC_SOURCE_FILES) $(EPASS_QC_STAMPS) \
		$(CH32_TOUCH_FIRMWARE_TARGET_CONFIGURE) $(BR2_CONFIG) $(EPASS_QC_REFERENCE_STATE)
	@$(call MESSAGE,"Building ePass srgncity RAM factory QC bundle")
	$(Q)PATH=$(BR_PATH) EPASS_QC_TARGET_CROSS="$(TARGET_CROSS)" \
		EPASS_QC_SRGNBOOT_DIR="$(EPASS_QC_SRGNBOOT_DIR)" \
		EPASS_QC_LINUX_DIR="$(LINUX_DIR)" EPASS_QC_FONT_DIR="$(EPASS_FONTS_DIR)" \
		EPASS_QC_TOUCH_DIR="$(CH32_TOUCH_FIRMWARE_DIR)" \
		EPASS_QC_REFERENCE_DIR="$(EPASS_QC_REFERENCE_DIR)" JOBS="$(PARALLEL_JOBS)" \
		$(HOST_DIR)/bin/python3 $(EPASS_QC_DIR)/pack.py
	$(Q)$(INSTALL) -D -m 0644 "$(BASE_DIR)/factory-qc/epass-srgncity-qc.zip" "$@.tmp"
	$(Q)mv -f "$@.tmp" "$@"
endif
