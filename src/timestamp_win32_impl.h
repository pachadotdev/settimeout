#ifndef SETTIMEOUT_TIMESTAMP_WIN32_IMPL_H
#define SETTIMEOUT_TIMESTAMP_WIN32_IMPL_H

#ifdef _WIN32

#include "timestamp.h"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace {
double ticks_per_millisecond() {
  static const double frequency = [] {
    LARGE_INTEGER freq;
    QueryPerformanceFrequency(&freq);
    return static_cast<double>(freq.QuadPart) / 1000;
  }();
  return frequency;
}
} // namespace

Timestamp::Timestamp() {
  LARGE_INTEGER count;
  QueryPerformanceCounter(&count);
  ticks = count.QuadPart;
}

Timestamp::Timestamp(double millis) : Timestamp() {
  ticks += static_cast<std::int64_t>(millis * ticks_per_millisecond());
}

bool Timestamp::future() const {
  return *this > Timestamp();
}

bool Timestamp::operator<(const Timestamp &other) const {
  return ticks < other.ticks;
}

double Timestamp::diff_millis(const Timestamp &other) const {
  return static_cast<double>(ticks - other.ticks) / ticks_per_millisecond();
}

#endif // WIN32

#endif
