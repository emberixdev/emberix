/* SPDX-License-Identifier: Apache-2.0 */
/*
 * The parts of the system tree the kernel writes rather than embeds.
 *
 * Right now that is the readme, the empty notes file the editor saves into, and one text file
 * per system library listing the exports it has and where each call goes. They are written at
 * boot, so the file manager and the shell list what the running system actually has - which is
 * the whole point of the tree - and they are written by a function the host test suite can
 * call, so "the folder lists its files" is a checked fact and not a claim.
 */
#ifndef FS_SYSGEN_H
#define FS_SYSGEN_H

#include <emberix/types.h>

/* Write the generated files into an existing tree. Returns the number of files written. */
unsigned sysgen_files(const char *readme_text);
/* The folders sysgen_files() needs; made if missing. False when the tree cannot hold them. */
bool sysgen_dirs(void);

#endif
