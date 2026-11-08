#ifndef _TIMESTAMP_H_
#define _TIMESTAMP_H_

#include <cstdint>
#ifndef _WIN32
#include "timeconv.h"
#endif

class Timestamp {
private:
#ifdef _WIN32
  std::int64_t ticks;
#else
  timespec time;
#endif

public:
  Timestamp();
  Timestamp(double millis);

  bool future() const;

  bool operator<(const Timestamp &other) const;
  bool operator>(const Timestamp &other) const { return other < *this; }

  double diff_millis(const Timestamp &other) const;
};

#endif // _TIMESTAMP_H_
