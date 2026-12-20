CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror

all: test_sec

test_sec: test_sec.c
	$(CROSS_CC) $(CFLAGS) -o $@ $<

clean:
	rm -f test_sec

.PHONY: all clean
