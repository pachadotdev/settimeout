#ifndef SETTIMEOUT_AUTORUN_POSIX_H
#define SETTIMEOUT_AUTORUN_POSIX_H

#ifndef _WIN32

#include <R_ext/eventloop.h>
#include <cerrno>
#include <cpp4r.hpp>
#include <fcntl.h>
#include <pthread.h>
#include <unistd.h>

#include "callback_registry.h"
#include "debug.h"
#include "settimeout.h"
#include "threadutils.h"
#include "timer_posix.h"

using namespace cpp4r;

#define SETTIMEOUT_ACTIVITY 20
#define SETTIMEOUT_DUMMY_ACTIVITY 21

// Whether we have initialized the input handler.
static int autorunner_initialized = 0;

static int dummy_pipe_in = -1;
static int dummy_pipe_out = -1;

class WakeupPipe {
  Mutex mutex;
  int read_fd = -1;
  int write_fd = -1;
  bool pending = false;
  bool write_error_reported = false;

  static bool makeNonblocking(int fd) {
    int flags;
    do {
      flags = fcntl(fd, F_GETFL);
    } while (flags == -1 && errno == EINTR);
    if (flags == -1)
      return false;

    int result;
    do {
      result = fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    } while (result == -1 && errno == EINTR);
    return result != -1;
  }

  void closeDescriptors() {
    if (write_fd >= 0)
      close(write_fd);
    if (read_fd >= 0)
      close(read_fd);
    write_fd = read_fd = -1;
    pending = false;
  }

public:
  bool open() {
    int fds[2];
    if (pipe(fds) != 0)
      return false;
    if (!makeNonblocking(fds[0]) || !makeNonblocking(fds[1])) {
      close(fds[0]);
      close(fds[1]);
      return false;
    }
    Guard guard(&mutex);
    read_fd = fds[0];
    write_fd = fds[1];
    pending = false;
    write_error_reported = false;
    return true;
  }

  int reader() const { return read_fd; }

  bool notify() {
    Guard guard(&mutex);
    if (write_fd < 0 || pending)
      return true;

    ssize_t result;
    do {
      result = write(write_fd, "a", 1);
    } while (result < 0 && errno == EINTR);
    if (result == 1 || (result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))) {
      pending = true;
      write_error_reported = false;
      return true;
    }

    if (!write_error_reported) {
      err_printf("settimeout: unable to signal R's event loop (errno %d)\n",
                 result < 0 ? errno : 0);
      write_error_reported = true;
    }
    return false;
  }

  void drain() {
    Guard guard(&mutex);
    char buffer[64];
    while (true) {
      ssize_t result = read(read_fd, buffer, sizeof(buffer));
      if (result > 0)
        continue;
      if (result < 0 && errno == EINTR)
        continue;
      if (result < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        pending = false;
        return;
      }
      err_printf("settimeout: unable to drain R's event loop pipe (errno %d)\n",
                 result < 0 ? errno : 0);
      return;
    }
  }

  void shutdown() {
    Guard guard(&mutex);
    closeDescriptors();
  }

  // The mutex may have been held by a thread that does not exist in the child.
  void closeAfterFork() { closeDescriptors(); }
};

namespace {
WakeupPipe wakeup;
void notifyR();

Timer timer(notifyR);

void notifyR() {
  if (!wakeup.notify())
    timer.set(Timestamp(100));
}
} // namespace

class ResetTimerOnExit {
public:
  ResetTimerOnExit() {}
  ~ResetTimerOnExit() {
    ASSERT_MAIN_THREAD()
    // Find the next event in the registry and, if there is one, set the timer.
    Optional<Timestamp> nextEvent = getGlobalRegistry()->nextTimestamp();
    if (nextEvent.has_value()) {
      timer.set(*nextEvent);
    }
  }
};

static void async_input_handler(void *) {
  ASSERT_MAIN_THREAD()
  wakeup.drain();

  if (!at_top_level()) {
    // Retry later instead of leaving the pipe readable and spinning while
    // R is executing code or handling socket events.
    timer.set(Timestamp(1));
    return;
  }

  ResetTimerOnExit resetTimerOnExit_scope;

  // This try-catch is needed for two reasons: first, if an exception occurs in
  // any of the callbacks, destructors will still execute; and second, if an
  // exception (including R-level error) occurs in a callback and it reaches
  // the top level in an R input handler, R appears to be unable to handle it
  // properly.
  try {
    execCallbacksForTopLevel();
  } catch (cpp4r::unwind_exception &e) {
    DEBUG_LOG("async_input_handler: caught exception or interrupt", LOG_INFO);
    REprintf(
        "settimeout: exception or interrupt occurred while executing callback.\n");
  } catch (std::exception &e) {
    DEBUG_LOG("async_input_handler: caught exception", LOG_INFO);
    std::string msg = "settimeout: exception occurred while executing callback: \n";
    msg += e.what();
    msg += "\n";
    REprintf("%s", msg.c_str());
  } catch (...) {
    REprintf("settimeout: c++ exception (unknown reason) occurred while executing "
             "callback.\n");
  }
}

static InputHandler *inputHandlerHandle;
static InputHandler *dummyInputHandlerHandle;

// If the real input handler has been removed, the dummy input handler removes
// itself. The real input handler cannot remove both; otherwise a segfault
// could occur.
static void remove_dummy_handler(void *) {
  ASSERT_MAIN_THREAD()
  removeInputHandler(&R_InputHandlers, dummyInputHandlerHandle);
  if (dummy_pipe_in >= 0) {
    close(dummy_pipe_in);
    dummy_pipe_in = -1;
  }
  if (dummy_pipe_out >= 0) {
    close(dummy_pipe_out);
    dummy_pipe_out = -1;
  }
}

// Callback to run in child process after forking.
void child_proc_after_fork() {
  ASSERT_MAIN_THREAD()
  if (autorunner_initialized) {
    removeInputHandler(&R_InputHandlers, inputHandlerHandle);

    wakeup.closeAfterFork();

    removeInputHandler(&R_InputHandlers, dummyInputHandlerHandle);
    if (dummy_pipe_in >= 0) {
      close(dummy_pipe_in);
      dummy_pipe_in = -1;
    }
    if (dummy_pipe_out >= 0) {
      close(dummy_pipe_out);
      dummy_pipe_out = -1;
    }

    autorunner_initialized = 0;
  }
}

void ensureAutorunnerInitialized() {
  if (!autorunner_initialized) {
    if (!wakeup.open()) {
      cpp4r::stop("Failed to create pipe");
      return;
    }

    inputHandlerHandle = addInputHandler(R_InputHandlers, wakeup.reader(),
                                         async_input_handler, SETTIMEOUT_ACTIVITY);

    // If the R process is forked, make sure that the child process doesn't mess
    // with the pipes. This also means that functions scheduled in the child
    // process with `set_timeout()` will only work if `run_now()` is called. In this
    // situation, there's also the danger that a function will be scheduled by
    // the parent process and then will be executed in the child process (in
    // addition to in the parent process).
    pthread_atfork(NULL, NULL, child_proc_after_fork);

    // Need to add a dummy input handler to avoid segfault when the "real"
    // input handler removes the subsequent input handler in the linked list.
    int dummy_pipes[2];
    if (pipe(dummy_pipes)) {
      removeInputHandler(&R_InputHandlers, inputHandlerHandle);
      wakeup.shutdown();
      cpp4r::stop("Failed to create pipe");
      return;
    }
    dummy_pipe_out = dummy_pipes[0];
    dummy_pipe_in = dummy_pipes[1];
    dummyInputHandlerHandle =
        addInputHandler(R_InputHandlers, dummy_pipe_out, remove_dummy_handler,
                        SETTIMEOUT_DUMMY_ACTIVITY);

    autorunner_initialized = 1;
  }
}

void deInitialize() {
  ASSERT_MAIN_THREAD()
  if (autorunner_initialized) {
    removeInputHandler(&R_InputHandlers, inputHandlerHandle);
    wakeup.shutdown();
    autorunner_initialized = 0;

    // Trigger remove_dummy_handler()
    // Store `ret` because otherwise it raises a significant warning.
    ssize_t ret = write(dummy_pipe_in, "a", 1);
    (void)ret; // squelch compiler warning
  }
}

uint64_t doExecSetTimeout(std::shared_ptr<CallbackRegistry> callbackRegistry,
                     SEXP callback, double delayMillis, bool resetTimer) {
  ASSERT_MAIN_THREAD()
  uint64_t callback_id = callbackRegistry->add(callback, delayMillis);

  // The timer needs to be reset only if we're using the global loop, because
  // this usage of the timer is relevant only when the event loop is driven by
  // R's input handler (at the idle console), and only the global loop is by
  // that.
  if (resetTimer)
    timer.set(*(callbackRegistry->nextTimestamp()));

  return callback_id;
}

uint64_t doExecSetTimeout(std::shared_ptr<CallbackRegistry> callbackRegistry,
                     void (*callback)(void *), void *data, double delayMillis,
                     bool resetTimer) {
  uint64_t callback_id = callbackRegistry->add(callback, data, delayMillis);

  if (resetTimer)
    timer.set(*(callbackRegistry->nextTimestamp()));

  return callback_id;
}

#endif // ifndef _WIN32

#endif
