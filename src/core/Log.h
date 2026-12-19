// Minimal logger: writes to archgame.log and stdout. Thread-safe.
#pragma once

#include <string>

namespace ag {

void logInit(const std::string& path);
void logf(const char* fmt, ...);
void logShutdown();
// High resolution clock in seconds since program start.
double nowSeconds();

}  // namespace ag
