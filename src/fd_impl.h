#ifndef SETTIMEOUT_FD_IMPL_H
#define SETTIMEOUT_FD_IMPL_H

#include "fd.h"
#include "callback_registry_table.h"
#include "settimeout.h"
#include <atomic>
#include <cpp4r.hpp>
#include <cstdlib>
#include <memory>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <vector>

class ThreadArgs {
public:
  ThreadArgs(int num_fds, struct pollfd *fds, double timeout, int loop,
             CallbackRegistryTable &table)
      : timeout(createTimestamp(timeout)),
        active(std::make_shared<std::atomic<bool>>(true)),
        results(std::vector<int>(num_fds)), loop(loop),
        registry(table.getRegistry(loop)), table(table) {

    if (registry == nullptr)
      throw std::runtime_error("CallbackRegistry does not exist.");

    if (num_fds > 0)
      this->fds.assign(fds, fds + num_fds);
    timer_id = table.registerFdTimer(loop, active);
    registry->fd_waits_incr();
  }

  ThreadArgs(SEXP func, int num_fds, struct pollfd *fds, double timeout,
             int loop, CallbackRegistryTable &table)
      : ThreadArgs(num_fds, fds, timeout, loop, table) {
    callback = cpp4r::sexp(func);
  }

  ThreadArgs(void (*func)(int *, void *), void *data, int num_fds,
             struct pollfd *fds, double timeout, int loop,
             CallbackRegistryTable &table)
      : ThreadArgs(num_fds, fds, timeout, loop, table) {
    callback_native = std::bind(func, std::placeholders::_1, data);
  }

  ~ThreadArgs() {
    table.removeFdTimer(timer_id);
    registry->fd_waits_decr();
  }

  uint64_t timer_id = 0;
  Timestamp timeout;
  std::shared_ptr<std::atomic<bool>> active;
  cpp4r::sexp callback;
  std::function<void(int *)> callback_native = nullptr;
  std::vector<struct pollfd> fds;
  std::vector<int> results;
  const int loop;

private:
  std::shared_ptr<CallbackRegistry> registry;
  CallbackRegistryTable &table;

  static Timestamp createTimestamp(double timeout) {
    if (timeout > 3e13) {
      timeout =
          3e13; // "1000 years ought to be enough for anybody" --Bill Gates
    } else if (timeout < 0) {
      timeout =
          1000; // A negative timeout selects the 1000ms default.
    }
    return Timestamp(timeout);
  }
};

static void set_timeout_callback(void *arg) {

  ASSERT_MAIN_THREAD()

  std::unique_ptr<ThreadArgs> args(static_cast<ThreadArgs *>(arg));
  bool still_active = true;
  // atomic compare_exchange_strong:
  // if args->active is true, it is changed to false (so future requests to
  // clear_timeout return false) if args->active is false (cancelled), still_active
  // is changed to false
  args->active->compare_exchange_strong(still_active, false);
  if (!still_active)
    return;
  if (static_cast<SEXP>(args->callback) != R_NilValue) {
    cpp4r::sexp results_sexp(
        cpp4r::safe[Rf_allocVector](LGLSXP, args->results.size()));
    for (size_t i = 0; i < args->results.size(); i++) {
      SET_LOGICAL_ELT(static_cast<SEXP>(results_sexp), i, args->results[i]);
    }
    cpp4r::function(static_cast<SEXP>(args->callback))(results_sexp);
  } else {
    args->callback_native(args->results.data());
  }
}

// CONSIDER: if necessary to add method for HANDLES on Windows. Would be
// different code to SOCKETs.
// TODO: implement re-usable background thread.
static void wait_thread(void *arg) {

  std::unique_ptr<ThreadArgs> args(static_cast<ThreadArgs *>(arg));

  int ready;
  double waitFor = std::fmax(args->timeout.diff_millis(Timestamp()), 0);
  do {
    // Never wait for longer than 1024ms so we can check for cancellation.
    waitFor = std::fmin(waitFor, 1024);
    ready = SETTIMEOUT_POLL_FUNC(args->fds.data(),
                             static_cast<SETTIMEOUT_NFDS_T>(args->fds.size()),
                             static_cast<int>(waitFor));
    if (!args->active->load())
      return;
    if (ready)
      break;
  } while ((waitFor = args->timeout.diff_millis(Timestamp())) > 0);

  if (ready > 0) {
    for (std::size_t i = 0; i < args->fds.size(); i++) {
      (args->results)[i] = (args->fds)[i].revents == 0 ? 0
                           : (args->fds)[i].revents & (POLLIN | POLLOUT)
                               ? 1
                               : NA_INTEGER;
    }
  } else if (ready < 0) {
    std::fill(args->results.begin(), args->results.end(), NA_INTEGER);
  }

  int loop_id = args->loop;
  callbackRegistryTable.scheduleCallback(
      set_timeout_callback, static_cast<void *>(args.release()), 0, loop_id);

}

static bool start_wait_thread(std::unique_ptr<ThreadArgs> &args) {
  try {
    std::thread thread(wait_thread, args.get());
    args.release();
    try {
      thread.detach();
    } catch (const std::system_error &) {
      thread.join();
    }
    return true;
  } catch (const std::system_error &) {
    return false;
  }
}

static double execSetTimeoutFdImpl(SEXP callback, int num_fds, struct pollfd *fds,
                              double timeout, int loop_id) {

  std::unique_ptr<ThreadArgs> args(new ThreadArgs(
      callback, num_fds, fds, timeout, loop_id, callbackRegistryTable));
  uint64_t timer_id = args->timer_id;
  if (!start_wait_thread(args))
    cpp4r::stop("Thread creation failed");
  return static_cast<double>(timer_id);
}

// native version
static uint64_t execSetTimeoutFdNativeImpl(void (*func)(int *, void *), void *data,
                               int num_fds, struct pollfd *fds, double timeout,
                               int loop_id) {

  std::unique_ptr<ThreadArgs> args(new ThreadArgs(
      func, data, num_fds, fds, timeout, loop_id, callbackRegistryTable));
  uint64_t timer_id = args->timer_id;
  return start_wait_thread(args) ? timer_id : 0;
}

[[cpp4r::register]] double execSetTimeoutFd(SEXP callback, cpp4r::integers readfds,
                                      cpp4r::integers writefds,
                                      cpp4r::integers exceptfds,
                                      SEXP timeoutMillis,
                                      cpp4r::integers loop_id) {

  const int rfds = static_cast<int>(readfds.size());
  const int wfds = static_cast<int>(writefds.size());
  const int efds = static_cast<int>(exceptfds.size());
  const int num_fds = rfds + wfds + efds;
  const double timeout = num_fds ? Rf_asReal(timeoutMillis) : 0;
  const int loop = loop_id[0];

  std::vector<struct pollfd> pollfds;
  pollfds.reserve(num_fds);
  auto append = [&pollfds](cpp4r::integers descriptors, short events) {
    for (int fd : descriptors) {
      struct pollfd pfd{};
      pfd.fd = fd;
      pfd.events = events;
      pollfds.push_back(pfd);
    }
  };
  append(readfds, POLLIN);
  append(writefds, POLLOUT);
  append(exceptfds, 0);

  return execSetTimeoutFdImpl(callback, num_fds, pollfds.data(), timeout, loop);
}

extern "C" uint64_t execSetTimeoutFdNative(void (*func)(int *, void *), void *data,
                                 int num_fds, struct pollfd *fds,
                                 double timeoutMillis, int loop_id) {
  if (!func || num_fds < 0 || (num_fds && !fds) || std::isnan(timeoutMillis))
    return 0;
  ensureInitialized();
  return execSetTimeoutFdNativeImpl(
      func, data, num_fds, fds, num_fds ? timeoutMillis : 0, loop_id);
}

#endif
