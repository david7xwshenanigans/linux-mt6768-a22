CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror

all: test_core

test_core: test_core.c
	$(CROSS_CC) $(CFLAGS) -o $@ $<

clean:
	rm -f test_core

.PHONY: all clean
