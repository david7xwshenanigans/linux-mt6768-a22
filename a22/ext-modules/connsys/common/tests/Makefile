# SPDX-License-Identifier: GPL-2.0
CROSS_CC ?= aarch64-linux-gnu-gcc
CFLAGS := -static -O2 -Wall -Wextra -Werror

.PHONY: all clean

all: test_wmt

test_wmt: test_wmt.c
	$(CROSS_CC) $(CFLAGS) -o $@ $<

clean:
	rm -f test_wmt
