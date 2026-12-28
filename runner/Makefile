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

TARGET      := $(OUT_DIR)/oyuha
SRCS        := main.c http.c unpack.c pull.c state.c pasta.c
OBJS        := $(patsubst %.c,$(BUILD_DIR)/%.o,$(SRCS))

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(LOCAL_CFLAGS) $(LDFLAGS) -o $@ $(OBJS) -L$(LIB_DIR) -ltar -lsha -ljson -lstd

$(BUILD_DIR)/main.o: main.c pull.h unpack.h state.h pasta.h $(INC_DIR)/std.h $(INC_DIR)/net.h $(INC_DIR)/json/json.h $(INC_DIR)/sha/sha256.h $(INC_DIR)/syscall/syscall.h
$(BUILD_DIR)/pasta.o: pasta.c pasta.h http.h $(INC_DIR)/std.h $(INC_DIR)/sha/sha256.h $(INC_DIR)/syscall/syscall.h
$(BUILD_DIR)/state.o: state.c state.h $(INC_DIR)/std.h $(INC_DIR)/syscall/syscall.h
$(BUILD_DIR)/http.o: http.c http.h $(INC_DIR)/std.h $(INC_DIR)/syscall/syscall.h
$(BUILD_DIR)/unpack.o: unpack.c unpack.h $(INC_DIR)/std.h $(INC_DIR)/tar/tar.h $(INC_DIR)/syscall/syscall.h
$(BUILD_DIR)/pull.o: pull.c pull.h http.h unpack.h $(INC_DIR)/std.h $(INC_DIR)/json/json.h $(INC_DIR)/sha/sha256.h $(INC_DIR)/syscall/syscall.h

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(LOCAL_CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) $(OBJS)
