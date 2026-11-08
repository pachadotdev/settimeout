#ifndef _settimeout_settimeout_api_h
#define _settimeout_settimeout_api_h

// ---- Platform prerequisites ------------------------------------------------
// System and R headers required by the settimeout API.

#ifndef R_NO_REMAP
#define R_NO_REMAP
#endif

#ifndef STRICT_R_HEADERS
#define STRICT_R_HEADERS
#endif

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600 // so R <= 4.1 can find WSAPoll() on Windows
#endif
#include <winsock2.h>
#define WIN32_LEAN_AND_MEAN
// Taken from http://tolstoy.newcastle.edu.au/R/e2/devel/06/11/1242.html
// Undefine the Realloc macro, which is defined by both R and by Windows stuff
#undef Realloc
// Also need to undefine the Free macro
#undef Free
#include <windows.h>
#else // _WIN32
#include <poll.h>
#include <pthread.h>
#endif // _WIN32

#include <Rinternals.h>

#include <cstdint>
#include <cstring>
#include <limits>

// ---- Public API ------------------------------------------------------------
// The settimeout C++ interface. See the "Using settimeout from C++" vignette
// for usage.

namespace settimeout {

namespace detail {
// R_GetCCallable necessarily returns a DL_FUNC (void (*)()), which differs
// from the real callback signature. A direct cast between incompatible
// function pointer types triggers -Wcast-function-type, and CRAN's checks
// disallow suppressing that with compiler pragmas (this header is installed
// and compiled into other packages, so pragmas here would be flagged too).
// Reinterpret the pointer by copying its bytes instead: memcpy's arguments
// are ordinary object pointers to the local function-pointer variables, so
// this never casts between function pointer types and is warning-free and
// portable across the platforms R supports.
template <typename Fn> void from_dl_func(DL_FUNC in, Fn &out) {
  static_assert(sizeof(out) == sizeof(in), "function pointer size mismatch");
  std::memcpy(&out, &in, sizeof(out));
}
} // namespace detail

// This is the version of the settimeout API provided by this file. Ideally,
// this should match the version of the API provided by the settimeout DLL that
// is installed on the user's system. However, since this file is compiled into
// other packages (like httpuv and promises), it is possible that there will
// be a mismatch. Kept for reference/testing via settimeouttest's
// settimeout_h_api_version() (compared against apiVersion() on the DLL side).
#define SETTIMEOUT_H_API_VERSION_MAJOR 1
#define SETTIMEOUT_H_API_VERSION_MINOR 0
#define SETTIMEOUT_H_API_VERSION_PATCH 0
#define SETTIMEOUT_H_API_VERSION                                               \
  (SETTIMEOUT_H_API_VERSION_MAJOR * 10000 +                                    \
   SETTIMEOUT_H_API_VERSION_MINOR * 100 + SETTIMEOUT_H_API_VERSION_PATCH)
#define GLOBAL_LOOP 0

// Scheduling uses milliseconds and returns a timer ID, or zero on failure.
// The initializer below resolves R callables before any worker-thread calls.
inline uint64_t set_timeout(void (*func)(void *), void *data = nullptr,
                            double delay = 0, int loop_id = GLOBAL_LOOP) {
  typedef uint64_t (*elnfun)(void (*func)(void *), void *, double, int);
  static elnfun eln = NULL;
  if (!eln) {
    // Initialize if necessary
    if (func) {
      // We're not initialized but someone's trying to actually schedule
      // some code to be executed!
      REprintf("Warning: settimeout::execSetTimeoutNative called in "
               "uninitialized state.\n");
    }
    // R_GetCCallable necessarily returns DL_FUNC (void (*)()), which differs
    // from the real callback signature; see detail::from_dl_func() above for
    // why we avoid a direct cast (and thus a pragma) here.
    detail::from_dl_func(R_GetCCallable("settimeout", "execSetTimeoutNative"),
                         eln);
  }

  if (!func) {
    return 0;
  }
  return eln(func, data, delay, loop_id);
}

inline uint64_t
set_timeout_fd(void (*func)(int *, void *), void *data, int num_fds,
               struct pollfd *fds,
               double timeout = std::numeric_limits<double>::infinity(),
               int loop_id = GLOBAL_LOOP) {
  typedef uint64_t (*elfdnfun)(void (*)(int *, void *), void *, int,
                               struct pollfd *, double, int);
  static elfdnfun elfdn = NULL;
  if (!elfdn) {
    // Initialize if necessary
    if (func) {
      // We're not initialized but someone's trying to actually schedule
      // some code to be executed!
      REprintf(
          "Warning: settimeout::execSetTimeoutFdNative called in uninitialized "
          "state.\n");
    }
    detail::from_dl_func(R_GetCCallable("settimeout", "execSetTimeoutFdNative"),
                         elfdn);
  }

  // We didn't want to execute anything, just initialize
  if (!func) {
    return 0;
  }
  return elfdn(func, data, num_fds, fds, timeout, loop_id);
}

// Cancellation must run on R's main thread, since a timer may own an R closure.
inline bool clear_timeout(uint64_t timer_id) {
  typedef bool (*clearfun)(uint64_t);
  static clearfun clear = nullptr;
  if (!clear)
    detail::from_dl_func(R_GetCCallable("settimeout", "clearTimeoutNative"),
                         clear);
  return clear(timer_id);
}

// ---- BackgroundTask --------------------------------------------------------
// Helper class for running work on a background thread and returning results
// on the main R thread. Subclass and implement execute() and complete().

class BackgroundTask {

public:
  BackgroundTask() {}
  virtual ~BackgroundTask() {}

  // Start executing the task
  void begin() {
#ifndef _WIN32
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    pthread_t t;
    pthread_create(&t, &attr, BackgroundTask::task_main, this);
    pthread_attr_destroy(&attr);
#else
    HANDLE hThread =
        ::CreateThread(NULL, 0, BackgroundTask::task_main_win, this, 0, NULL);
    ::CloseHandle(hThread);
#endif
  }

protected:
  // The task to be executed on the background thread.
  // Neither the R runtime nor any R data structures may be
  // touched from the background thread; any values that need
  // to be passed into or out of the Execute method must be
  // included as fields on the Task subclass object.
  virtual void execute() = 0;

  // A short task that runs on the main R thread after the
  // background task has completed. It's safe to access the
  // R runtime and R data structures from here.
  virtual void complete() = 0;

private:
  static void *task_main(void *data) {
    BackgroundTask *task = reinterpret_cast<BackgroundTask *>(data);
    // TODO: Error handling
    task->execute();
    set_timeout(&BackgroundTask::result_callback, task);
    return NULL;
  }

#ifdef _WIN32
  static DWORD WINAPI task_main_win(LPVOID lpParameter) {
    task_main(lpParameter);
    return 1;
  }
#endif

  static void result_callback(void *data) {
    BackgroundTask *task = reinterpret_cast<BackgroundTask *>(data);
    // TODO: Error handling
    task->complete();
    delete task;
  }
};

} // namespace settimeout

// ---- Static initialization -------------------------------------------------
// Ensures scheduling callables are initialized on the main R thread before
// any user code can call them from a background thread.

namespace {

class TimeoutInitializer {
public:
  TimeoutInitializer() {
    settimeout::set_timeout(NULL);
    settimeout::set_timeout_fd(NULL, NULL, 0, NULL);
    settimeout::clear_timeout(0);
  }
};

static TimeoutInitializer init;

} // namespace

#endif
