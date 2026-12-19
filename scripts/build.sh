#!/bin/bash
# Build and flash the firmware in a podman container.
#
#   scripts/build.sh [build]       build the firmware (default)
#   scripts/build.sh image         (re)build the container image
#   scripts/build.sh flash [port]  flash the nice!nano: 1200 baud touch on its
#                                  USB port (default /dev/ttyACM0) starts the
#                                  UF2 bootloader, west flash -r uf2 copies
#   scripts/build.sh clean         remove the build directory
#
# The image is built on first use. The checkout is bind-mounted, so the
# result ends up in firmware/build. A build fails if the compiler reports
# any warning.
#
# Extra podman options, e.g. for a proxy, can be passed via the environment:
#   PODMAN_BUILD_ARGS   added to "podman build"
#   PODMAN_RUN_ARGS     added to "podman run"

set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
ZEPHYR_VERSION=v4.0.0
# Generic nRF52 Zephyr image, shared with other nRF52 projects
IMAGE=localhost/zephyr-nrf52:$ZEPHYR_VERSION

read -ra build_args <<< "${PODMAN_BUILD_ARGS:-}"
read -ra run_args <<< "${PODMAN_RUN_ARGS:-}"

build_image()
{
	echo "== building image $IMAGE"
	podman build "${build_args[@]}" --build-arg "ZEPHYR_VERSION=$ZEPHYR_VERSION" \
		-t "$IMAGE" "$ROOT/containers/zephyr-nrf52"
}

ensure_image()
{
	podman image exists "$IMAGE" || build_image
}

# Fail if the log contains compiler warnings.
check_warnings()
{
	local log=$1

	if grep -q "warning:" "$log"; then
		echo "== warnings found:" >&2
		grep -A3 "warning:" "$log" >&2
		return 1
	fi
}

build()
{
	local log=$ROOT/firmware/build.log

	ensure_image
	echo "== building firmware"
	podman run --rm "${run_args[@]}" -v "$ROOT:/work:Z" -w /work/firmware "$IMAGE" \
		west build -p auto -b nice_nano -d build . 2>&1 | tee "$log"
	check_warnings "$log"
	echo "== firmware: firmware/build/zephyr/zephyr.uf2"
}

# Mount point of the nice!nano UF2 drive, empty if not mounted.
# findmnt fails when nothing matches; with "set -e -o pipefail" that must
# not end the script.
uf2_mount()
{
	findmnt -rn -S LABEL=NICENANO -o TARGET 2>/dev/null | head -n 1 || true
}

flash()
{
	local port=${1:-/dev/ttyACM0} mount dev i

	build

	mount=$(uf2_mount)
	if [ -z "$mount" ]; then
		if [ ! -e "$port" ]; then
			echo "== $port not found: connect the nice!nano or double-tap reset" >&2
			return 1
		fi
		echo "== 1200 baud touch on $port: starting the UF2 bootloader"
		stty -F "$port" 1200 2>/dev/null || true

		for i in $(seq 1 30); do
			sleep 0.5
			mount=$(uf2_mount)
			[ -n "$mount" ] && break
			dev=/dev/disk/by-label/NICENANO
			# Not auto-mounted (no desktop automounter): mount it via udisks.
			if [ -e "$dev" ] && command -v udisksctl >/dev/null; then
				udisksctl mount -b "$dev" >/dev/null 2>&1 || true
			fi
		done
	fi
	if [ -z "$mount" ]; then
		echo "== NICENANO drive did not appear; double-tap reset and run again" >&2
		return 1
	fi

	echo "== copying to $mount"
	podman run --rm "${run_args[@]}" -v "$ROOT:/work:Z" -v "$mount:$mount" \
		-w /work/firmware "$IMAGE" west flash -d build -r uf2
}

case "${1:-build}" in
build)
	build
	;;
image)
	build_image
	;;
flash)
	flash "${2:-}"
	;;
clean)
	rm -rf "$ROOT/firmware/build" "$ROOT/firmware/build.log"
	;;
*)
	sed -n '2,17p' "$0" >&2
	exit 1
	;;
esac
