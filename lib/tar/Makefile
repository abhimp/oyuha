CC      := gcc
AR      := ar
TARGET  := libtar.a
SRCS    := gzip.c tar.c
OBJS    := $(SRCS:.c=.o)

CFLAGS  := -I.. -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
ARFLAGS := rcs

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(AR) $(ARFLAGS) $@ $(OBJS)

gzip.o: gzip.c gzip.h ../std.h
tar.o: tar.c tar.h gzip.h ../std.h ../syscall/syscall.h

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) $(OBJS)
