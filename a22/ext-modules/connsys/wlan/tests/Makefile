CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS := -static -O2 -Wall -Wextra -Werror

all: test_wifi

test_wifi: test_wifi.c
	$(CROSS_CC) $(CFLAGS) -o $@ $<

clean:
	rm -f test_wifi

.PHONY: all clean
