CROSS_CC := aarch64-linux-gnu-gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror

all: test_ged

test_ged: test_ged.c ../ged_uapi_a22.h
	$(CROSS_CC) $(CFLAGS) -o $@ test_ged.c

clean:
	rm -f test_ged

.PHONY: all clean
