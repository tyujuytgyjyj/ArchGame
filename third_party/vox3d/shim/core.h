#pragma once
#include <stdlib.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

static inline void* b3Alloc(size_t size) { return malloc(size ? size : 1); }
static inline void* b3AllocZeroed(size_t size) { return calloc(1, size ? size : 1); }
static inline void b3Free(void* ptr, size_t size) { (void)size; free(ptr); }

uint64_t b3GetTicks(void);
float b3GetMilliseconds(uint64_t ticks);

#ifdef __cplusplus
}
#endif
