/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef LIFT_CEILING_H
#define LIFT_CEILING_H
#include <stdint.h>
#include <stddef.h>
void lift_ceiling_record(uint64_t now_ns);
size_t lift_ceiling_format(char *dst, size_t capacity);
#endif
