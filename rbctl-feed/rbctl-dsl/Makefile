# SPDX-License-Identifier: GPL-2.0-only
#
# rbctl-dsl — EcoNet xDSL board configuration daemon (Rust).
# Phase 0: builds the gate binary that proves UCI + uloop + ubus link/load.

include $(TOPDIR)/rules.mk

PKG_NAME:=rbctl-dsl
PKG_VERSION:=0.5.1
PKG_RELEASE:=2

PKG_LICENSE:=GPL-2.0-only MIT
PKG_MAINTAINER:=rbctl-dsl contributors

# Trigger the Rust host toolchain bootstrap (rustc + cargo) on first build.
PKG_BUILD_DEPENDS:=rust/host
PKG_BUILD_PARALLEL:=1

# Virtual workspace at the feed root; the binary crate is a subdirectory.
# Build/Compile/Cargo expands to `cargo install --path $(PKG_BUILD_DIR)/$(MAKE_PATH)`.
MAKE_PATH:=crates/rbctl_dsl

RUST_PKG_LOCKED:=1
CARGO_PKG_PROFILE:=release

include $(INCLUDE_DIR)/package.mk
# External feed: reference rust-package.mk via $(TOPDIR)/feeds/ rather than the
# relative path used by in-tree feed packages (../../lang/rust/...).
include $(TOPDIR)/feeds/packages/lang/rust/rust-package.mk

# Force panic=abort: the Rust feed's rust-values.mk sets
# CARGO_PROFILE_RELEASE_PANIC=unwind globally, which drags in ~120 KB of unwind
# tables (.eh_frame / .eh_frame_hdr / .gcc_except_table). For a procd-supervised
# daemon that is restarted on crash, abort-on-panic is both smaller and the
# desired failure model (Cargo.toml already requests panic="abort"). Appending
# the same env var later wins in the shell command line (VAR=a VAR=b cmd → b).
CARGO_PKG_CONFIG_VARS+=CARGO_PROFILE_RELEASE_PANIC=abort

# Steer the vendored -sys crates at the SDK target staging so they link the
# staged libuci / libubox / libnl-tiny (UCI_DIR / LIBUBOX_DIR / LIBNL_TINY_DIR
# are honoured by libuci-sys, libubox-sys, and tinylibnl_sys respectively).
export UCI_DIR:=$(STAGING_DIR)/usr
export LIBNL_TINY_DIR:=$(STAGING_DIR)/usr

# libuci-sys runs bindgen at build time, which invokes libclang. Without
# cross-compile hints, libclang parses the host's glibc headers (x86) and
# trips on __float128. Steer it at the musl toolchain headers instead:
# --target selects the aarch64-musl ABI (no __float128), -isystem points at
# the musl stdint.h / bits/*.h in the SDK toolchain.
export BINDGEN_EXTRA_CLANG_ARGS:=--target=$(RUSTC_TARGET_ARCH) -isystem $(TOOLCHAIN_DIR)/include

# OpenWrt's default Build/Prepare only copies ./src/ into PKG_BUILD_DIR, but
# this package is a Cargo workspace (Cargo.toml + crates/ at the root, not
# ./src/). Override Prepare to copy the full workspace so cargo finds the
# workspace manifest, the lockfile, .cargo/config.toml, and crates/rbctl_dsl/.
# The copy carries no .git, so also bake the source repo's git describe into
# rbctl_git_sha — build.rs reads it to embed the sha in the version banner
# (git rev-parse inside the SDK copy would always fail -> "unknown").
# af_packet lives in the feed's libs/ and is shared with rbctl-voip; vendor
# it into the build tree since only this package directory is copied.
AF_PACKET_SRC:=$(CURDIR)/../libs/af_packet

define Build/Prepare
	mkdir -p "$(PKG_BUILD_DIR)"
	tar -cf - -C "$(CURDIR)" \
		--exclude=target --exclude=.git --exclude='*.swp' \
		--exclude=files \
		. | tar -xf - -C "$(PKG_BUILD_DIR)"
	mkdir -p "$(PKG_BUILD_DIR)/vendor-local"
	cp -a "$(AF_PACKET_SRC)" "$(PKG_BUILD_DIR)/vendor-local/af_packet"
	sed -i 's#"../libs/af_packet"#"vendor-local/af_packet"#' \
		"$(PKG_BUILD_DIR)/Cargo.toml"
	git -C "$(CURDIR)" describe --always --dirty=-dirty > "$(PKG_BUILD_DIR)/rbctl_git_sha" \
		|| echo unknown > "$(PKG_BUILD_DIR)/rbctl_git_sha"
endef

define Package/rbctl-dsl
  SECTION:=net
  CATEGORY:=Network
  TITLE:=EcoNet xDSL board configuration daemon
  DEPENDS:=$(RUST_PKG_DEPENDS) +libuci +libnl-tiny
  # No +libubus here: ubus-zero is pure Rust and links no shared library.
endef

define Package/rbctl-dsl/description
  Configures the EcoNet xDSL board over the proprietary 0x88B5 Ethernet
  protocol and exposes line state over ubus. Replaces the proprietary
  remote_board + libcmm.so stack on mainline OpenWrt.
endef

# RustBinPackage provides Build/Compile + a default install for the binary.
# We override Package/install to also ship the init script and notify script.
define Package/rbctl-dsl/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_INSTALL_DIR)/bin/rbctl-dsl $(1)/usr/sbin/
	# init script
	$(INSTALL_DIR) $(1)/etc/init.d
	$(INSTALL_BIN) ./files/dsl_control $(1)/etc/init.d/dsl_control
	# notify script (fork+exec'd by the daemon on every state transition)
	$(INSTALL_DIR) $(1)/sbin
	$(INSTALL_BIN) ./files/dsl_notify.sh $(1)/sbin/dsl_notify.sh
	# LED hotplug handler — drives the led_dsl UCI LED on HANDSHAKE/TRAINING/UP/DOWN
	$(INSTALL_DIR) $(1)/etc/hotplug.d/dsl
	$(INSTALL_BIN) ./files/led_dsl.sh $(1)/etc/hotplug.d/dsl/led_dsl.sh
	# first-boot UCI defaults — enriches network.dsl from board.json
	$(INSTALL_DIR) $(1)/etc/uci-defaults
	$(INSTALL_BIN) ./files/dsl_defaults $(1)/etc/uci-defaults/dsl_defaults
	# board.json hook — declares dsl.modem (generic) + dsl.rbctl (ours)
	# at first boot / config regeneration via /bin/board_detect
	$(INSTALL_DIR) $(1)/etc/board.d
	$(INSTALL_DATA) ./files/board.d/10-rbctl-dsl $(1)/etc/board.d/10-rbctl-dsl
	# package-provided ucidef helpers, sourced by our board.d script
	$(INSTALL_DIR) $(1)/usr/share/rbctl
	$(INSTALL_DATA) ./files/ucidef.sh $(1)/usr/share/rbctl/ucidef.sh
endef

$(eval $(call RustBinPackage,rbctl-dsl))
$(eval $(call BuildPackage,rbctl-dsl))
