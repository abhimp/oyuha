CC      := gcc
AR      := ar
TARGET  := libsha.a
SRCS    := sha256.c
OBJS    := $(SRCS:.c=.o)

CFLAGS  := -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
ARFLAGS := rcs

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(AR) $(ARFLAGS) $@ $(OBJS)

sha256.o: sha256.c sha256.h

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) $(OBJS)
