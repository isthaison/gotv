CC ?= cc
AR ?= ar
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -g
CFLAGS += -std=gnu11 -Wall -Wextra -Wno-unused-parameter
CPPFLAGS += -Iengine $(shell $(PKG_CONFIG) --cflags gio-2.0)
BUILD_DIR ?= build
# Shared file list + version (see mk/common.mk). Linux keeps a wildcard for
# CORE_SRC so new engine/*.c files never need a Makefile edit; VERSION
# defaults to the single source in ./VERSION.
include mk/common.mk
VERSION ?= $(GTV_VERSION)-1
# Macro/emoji tables for tests (and dev runs without install).
export GTV_DATA_DIR ?= $(abspath data)
CORE_SRC := $(wildcard engine/*.c)
CORE_OBJ := $(patsubst engine/%.c,$(BUILD_DIR)/engine/%.o,$(CORE_SRC))
CORE_LIB := $(BUILD_DIR)/libgotv.a
CORE_LIBS := $(shell $(PKG_CONFIG) --libs gio-2.0) -lm
BINS := $(BUILD_DIR)/ibus-engine-gotv $(BUILD_DIR)/ibus-setup-gotv $(BUILD_DIR)/gotv-demo

.PHONY: all build test vet gifs install install-fcitx5 uninstall-fcitx5 clean package help fcitx5
all: build
build: $(BINS)
$(BUILD_DIR)/engine/%.o: engine/%.c engine/engine.h engine/internal.h
	@mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@
$(CORE_LIB): $(CORE_OBJ)
	$(AR) rcs $@ $^
$(BUILD_DIR)/ibus-engine-gotv: linux/ibus/engine.c $(CORE_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(CORE_LIB) $(LDFLAGS) $(shell $(PKG_CONFIG) --cflags --libs ibus-1.0 gtk+-3.0) $(CORE_LIBS) -o $@
$(BUILD_DIR)/ibus-setup-gotv: linux/setup/main.c linux/setup/data.c $(CORE_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) linux/setup/main.c linux/setup/data.c $(CORE_LIB) $(LDFLAGS) $(shell $(PKG_CONFIG) --cflags --libs gtk+-3.0 ayatana-appindicator3-0.1) $(CORE_LIBS) -o $@
$(BUILD_DIR)/gotv-demo: tools/demo/main.c $(CORE_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(CORE_LIB) $(LDFLAGS) $(CORE_LIBS) -o $@
fcitx5:
	cmake -S linux/fcitx5 -B $(BUILD_DIR)/fcitx5 -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
	cmake --build $(BUILD_DIR)/fcitx5 --parallel
$(BUILD_DIR)/test-engine: tests/test_engine.c $(CORE_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(CORE_LIB) $(LDFLAGS) $(CORE_LIBS) -o $@
$(BUILD_DIR)/test-support: tests/test_support.c $(CORE_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(CORE_LIB) $(LDFLAGS) $(CORE_LIBS) -o $@
$(BUILD_DIR)/test-verdir: tests/test_verdir.c $(CORE_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(CORE_LIB) $(LDFLAGS) $(CORE_LIBS) -o $@
RUN_BIN = if [ -x "$(1)" ]; then "$(1)"; else /lib64/ld-linux-x86-64.so.2 "$(1)"; fi

test: $(BUILD_DIR)/test-engine $(BUILD_DIR)/test-support $(BUILD_DIR)/test-verdir
	@for t in $^; do \
		$(call RUN_BIN,$$t) || exit 1; \
	done
$(BUILD_DIR)/gotv-gifgen: tools/gifgen/main.c
	@mkdir -p $(@D)
	$(CC) -O2 -std=gnu11 -Wall -Wextra -Werror $< -lm -o $@

gifs: $(BUILD_DIR)/gotv-gifgen
	@$(call RUN_BIN,$<)

vet:
	$(MAKE) build test CFLAGS='-O2 -g -std=gnu11 -Wall -Wextra -Werror' BUILD_DIR=$(BUILD_DIR)/strict
install: build
	sudo bash ./gtv.sh install
install-fcitx5: fcitx5
	sudo bash ./gtv.sh install-fcitx5
uninstall-fcitx5:
	sudo bash ./gtv.sh uninstall-fcitx5
package: build
	bash ./gtv.sh package "$(VERSION)"
clean:
	bash ./gtv.sh clean
help:
	@echo 'make build | test | vet | fcitx5 | install | install-fcitx5 | uninstall-fcitx5'
	@echo 'make package VERSION=... | clean | bump V=...'
	@echo '  (Fcitx5 build requires its development packages and CMake)'
.PHONY: bump
bump:
	bash ./gtv.sh bump "$(V)" "$(NOTES)"
-include $(CORE_OBJ:.o=.d)

$(BUILD_DIR)/test-setup: tests/test_setup.c linux/setup/main.c linux/setup/data.c $(CORE_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_setup.c linux/setup/data.c $(CORE_LIB) $(LDFLAGS) $(shell $(PKG_CONFIG) --cflags --libs gtk+-3.0 ayatana-appindicator3-0.1) $(CORE_LIBS) -o $@
.PHONY: test-ui
test-ui: $(BUILD_DIR)/test-setup
	@$(call RUN_BIN,$<)

$(BUILD_DIR)/test-ibus: tests/test_ibus.c linux/ibus/engine.c $(CORE_LIB)
	$(CC) $(CPPFLAGS) $(CFLAGS) $< $(CORE_LIB) $(LDFLAGS) $(shell $(PKG_CONFIG) --cflags --libs ibus-1.0 gtk+-3.0) $(CORE_LIBS) -o $@
.PHONY: test-ibus
test-ibus: $(BUILD_DIR)/test-ibus
	@$(call RUN_BIN,$<)
