#ifndef SETTIMEOUT_TIMER_POSIX_IMPL_H
#define SETTIMEOUT_TIMER_POSIX_IMPL_H

#ifndef _WIN32

#include "timer_posix.h"

void Timer::bg_main() {
  Guard guard(&this->mutex);
  while (true) {

    // Guarded wait; we can't pass here until either the timer is stopped or we
    // have a wait time.
    while (!(this->stopped || this->wakeAt.has_value())) {
      this->cond.wait();
    }

    // We're stopped; return, which ends the thread.
    if (this->stopped) {
      return;
    }

    // The wake time has been set. There are three possibilities:
    // 1. The wake time is in the past. Go ahead and execute now.
    // 2. Wait for the wake time, but we're notified before time elapses.
    //    Start the loop again.
    // 3. Wait for the wake time, and time elapses. Go ahead and execute now.
    double millis = (*this->wakeAt).diff_millis(Timestamp());
    if (millis > 0) {
      // Avoid overflowing the standard library's clock duration for very
      // distant deadlines; recheck the timestamp after each bounded wait.
      bool capped = millis > 3600000;
      if (capped)
        millis = 3600000;
      bool signalled = this->cond.timedwait(millis);
      if (this->stopped) {
        return;
      }
      if (signalled || capped) {
        // Time didn't elapse, we were woken up (probably). Start over.
        continue;
      }
    }

    this->wakeAt.reset();
    callback();
  }
}

Timer::Timer(const std::function<void()> &callback)
    : callback(callback), cond(mutex), stopped(false) {}

Timer::~Timer() {

  // Must stop background thread before cleaning up condition variable and
  // mutex. Calling pthread_cond_destroy on a condvar that's being waited
  // on results in undefined behavior--on Fedora 25+ it hangs.
  if (this->bgthread.joinable()) {
    {
      Guard guard(&this->mutex);
      this->stopped = true;
      this->cond.signal();
    }

    this->bgthread.join();
  }
}

void Timer::set(const Timestamp &timestamp) {
  Guard guard(&this->mutex);

  // If the thread has not yet been created, created it.
  if (!this->bgthread.joinable()) {
    this->bgthread = std::thread(&Timer::bg_main, this);
  }

  this->wakeAt = timestamp;
  this->cond.signal();
}

#endif // _WIN32

#endif
