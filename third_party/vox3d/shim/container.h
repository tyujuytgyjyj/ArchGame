#pragma once
#include <stdlib.h>
#include <string.h>

#define b3Array(T) b3Array_##T
#define b3DeclareArrayNative(T) \
    typedef struct b3Array_##T { T* data; int count; int capacity; } b3Array_##T

#define b3Array_Clear(a) do { (a).count = 0; } while (0)
#define b3Array_Destroy(a) do { free((a).data); (a).data = NULL; (a).count = 0; (a).capacity = 0; } while (0)
#define b3Array_Reserve(a, cap) do { \
    if ((cap) > (a).capacity) { \
        int nc = (a).capacity ? (a).capacity * 2 : 16; \
        while (nc < (cap)) nc *= 2; \
        void* np = realloc((a).data, (size_t)nc * sizeof(*(a).data)); \
        if (np) { (a).data = np; (a).capacity = nc; } \
    } \
} while (0)
#define b3Array_Push(a, val) do { \
    b3Array_Reserve((a), (a).count + 1); \
    (a).data[(a).count++] = (val); \
} while (0)
#define b3Array_Append(a, ptr, n) do { \
    int _n = (n); \
    if (_n > 0) { \
        b3Array_Reserve((a), (a).count + _n); \
        memcpy((a).data + (a).count, (ptr), (size_t)_n * sizeof(*(a).data)); \
        (a).count += _n; \
    } \
} while (0)
#define b3Array_Resize(a, n) do { \
    int _n = (n); \
    b3Array_Reserve((a), _n); \
    if (_n > (a).count) memset((a).data + (a).count, 0, (size_t)(_n - (a).count) * sizeof(*(a).data)); \
    (a).count = _n; \
} while (0)

b3DeclareArrayNative(int);
b3DeclareArrayNative(b3Vec3i);
