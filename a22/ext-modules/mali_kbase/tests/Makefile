CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS := -static -O2 -Wall -Wextra -Werror

.PHONY: all clean

all: test_mali

test_mali: test_mali.c
	$(CROSS_CC) $(CFLAGS) -o $@ $<

clean:
	rm -f test_mali
