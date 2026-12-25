CC      := gcc
AR      := ar
TARGET  := libjson.a
SRCS    := json.c
OBJS    := $(SRCS:.c=.o)

CFLAGS  := -I.. -Wall -Wextra -O2 -ffreestanding -fno-builtin -fno-stack-protector -fno-asynchronous-unwind-tables -fno-pie
ARFLAGS := rcs

.PHONY: all clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(AR) $(ARFLAGS) $@ $(OBJS)

json.o: json.c json.h ../std.h

%.o: %.c
	$(CC) $(CFLAGS) -c -o $@ $<

clean:
	rm -f $(TARGET) $(OBJS)
