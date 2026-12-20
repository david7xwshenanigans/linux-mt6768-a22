#!/bin/sh
# Gate 1 helper: build shims against linux-mt6768 with W=1, trimmed output.
cd "$(dirname "$0")/../shims" || exit 1
make W=1 2>&1 | head -n 45
