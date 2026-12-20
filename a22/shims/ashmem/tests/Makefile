CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror

all: test_ashmem

test_ashmem: test_ashmem.c ../ashmem_uapi_a22.h
	$(CROSS_CC) $(CFLAGS) -I.. -o $@ $<

clean:
	rm -f test_ashmem

.PHONY: all clean
