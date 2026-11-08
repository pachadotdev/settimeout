#ifndef _SETTIMEOUT_TIMECONV_H_
#define _SETTIMEOUT_TIMECONV_H_

// Some platforms (Win32, previously some Mac versions) use
// tinycthread.h to provide timespec. Whether tinycthread
// defines timespec or not, we want it to be consistent for
// anyone who uses these functions.
#include "tinycthread.h"

inline timespec addMilliseconds(const timespec &time, double millis) {
  timespec ts = time;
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
