CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror

all: test_ion

test_ion: test_ion.c ../ion_uapi_a22.h
	$(CROSS_CC) $(CFLAGS) -o $@ $<

clean:
	rm -f test_ion

.PHONY: all clean
