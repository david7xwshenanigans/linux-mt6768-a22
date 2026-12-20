CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror

all: test_isp

test_isp: test_isp.c ../isp_uapi_a22.h
	$(CROSS_CC) $(CFLAGS) -o $@ $<

clean:
	rm -f test_isp

.PHONY: all clean
