# Spark, the kernel interface

Spark is the minimal set of kernel primitives every Shape routes to. The manifesto
standardizes it; this document is the spec the master build prompt asks for.

**Defined once.** `core/lua/ember/spark.lua` is the only list. `tools/sparkgen.py` reads
it and generates `build/gen/spark_ids.h` (the numbers) and `build/gen/spark_table.c` (the
kernel's table). `tests/test_spark.c` and `tools/sparkgen.py --check` fail the build if the
two ever disagree. There is no second copy to keep in step.

## Naming

`group.action`, lower case, one dot: `file.open`, `time.now`, `route.decide`. Nine groups:

| group | what it covers | calls |
|---|---|---|
| `cup` | processes: create, start, exit, wait, signal, self, limit, grant, revoke | 9 |
| `mem` | map, unmap, protect, share, info | 5 |
| `file` | open, close, read, write, seek, stat, list, make, remove, rename, sync | 11 |
| `setting` | get, set, list, layer, undo | 5 |
| `message` | send, recv, ring, close | 4 |
| `time` | now, mono, sleep, timer, zone | 5 |
| `device` | open, ioctl, close, list | 4 |
| `route` | decide, explain | 2 |
| `sys` | info, bench, panic, write | 4 |

49 calls in total, inside the 40 to 60 the master prompt asks for. Numbers are permanent:
a compiled Shape or script keeps working, and a removed number is never reused.

## What a call costs

Every call carries a cost class, and the class is a promise about the hot path:

* **constant** (0): a register-level answer, no allocation, no loop over user data.
* **path** (1): one route-table probe per path level. O(path depth), no locks, because the
  compiled table is immutable and shared read-only between CPUs.
* **block** (2): may wait for a device or another Cup, and may return `AGAIN`.

Nothing in the table interprets Lua. By the time a Cup runs, its Shape is a flat table and
its script is compiled, so a call decision is a number and a lookup.

## Arguments, results and errors

Each call declares `args` (0 to 6) and `rets` (0 to 3). More than that means the design is
wrong, not that the table needs a bigger limit. The error vocabulary is fixed and lives in
the same file:

| code | name | when |
|---|---|---|
| 0 | OK | the call succeeded |
| 1 | INVALID | bad argument: wrong type, range or alignment |
| 2 | PROHIBITED | the Cup's Shape denies this request (the only answer to a denial) |
| 3 | BAD_HANDLE | the handle is not one this Cup holds |
| 4 | NO_MEMORY | no memory for this request |
| 5 | NOT_FOUND | the named file, setting or device does not exist |
| 6 | EXISTS | the name is already taken |
| 7 | BUSY | the resource is in use by someone else |
| 8 | AGAIN | nothing is ready yet; ask again |
| 9 | TIMEOUT | the wait expired |
| 10 | TOO_LARGE | the request is over the size this call allows |
| 11 | NO_SPACE | the filesystem or setting store is full |
| 12 | UNSUPPORTED | this Emberix build does not provide it |
| 13 | CANCELLED | the work was cancelled |
| 14 | INTERRUPTED | a signal interrupted the wait |
| 15 | NOT_EMPTY | the folder still has contents |

## Capabilities

A handle is a capability: an app can only use what it was given. Each call names the
capability a Cup must hold: `none`, `cup`, `mem`, `file`, `setting`, `message`, `time`,
`device`. `route.decide`, `route.explain`, `time.mono`, `time.sleep`, `cup.self` and the
`sys` calls need no capability, because they only tell a Cup about itself.

## Three answers, for calls too

Paths get Deny, Route or Synthesize from a Shape's route table. Calls get the same three
answers from an API map (`docs/API-MAP.md`): Deny returns `PROHIBITED`, Route becomes one
Spark call chosen at compile time, Synthesize is answered by a named stand-in inside the
Cup. A call that is not in the map is denied.

## What is real today, and what is not

Honest status for this build (`0.4.0-m4`):

* **Real:** the table itself, generated into the kernel and verified at boot; the C and Lua
  lookups; the cost, capability and error data; the API maps and their resolver; the
  `SYSCALL` entry path and the per-Cup dispatch, which executes `sys.write`, `cup.self`,
  `cup.exit`, `time.now`, `time.mono` and `route.decide` for a program in ring 3.
* **The file calls are real:** `file.open`, `file.close`, `file.read`, `file.write`, `file.seek`,
  `file.stat`, `file.make`, `file.remove` and `file.sync` run on the tree (`vfs_*`) behind
  `SPARK_CAP_FILE`, and a handle belongs to the Cup that opened it. Shapes: `file.open(path, len,
  mode)` with mode 1 read, 2 write (a write handle starts at the end), 3 both, answering a handle;
  `file.read(handle, buf, want, *got)` and `file.write(handle, buf, len, *done)`, both moving the
  bytes through a kernel buffer; `file.seek(handle, offset, whence)` with whence 0 start, 1 here, 2
  end, answering the new position; `file.stat(path, len)` answering the size; `file.make(path,
  len)`; `file.remove(path, len)`, refused while a handle is open on it; `file.sync(handle)`, which
  has nothing to flush because a write reaches the volume before the call returns.
* **Still `UNSUPPORTED`, and counted:** `file.list` and `file.rename`. `file.list`'s three
  arguments leave no room for both a buffer and its length, and `file.rename`'s three leave none for
  the second path's length. Both need their shape decided before they are written: a name written
  back into a buffer whose size the kernel was never told is a fault that cannot be undone later.
* **Not run yet:** the ring 3 entry and the `syscall` path have never been booted (see
  `docs/USERSPACE.md` for how to bisect with the `noring3` image).
* **Planned, deliberately not in the table:** `file.lock`, `message.poll`, `device.wait`,
  `time.alarm`. They arrive with the milestone that implements them; adding a call before
  it exists would make the table a wish list.
