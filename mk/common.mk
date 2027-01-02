# Shared sources + metadata for all platforms (Linux/macOS/Windows).
# Single source of truth: ./project.conf (sync manifests via `bash gtv.sh sync-meta`).
_ROOT := $(dir $(lastword $(MAKEFILE_LIST)))..
_CONF := $(_ROOT)/project.conf
_get_conf = $(shell sed -n 's/^$(1)=//p' $(_CONF) 2>/dev/null | head -n 1)

GTV_VERSION      := $(or $(call _get_conf,VERSION),$(shell cat $(_ROOT)/VERSION 2>/dev/null || echo 0.8.0))
GTV_APP_NAME     := $(or $(call _get_conf,APP_NAME),GoTV)
GTV_PRODUCT_NAME := $(or $(call _get_conf,PRODUCT_NAME),GoTV - Vietnamese Input Method)
GTV_PUBLISHER    := $(or $(call _get_conf,PUBLISHER),Thai Son (isthaison))
GTV_AUTHOR       := $(or $(call _get_conf,AUTHOR),Thai Son (isthaison))
GTV_COPYRIGHT    := $(or $(call _get_conf,COPYRIGHT),Copyright (C) 2026 Thai Son (isthaison). MIT License)
GTV_TRADEMARKS   := $(or $(call _get_conf,TRADEMARKS),GoTV / GoTiengViet)
GTV_LICENSE      := $(or $(call _get_conf,LICENSE),MIT)
GTV_HOMEPAGE     := $(or $(call _get_conf,HOMEPAGE),https://github.com/isthaison/gotv)
GTV_REPO         := $(or $(call _get_conf,REPO),isthaison/gotv)
GTV_APP_ID       := $(or $(call _get_conf,APP_ID),io.github.isthaison.gotv)
GTV_PACKAGE_ID   := $(or $(call _get_conf,PACKAGE_ID),isthaison.GoTV)
GTV_APPSTREAM_ID := $(or $(call _get_conf,APPSTREAM_ID),$(GTV_APP_ID))
GTV_LINUX_IBUS_ID := $(or $(call _get_conf,LINUX_IBUS_ID),org.freedesktop.IBus.GoTV)
GTV_MACOS_BUNDLE_ID := $(or $(call _get_conf,MACOS_BUNDLE_ID),$(GTV_APP_ID))

ENGINE_SRCS = engine/backup.c engine/charset.c engine/compose.c engine/config.c \
              engine/dict.c engine/engine.c engine/i18n.c engine/learn.c engine/macro.c \
              engine/ngram.c engine/phonology.c engine/promotion.c engine/spell.c \
              engine/suggest.c engine/telex.c engine/text.c engine/update.c engine/verdir.c engine/vni.c

# Windows tray app (C) + TSF text service (C++). Keep beside ENGINE_SRCS
# so Makefile.win never drifts from the file list again.
WIN_SRCS = windows/main.c windows/app.c windows/tray.c windows/tray_ai.c \
           windows/win_ui.c windows/setup.c windows/charset_tool.c windows/font_builder.c windows/data.c windows/startup.c windows/update.c windows/tsf_install.c windows/input_setup.c windows/keyboard.c windows/keyboard_ui.c windows/win_utf.c windows/suggest_overlay.c windows/gif_download.c windows/hotkey.c
# TSF engine DLL (real text service, versioned) vs stable stub (registered once).
TSF_ENGINE_SRCS = windows/tsf/tsf_service.cpp windows/tsf/tsf_key_sink.cpp \
           windows/tsf/tsf_composition.cpp windows/tsf/tsf_factory.cpp \
           windows/tsf/tsf_suggest.cpp
TSF_STUB_SRCS = windows/tsf/stub_loader.cpp windows/tsf/tsf_register.cpp
TSF_SRCS = $(TSF_ENGINE_SRCS) $(TSF_STUB_SRCS)
