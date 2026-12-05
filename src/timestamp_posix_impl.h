#ifndef SETTIMEOUT_TIMESTAMP_POSIX_IMPL_H
#define SETTIMEOUT_TIMESTAMP_POSIX_IMPL_H

#ifndef _WIN32

#include "timeconv.h"
#include "timestamp.h"

Timestamp::Timestamp() {
  clock_gettime(CLOCK_MONOTONIC, &time);
}

Timestamp::Timestamp(double millis) : Timestamp() {
  time = addMilliseconds(time, millis);
}

bool Timestamp::future() const {
  return *this > Timestamp();
}

bool Timestamp::operator<(const Timestamp &other) const {
  return time.tv_sec < other.time.tv_sec ||
         (time.tv_sec == other.time.tv_sec && time.tv_nsec < other.time.tv_nsec);
}

double Timestamp::diff_millis(const Timestamp &other) const {
  return static_cast<double>(time.tv_sec - other.time.tv_sec) * 1000 +
         (time.tv_nsec - other.time.tv_nsec) / 1.0e6;
}

#endif // _WIN32

#endif
