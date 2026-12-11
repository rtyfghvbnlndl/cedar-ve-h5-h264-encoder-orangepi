#!/bin/sh
# Load the modules in the right order and report what the kernel says.
#
# ion_shim must come first: the userspace encoder allocates all of its buffers
# through /dev/ion.
#
# NOTE: never `rmmod cedar_ve` on this SoC - its exit path is a no-op on
# purpose (teardown deadlocks). Reboot to reload.
set -e

cd "$(dirname "$0")/.."
SUDO=${SUDO:-sudo}

if ! command -v insmod >/dev/null 2>&1; then
	echo "insmod not found" >&2
	exit 1
fi

$SUDO insmod kernel/ion_shim/ion_shim.ko
$SUDO insmod kernel/cedar_ve/cedar_ve.ko

echo "--- devices"
ls -l /dev/cedar_dev /dev/ion

echo "--- interrupts"
grep -i cedar /proc/interrupts || echo "(no VE interrupt registered!)"

echo "--- kernel log"
dmesg | grep -E 'cedar|ion-shim' | tail -12
