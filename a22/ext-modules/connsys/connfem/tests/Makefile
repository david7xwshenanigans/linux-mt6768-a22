CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror

all: test_connfem

test_connfem: test_connfem.c
	$(CROSS_CC) $(CFLAGS) -o $@ $<

clean:
	rm -f test_connfem

.PHONY: all clean
