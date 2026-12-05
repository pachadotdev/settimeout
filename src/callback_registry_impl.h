#ifndef SETTIMEOUT_CALLBACK_REGISTRY_IMPL_H
#define SETTIMEOUT_CALLBACK_REGISTRY_IMPL_H

#include <atomic>
#include <functional>
#include <memory>
#include <utility>
#include <stdexcept>
#include <vector>

#include "callback_registry.h"
#include "debug.h"
#include "timeconv.h"

static std::atomic<uint64_t> nextCallbackId(1);

uint64_t Callback::allocateId() {
  auto id = nextCallbackId.load(std::memory_order_relaxed);
  do {
    if (id > 9007199254740991ULL)
      throw std::overflow_error("Timer identifiers exhausted");
  } while (!nextCallbackId.compare_exchange_weak(
      id, id + 1, std::memory_order_relaxed));
  return id;
}

Callback::Callback(Timestamp when) : when(when), callbackId(allocateId()) {}

// ============================================================================
// StdFunctionCallback
// ============================================================================

StdFunctionCallback::StdFunctionCallback(Timestamp when,
                                         std::function<void(void)> func)
    : Callback(when), func(std::move(func)) {}

cpp4r::sexp StdFunctionCallback::rRepresentation() const {
  ASSERT_MAIN_THREAD()
  return cpp4r::writable::list(
      {cpp4r::named_arg("id") = (double)callbackId,
       cpp4r::named_arg("when") = when.diff_millis(Timestamp()),
       cpp4r::named_arg("callback") = "C/C++ function"});
}

// ============================================================================
// cpp4rFunctionCallback
// ============================================================================

cpp4rFunctionCallback::cpp4rFunctionCallback(Timestamp when, SEXP func)
    : Callback(when), func(func) {
  ASSERT_MAIN_THREAD()
}

cpp4r::sexp cpp4rFunctionCallback::rRepresentation() const {
  ASSERT_MAIN_THREAD()
  return cpp4r::writable::list(
      {cpp4r::named_arg("id") = (double)callbackId,
       cpp4r::named_arg("when") = when.diff_millis(Timestamp()),
       cpp4r::named_arg("callback") = static_cast<SEXP>(func)});
}

// ============================================================================
// CallbackRegistry
// ============================================================================

[[cpp4r::register]] bool testMilliseconds() {
  struct TimeValue {
    time_t tv_sec;
    long tv_nsec;
  };
  TimeValue origin = {10, 999500000};
  TimeValue forward = addMilliseconds(origin, 1.25);
  TimeValue backward = addMilliseconds(origin, -1000.25);
  TimeValue fractional = addMilliseconds(origin, 0.125);
  return forward.tv_sec == 11 && forward.tv_nsec == 750000 &&
         backward.tv_sec == 9 && backward.tv_nsec == 999250000 &&
         fractional.tv_sec == 10 && fractional.tv_nsec == 999625000;
}

[[cpp4r::register]] void testCallbackOrdering() {
  std::vector<StdFunctionCallback> callbacks;
  Timestamp ts;
  std::function<void(void)> func;
  for (size_t i = 0; i < 100; i++) {
    callbacks.push_back(StdFunctionCallback(ts, func));
  }
  for (size_t i = 1; i < 100; i++) {
    if (callbacks[i] < callbacks[i - 1]) {
      cpp4r::stop("Callback ordering is broken [1]");
    }
    if (!(callbacks[i] > callbacks[i - 1])) {
      cpp4r::stop("Callback ordering is broken [2]");
    }
    if (callbacks[i - 1] > callbacks[i]) {
      cpp4r::stop("Callback ordering is broken [3]");
    }
    if (!(callbacks[i - 1] < callbacks[i])) {
      cpp4r::stop("Callback ordering is broken [4]");
    }
  }
  for (size_t i = 100; i > 1; i--) {
    if (callbacks[i - 1] < callbacks[i - 2]) {
      cpp4r::stop("Callback ordering is broken [2]");
    }
  }
}

CallbackRegistry::CallbackRegistry(int id, Mutex *mutex,
                                   ConditionVariable *condvar)
    : id(id), mutex(mutex), condvar(condvar) {
  ASSERT_MAIN_THREAD()
}

CallbackRegistry::~CallbackRegistry() {
  ASSERT_MAIN_THREAD()
}

int CallbackRegistry::getId() const { return id; }

uint64_t CallbackRegistry::add(SEXP func, double millis) {
  // R functions should only be accessed from the main thread.
  ASSERT_MAIN_THREAD()
  return enqueue(std::make_shared<cpp4rFunctionCallback>(Timestamp(millis), func));
}

uint64_t CallbackRegistry::add(void (*func)(void *), void *data, double millis) {
  return enqueue(std::make_shared<StdFunctionCallback>(
      Timestamp(millis), std::bind(func, data)));
}

uint64_t CallbackRegistry::enqueue(Callback_sp callback) {
  Guard guard(mutex);
  auto inserted = queue.insert(callback);
  try {
    callbacksById.emplace(callback->getCallbackId(), inserted.first);
  } catch (...) {
    queue.erase(inserted.first);
    throw;
  }
  condvar->signal();
  return callback->getCallbackId();
}

bool CallbackRegistry::cancel(uint64_t id) {
  Guard guard(mutex);

  auto it = callbacksById.find(id);
  if (it == callbacksById.end())
    return false;
  queue.erase(it->second);
  callbacksById.erase(it);
  return true;
}

// The smallest timestamp present in the registry, if any.
// Use this to determine the next time we need to pump events.
Optional<Timestamp> CallbackRegistry::nextTimestamp(bool recursive) const {
  Guard guard(mutex);
  return nextTimestampLocked(recursive);
}

Optional<Timestamp> CallbackRegistry::nextTimestampLocked(bool recursive) const {
  Optional<Timestamp> minTimestamp;

  if (!this->queue.empty()) {
    minTimestamp = Optional<Timestamp>((*queue.begin())->when);
  }

  // Now check children
  if (recursive) {
    for (const auto &child : children) {
      auto childNextTimestamp = child->nextTimestampLocked(true);
      if (childNextTimestamp.has_value() &&
          (!minTimestamp.has_value() || *childNextTimestamp < *minTimestamp)) {
        minTimestamp = childNextTimestamp;
      }
    }
  }

  return minTimestamp;
}

bool CallbackRegistry::empty() const {
  if (fd_waits.load() > 0) {
    return false;
  }
  Guard guard(mutex);
  return this->queue.empty();
}

// Returns true if the smallest timestamp exists and is not in the future.
bool CallbackRegistry::due(const Timestamp &time, bool recursive) const {
  ASSERT_MAIN_THREAD()
  Guard guard(mutex);
  return dueLocked(time, recursive);
}

bool CallbackRegistry::dueLocked(const Timestamp &time, bool recursive) const {
  if (!queue.empty() && !((*queue.begin())->when > time)) {
    return true;
  }

  // Now check children
  if (recursive) {
    for (const auto &child : children) {
      if (child->dueLocked(time, true)) {
        return true;
      }
    }
  }

  return false;
}

Callback_sp CallbackRegistry::pop(const Timestamp &time) {
  ASSERT_MAIN_THREAD()
  Guard guard(mutex);
  Callback_sp result;
  if (dueLocked(time, false)) {
    cbSet::iterator it = queue.begin();
    result = *it;
    callbacksById.erase(result->getCallbackId());
    this->queue.erase(it);
  }
  return result;
}

bool CallbackRegistry::wait(double timeoutMillis, bool recursive) const {
  ASSERT_MAIN_THREAD()
  if (timeoutMillis == R_PosInf || timeoutMillis < 0) {
    // "1000 years ought to be enough for anybody" --Bill Gates
    timeoutMillis = 3e13;
  }

  Timestamp expireTime(timeoutMillis);

  Guard guard(mutex);
  while (true) {
    Timestamp end = expireTime;
    Optional<Timestamp> next = nextTimestampLocked(recursive);
    if (next.has_value() && *next < expireTime) {
      end = *next;
    }
    double waitFor = end.diff_millis(Timestamp());
    if (waitFor <= 0)
      break;
    // Don't wait for more than 2000ms at a time, in order to keep us
    // at least somewhat responsive to user interrupts
    if (waitFor > 2000) {
      waitFor = 2000;
    }
    condvar->timedwait(waitFor);
    R_CheckUserInterrupt();
  }

  return dueLocked(Timestamp(), recursive);
}

cpp4r::sexp CallbackRegistry::list() const {
  ASSERT_MAIN_THREAD()
  Guard guard(mutex);

  cpp4r::sexp results(cpp4r::safe[Rf_allocVector](VECSXP, queue.size()));
  size_t i = 0;
  for (const auto &callback : queue) {
    cpp4r::sexp item = callback->rRepresentation();
    SET_VECTOR_ELT(static_cast<SEXP>(results), i++, static_cast<SEXP>(item));
  }

  return results;
}

void CallbackRegistry::fd_waits_incr() { ++fd_waits; }

void CallbackRegistry::fd_waits_decr() { --fd_waits; }

#endif
