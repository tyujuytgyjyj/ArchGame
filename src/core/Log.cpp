#include "core/Log.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <string>
#include <mutex>

namespace ag {

static std::FILE* g_log = nullptr;
static std::mutex g_logMtx;
static const auto g_t0 = std::chrono::steady_clock::now();

double nowSeconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_t0).count();
}

void logInit(const std::string& path) {
    std::lock_guard<std::mutex> lk(g_logMtx);
    if (g_log) std::fclose(g_log);
    g_log = std::fopen(path.c_str(), "w");
}

void logf(const char* fmt, ...) {
    char small[2048];
    std::string big;
    const char* buf = small;
    va_list ap;
    va_start(ap, fmt);
    va_list ap2;
    va_copy(ap2, ap);
    int n = std::vsnprintf(small, sizeof(small), fmt, ap);
    va_end(ap);
    if (n >= (int)sizeof(small)) {   // long messages (e.g. shader compiler output) are logged in full
        big.resize((size_t)n + 1);
        std::vsnprintf(&big[0], big.size(), fmt, ap2);
        buf = big.c_str();
    }
    va_end(ap2);
    std::lock_guard<std::mutex> lk(g_logMtx);
    std::printf("[%8.3f] %s\n", nowSeconds(), buf);
    std::fflush(stdout);
    if (g_log) {
        std::fprintf(g_log, "[%8.3f] %s\n", nowSeconds(), buf);
        std::fflush(g_log);
    }
}

void logShutdown() {
    std::lock_guard<std::mutex> lk(g_logMtx);
    if (g_log) std::fclose(g_log);
    g_log = nullptr;
}

}  // namespace ag
