#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Boots Emberix under QEMU on both firmware paths and checks the serial log.
# Usage: tools/qemu-test.sh <build-dir-with-SELFTEST-kernel> <path/to/OVMF.fd>
# The self-test kernel leaves via the isa-debug-exit device, so QEMU's exit status is 33.
set -u
B=${1:?build dir}
OVMF=${2:-}
QEMU=${QEMU:-qemu-system-x86_64}
status=0

run() {            # name, extra qemu args...
	name=$1; shift
	log="$B/serial-$name.log"
	rm -f "$log"
	timeout 60 "$QEMU" -m 256M -display none -no-reboot -serial "file:$log" \
		-device isa-debug-exit,iobase=0xf4,iosize=0x04 "$@" >/dev/null 2>&1
	rc=$?
	if [ "$rc" -eq 33 ] && grep -q "EMBERIX BOOT OK" "$log"; then
		echo "PASS  $name  ($(grep -m1 'Boot timing' "$log" || echo 'no timing line'))"
	else
		echo "FAIL  $name  (qemu exit $rc); last log lines:"; tail -n 15 "$log" 2>/dev/null
		status=1
	fi
}

if [ -n "$OVMF" ]; then
	run uefi -bios "$OVMF" -drive "format=raw,file=fat:rw:$B/esp"
else
	echo "SKIP  uefi (no OVMF firmware found)"
fi
run bios -drive "format=raw,file=$B/emberix-bios.img"
exit $status
