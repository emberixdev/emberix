/* SPDX-License-Identifier: Apache-2.0 */
#ifndef KERNEL_CORE_GRANTS_H
#define KERNEL_CORE_GRANTS_H

#include <stdbool.h>
#include <stdint.h>
#include <emberix/spark.h>

/* What a program the person started may do, decided by the path it was started from. */
uint32_t win32_program_caps(const char *path);
bool win32_program_may_set_setting(const char *path);

/* The capability a Win32 import answers to, or SPARK_CAP_NONE for one that answers to nothing. */
uint8_t win32_binding_cap(const char *dll, const char *name);

#endif
