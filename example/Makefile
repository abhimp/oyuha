CC      := gcc
TARGET  := hello
LIB_DIR := ../lib
LIB     := $(LIB_DIR)/libstd.a
SRCS    := main.c
OBJS    := $(SRCS:.c=.o)

CFLAGS  := -I$(LIB_DIR) -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
LDFLAGS := -nostdlib -nostartfiles -static -Wl,-e,_start -Wl,--build-id=none

.PHONY: all run clean lib

all: $(TARGET)

lib:
	$(MAKE) -C $(LIB_DIR)

$(LIB): lib

$(TARGET): $(OBJS) $(LIB)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS) -L$(LIB_DIR) -lstd

main.o: main.c

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

run: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(TARGET) $(OBJS)
	$(MAKE) -C $(LIB_DIR) clean
