# SPDX-License-Identifier: BSD-3-Clause

CC ?= gcc
CFLAGS ?= -O2 -Wall -Wextra -Werror -std=c99 -D_FILE_OFFSET_BITS=64
LDLIBS ?= -lz -lm

TARGET := mt6855-raw2png

.PHONY: all clean

all: $(TARGET)

$(TARGET): mt6855-raw2png.c
	$(CC) $(CFLAGS) -o $@ $< $(LDLIBS)

clean:
	rm -f $(TARGET)
