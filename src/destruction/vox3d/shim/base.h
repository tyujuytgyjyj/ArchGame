#pragma once
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
#define B3_API extern "C"
#else
#define B3_API
#endif

#define B3_UNUSED(x) ((void)(x))
#define B3_ASSERT(cond) ((void)0)
#define B3_SECRET_COOKIE 1159023
#define B3_MAX_WORKERS 8
