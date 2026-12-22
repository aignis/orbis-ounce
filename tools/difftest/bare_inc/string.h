/* freestanding stand-in for the bare-metal difftest harness */
#pragma once
#include <stddef.h>
void *memcpy(void *, const void *, size_t);
void *memset(void *, int, size_t);
