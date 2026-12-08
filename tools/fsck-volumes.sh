#!/bin/sh
# The volumes the FAT tests wrote, judged by a tool that shares no code with the writer.
#
# A writer that only its own reader agrees with has not been checked. fsck.fat is the outside
# opinion: it walks the FAT and the directories and says whether what is there hangs together.
# The images are the ones test_fat and test_mount leave in /tmp during `make test`.
set -u

FSCK=""
for c in fsck.fat /usr/sbin/fsck.fat /sbin/fsck.fat dosfsck; do
	if command -v "$c" >/dev/null 2>&1; then
		FSCK=$c
		break
	fi
done
if [ -z "$FSCK" ]; then
	echo "   (no fsck.fat on this machine: the written volumes were not judged by an outside tool)"
	exit 0
fi

status=0
for img in /tmp/fat12-written.img /tmp/fat32-written.img /tmp/mount-written.img; do
	if [ ! -f "$img" ]; then
		echo "   $img: missing (the test that writes it did not run)"
		status=1
		continue
	fi
	out=$("$FSCK" -n "$img" 2>&1)
	if printf '%s\n' "$out" | grep -qiE 'reclaim|invalid|wrong|damaged|orphan|not a valid|error'; then
		echo "   $img: FAILED"
		printf '%s\n' "$out" | sed 's/^/     /'
		status=1
	else
		echo "   $img: clean ($(printf '%s\n' "$out" | tail -1))"
	fi
done
exit $status
