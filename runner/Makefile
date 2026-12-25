CC       := gcc
TARGET   := oyuha-run
LIB_DIR  := ../lib
JSON_DIR := $(LIB_DIR)/json
SRCS     := main.c
OBJS     := $(SRCS:.c=.o)

CFLAGS   := -I$(LIB_DIR) -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
LDFLAGS  := -nostdlib -nostartfiles -static -Wl,-e,_start -Wl,--build-id=none

.PHONY: all clean libs

all: $(TARGET)

libs:
	$(MAKE) -C $(LIB_DIR)
	$(MAKE) -C $(JSON_DIR)

$(TARGET): $(OBJS) libs
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS) -L$(JSON_DIR) -ljson -L$(LIB_DIR) -lstd

main.o: main.c $(LIB_DIR)/std.h $(JSON_DIR)/json.h $(LIB_DIR)/syscall/syscall.h

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) $(OBJS)
