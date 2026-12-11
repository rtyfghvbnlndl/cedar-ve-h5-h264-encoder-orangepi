#!/bin/sh
# Build both kernel modules.
#
#   ./scripts/build.sh                       against the running kernel
#   KDIR=/path/to/linux ./scripts/build.sh   against a kernel tree
#   ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- KDIR=... ./scripts/build.sh
set -e

cd "$(dirname "$0")/.."
KDIR=${KDIR:-/lib/modules/$(uname -r)/build}

if [ ! -d "$KDIR" ]; then
	echo "kernel build dir not found: $KDIR" >&2
	echo "set KDIR=/path/to/kernel/source" >&2
	exit 1
fi

for m in kernel/cedar_ve kernel/ion_shim; do
	echo "==> $m"
	make -C "$KDIR" M="$PWD/$m" \
		${ARCH:+ARCH=$ARCH} \
		${CROSS_COMPILE:+CROSS_COMPILE=$CROSS_COMPILE} \
		modules
done

echo
ls -l kernel/cedar_ve/cedar_ve.ko kernel/ion_shim/ion_shim.ko
