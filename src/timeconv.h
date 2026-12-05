#ifndef _SETTIMEOUT_TIMECONV_H_
#define _SETTIMEOUT_TIMECONV_H_

#include <ctime>

template <typename T> inline T addMilliseconds(const T &time, double millis) {
  T ts = time;
  time_t whole = static_cast<time_t>(millis / 1000);
  ts.tv_sec += whole;
  ts.tv_nsec += (millis - static_cast<double>(whole) * 1000) * 1e6L;
  if (ts.tv_nsec < 0) {
    ts.tv_nsec += 1e9L;
    ts.tv_sec--;
  }
  if (ts.tv_nsec >= 1e9L) {
    ts.tv_nsec -= 1e9L;
    ts.tv_sec++;
  }
  return ts;
}

#endif // _SETTIMEOUT_TIMECONV_H_
