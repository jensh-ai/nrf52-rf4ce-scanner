#!/bin/sh
# Build the host harness for the firmware's RF4CE target code (needs gcc and
# OpenSSL headers). Output: test/firmware/harness
set -e
cd "$(dirname "$0")"
FW=../../firmware/src
gcc -std=gnu11 -Wall -Wextra -Werror -O1 -Istubs -I"$FW" \
	harness.c "$FW/target.c" "$FW/keys.c" "$FW/ccm.c" "$FW/mac.c" -lcrypto -o harness
