CC      := gcc
AR      := ar
TARGET  := libstd.a
SRCS    := std.c alloc.c syscall/syscall.c
OBJS    := $(SRCS:.c=.o)

CFLAGS  := -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
ARFLAGS := rcs

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(AR) $(ARFLAGS) $@ $(OBJS)

std.o: std.c std.h vdso.h syscall/syscall.h
alloc.o: alloc.c std.h syscall/syscall.h
syscall/syscall.o: syscall/syscall.c syscall/syscall.h syscall/syscall_amd64.h syscall/syscall_arm64.h syscall/syscall_x86.h

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) $(OBJS)
