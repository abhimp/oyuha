CC          ?= gcc
AR          ?= ar
CFLAGS      ?= -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
LDFLAGS     ?= -nostdlib -nostartfiles -static -Wl,-e,_start -Wl,--build-id=none

ROOT_DIR    ?= ..
BUILD_DIR   ?= .
RELEASE_DIR ?= $(ROOT_DIR)/release
OUT_DIR     ?= .
LIB_DIR     ?= $(RELEASE_DIR)/lib

INC_DIR      := $(RELEASE_DIR)/include
LOCAL_CFLAGS := -I$(INC_DIR) $(CFLAGS)

TARGET       := $(OUT_DIR)/hello
SRCS         := main.c
OBJS         := $(patsubst %.c,$(BUILD_DIR)/%.o,$(SRCS))

.PHONY: all run clean

all: $(TARGET)

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(LOCAL_CFLAGS) $(LDFLAGS) -o $@ $(OBJS) -L$(LIB_DIR) -lstd

$(BUILD_DIR)/main.o: main.c $(INC_DIR)/std.h

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(LOCAL_CFLAGS) -c -o $@ $<

run: $(TARGET)
	$(TARGET)

clean:
	rm -f $(TARGET) $(OBJS)
