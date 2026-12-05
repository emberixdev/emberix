"""Print MD5's K table from RFC 1321's formula, so the constants in kernel/lib/md5.c are
derived rather than transcribed."""
import math
K = [int(abs(math.sin(i + 1)) * 2 ** 32) & 0xFFFFFFFF for i in range(64)]
for i in range(0, 64, 4):
    print('\t' + ' '.join('0x%08Xu,' % k for k in K[i:i + 4]))
