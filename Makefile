ifeq ($(origin CC),default)
CC := gcc
endif
ifeq ($(origin AR),default)
AR := ar
endif
STRIP ?= strip

override ROOT_DIR    := $(abspath $(if $(ROOT_DIR),$(ROOT_DIR),$(CURDIR)))
override BUILD_DIR   := $(abspath $(if $(BUILD_DIR),$(BUILD_DIR),$(ROOT_DIR)/build))
override RELEASE_DIR := $(abspath $(if $(RELEASE_DIR),$(RELEASE_DIR),$(ROOT_DIR)/release))
override OUT_DIR     := $(abspath $(if $(OUT_DIR),$(OUT_DIR),$(ROOT_DIR)))
override LIB_DIR     := $(abspath $(if $(LIB_DIR),$(LIB_DIR),$(RELEASE_DIR)/lib))

CFLAGS      ?= -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
LDFLAGS     ?= -nostdlib -nostartfiles -static -Wl,-e,_start -Wl,--build-id=none

export CC AR CFLAGS LDFLAGS ROOT_DIR RELEASE_DIR LIB_DIR

SUB_VARS := ROOT_DIR="$(ROOT_DIR)" RELEASE_DIR="$(RELEASE_DIR)" LIB_DIR="$(LIB_DIR)"

.PHONY: all libs runner example run clean

all: libs runner example

libs:
	$(MAKE) -C $(ROOT_DIR)/lib $(SUB_VARS) BUILD_DIR="$(BUILD_DIR)/lib"

runner: libs
	$(MAKE) -C $(ROOT_DIR)/runner $(SUB_VARS) BUILD_DIR="$(BUILD_DIR)/runner" OUT_DIR="$(OUT_DIR)"

example: libs
	$(MAKE) -C $(ROOT_DIR)/example $(SUB_VARS) BUILD_DIR="$(BUILD_DIR)/example" OUT_DIR="$(OUT_DIR)"

run: example
	$(OUT_DIR)/hello

clean:
	$(MAKE) -C $(ROOT_DIR)/example $(SUB_VARS) BUILD_DIR="$(BUILD_DIR)/example" OUT_DIR="$(OUT_DIR)" clean
	$(MAKE) -C $(ROOT_DIR)/runner $(SUB_VARS) BUILD_DIR="$(BUILD_DIR)/runner" OUT_DIR="$(OUT_DIR)" clean
	$(MAKE) -C $(ROOT_DIR)/lib $(SUB_VARS) BUILD_DIR="$(BUILD_DIR)/lib" clean
	@for d in "$(BUILD_DIR)" "$(RELEASE_DIR)" "$(OUT_DIR)"; do \
		case "$$d" in \
			""|"/"|"$(HOME)") \
				echo "error: refusing to remove unsafe directory '$$d'" >&2; \
				exit 1 ;; \
			"$(ROOT_DIR)") \
				echo "skipping rm -rf on ROOT_DIR '$$d'" ;; \
			*) \
				rm -rf "$$d" ;; \
		esac; \
	done
