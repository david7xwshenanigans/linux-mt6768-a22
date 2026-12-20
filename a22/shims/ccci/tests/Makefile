CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror

all: test_ccci

test_ccci: test_ccci.c ../ccci_uapi_a22.h
	$(CROSS_CC) $(CFLAGS) -I.. -o $@ $<

clean:
	rm -f test_ccci

.PHONY: all clean
