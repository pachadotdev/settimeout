#ifndef _THREADUTILS_H_
#define _THREADUTILS_H_

#include <chrono>
#include <condition_variable>
#include <mutex>

class Mutex {
  std::recursive_mutex mutex;

public:
  void lock() { mutex.lock(); }
  bool tryLock() { return mutex.try_lock(); }
  void unlock() { mutex.unlock(); }
};

class Guard {
  std::lock_guard<Mutex> guard;

public:
  Guard(Mutex *mutex) : guard(*mutex) {}
};

class ConditionVariable {
  Mutex &mutex;
  std::condition_variable_any cond;

public:
  ConditionVariable(Mutex &mutex) : mutex(mutex) {}

  void signal() { cond.notify_one(); }
  void broadcast() { cond.notify_all(); }

  // The caller's Guard owns the mutex; wait temporarily releases it.
  void wait() { cond.wait(mutex); }

  bool timedwait(double timeoutMillis) {
    return cond.wait_for(mutex, std::chrono::duration<double, std::milli>(
                                    timeoutMillis)) != std::cv_status::timeout;
  }
};

#endif // _THREADUTILS_H_
