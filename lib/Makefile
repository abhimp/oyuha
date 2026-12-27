ifeq ($(origin CC),default)
CC := gcc
endif
ifeq ($(origin AR),default)
AR := ar
endif
CFLAGS      ?= -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
ARFLAGS     := rcs

ROOT_DIR    ?= ..
BUILD_DIR   ?= .
RELEASE_DIR ?= .
LIB_DIR     ?= $(if $(filter .,$(RELEASE_DIR)),.,$(RELEASE_DIR)/lib)

IS_RELEASE  := $(if $(filter .,$(RELEASE_DIR)),0,1)
INC_OUT     := $(RELEASE_DIR)/include
LOCAL_CFLAGS := -I. $(CFLAGS)

STD_SRCS    := std.c alloc.c net.c syscall/syscall.c
JSON_SRCS   := json/json.c
SHA_SRCS    := sha/sha256.c
TAR_SRCS    := tar/gzip.c tar/tar.c

STD_OBJS    := $(patsubst %.c,$(BUILD_DIR)/%.o,$(STD_SRCS))
JSON_OBJS   := $(patsubst %.c,$(BUILD_DIR)/%.o,$(JSON_SRCS))
SHA_OBJS    := $(patsubst %.c,$(BUILD_DIR)/%.o,$(SHA_SRCS))
TAR_OBJS    := $(patsubst %.c,$(BUILD_DIR)/%.o,$(TAR_SRCS))
ALL_OBJS    := $(STD_OBJS) $(JSON_OBJS) $(SHA_OBJS) $(TAR_OBJS)

STD_LIB     := $(LIB_DIR)/libstd.a
JSON_LIB    := $(LIB_DIR)/libjson.a
SHA_LIB     := $(LIB_DIR)/libsha.a
TAR_LIB     := $(LIB_DIR)/libtar.a
ALL_LIBS    := $(STD_LIB) $(JSON_LIB) $(SHA_LIB) $(TAR_LIB)

.PHONY: all clean headers

all: $(ALL_LIBS) $(if $(filter 1,$(IS_RELEASE)),headers)

$(STD_LIB): $(STD_OBJS)
	@mkdir -p $(dir $@)
	$(AR) $(ARFLAGS) $@ $(STD_OBJS)

$(JSON_LIB): $(JSON_OBJS)
	@mkdir -p $(dir $@)
	$(AR) $(ARFLAGS) $@ $(JSON_OBJS)

$(SHA_LIB): $(SHA_OBJS)
	@mkdir -p $(dir $@)
	$(AR) $(ARFLAGS) $@ $(SHA_OBJS)

$(TAR_LIB): $(TAR_OBJS)
	@mkdir -p $(dir $@)
	$(AR) $(ARFLAGS) $@ $(TAR_OBJS)

headers:
	@mkdir -p $(INC_OUT)/syscall $(INC_OUT)/json $(INC_OUT)/sha $(INC_OUT)/tar
	cp std.h net.h vdso.h $(INC_OUT)/
	cp syscall/syscall.h $(INC_OUT)/syscall/
	cp json/json.h $(INC_OUT)/json/
	cp sha/sha256.h $(INC_OUT)/sha/
	cp tar/gzip.h tar/tar.h $(INC_OUT)/tar/

$(BUILD_DIR)/std.o: std.c std.h vdso.h syscall/syscall.h
$(BUILD_DIR)/alloc.o: alloc.c std.h syscall/syscall.h
$(BUILD_DIR)/net.o: net.c net.h std.h syscall/syscall.h
$(BUILD_DIR)/syscall/syscall.o: syscall/syscall.c syscall/syscall.h syscall/syscall_amd64.h syscall/syscall_arm64.h syscall/syscall_x86.h
$(BUILD_DIR)/json/json.o: json/json.c json/json.h std.h
$(BUILD_DIR)/sha/sha256.o: sha/sha256.c sha/sha256.h
$(BUILD_DIR)/tar/gzip.o: tar/gzip.c tar/gzip.h std.h
$(BUILD_DIR)/tar/tar.o: tar/tar.c tar/tar.h tar/gzip.h std.h syscall/syscall.h

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(LOCAL_CFLAGS) -c -o $@ $<

clean:
	rm -f $(ALL_LIBS) $(ALL_OBJS)
