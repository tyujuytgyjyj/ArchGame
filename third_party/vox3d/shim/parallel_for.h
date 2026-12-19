#pragma once
typedef void b3ParallelForFcn(int startIndex, int endIndex, int workerIndex, void* context);
static inline void b3ParallelFor(void* world, b3ParallelForFcn* fcn, int count, int minRange, void* context, const char* name) {
    (void)world; (void)minRange; (void)name;
    if (count > 0) fcn(0, count, 0, context);
}
