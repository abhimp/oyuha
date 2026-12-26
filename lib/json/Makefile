CC          ?= gcc
AR          ?= ar
CFLAGS      ?= -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
ARFLAGS     := rcs

ROOT_DIR    ?= ../..
BUILD_DIR   ?= .
RELEASE_DIR ?= .
LIB_DIR     ?= $(if $(filter .,$(RELEASE_DIR)),.,$(RELEASE_DIR)/lib)

IS_RELEASE   := $(if $(filter .,$(RELEASE_DIR)),0,1)
INC_OUT      := $(RELEASE_DIR)/include/json
LOCAL_CFLAGS := -I$(ROOT_DIR)/lib $(CFLAGS)

TARGET       := $(LIB_DIR)/libjson.a
SRCS         := json.c
OBJS         := $(patsubst %.c,$(BUILD_DIR)/%.o,$(SRCS))

.PHONY: all clean headers

all: $(TARGET) $(if $(filter 1,$(IS_RELEASE)),headers)

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	$(AR) $(ARFLAGS) $@ $(OBJS)

headers:
	@mkdir -p $(INC_OUT)
	cp json.h $(INC_OUT)/

$(BUILD_DIR)/json.o: json.c json.h $(ROOT_DIR)/lib/std.h

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(LOCAL_CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) $(OBJS)
