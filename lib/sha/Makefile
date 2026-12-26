CC          ?= gcc
AR          ?= ar
CFLAGS      ?= -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
ARFLAGS     := rcs

ROOT_DIR    ?= ../..
BUILD_DIR   ?= .
RELEASE_DIR ?= .
LIB_DIR     ?= $(if $(filter .,$(RELEASE_DIR)),.,$(RELEASE_DIR)/lib)

IS_RELEASE  := $(if $(filter .,$(RELEASE_DIR)),0,1)
INC_OUT     := $(RELEASE_DIR)/include/sha

TARGET      := $(LIB_DIR)/libsha.a
SRCS        := sha256.c
OBJS        := $(patsubst %.c,$(BUILD_DIR)/%.o,$(SRCS))

.PHONY: all clean headers

all: $(TARGET) $(if $(filter 1,$(IS_RELEASE)),headers)

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	$(AR) $(ARFLAGS) $@ $(OBJS)

headers:
	@mkdir -p $(INC_OUT)
	cp sha256.h $(INC_OUT)/

$(BUILD_DIR)/sha256.o: sha256.c sha256.h

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) $(OBJS)
