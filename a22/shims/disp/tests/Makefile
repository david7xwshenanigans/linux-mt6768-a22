CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror -I..

all: test_disp

test_disp: test_disp.c ../disp_uapi_a22.h
	$(CROSS_CC) $(CFLAGS) -o $@ $<

clean:
	rm -f test_disp

.PHONY: all clean
