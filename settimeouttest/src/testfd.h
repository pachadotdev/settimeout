void func(int *, void *) {}

static_assert(sizeof(struct pollfd) > 0, "pollfd must be defined by the API");

/* roxygen
@title Testing Function
@rdname testing
@export
*/
[[cpp4r::register]] int testfd() {
  settimeout::set_timeout_fd(func, nullptr, 0, nullptr, 0.0, 0);
  return 0;
}

static int timeout_calls = 0;
static int fd_timeout_calls = 0;

static void timeout_marker(void *) { ++timeout_calls; }
static void fd_timeout_marker(int *, void *) { ++fd_timeout_calls; }

[[cpp4r::register]] double nativeTimeout(double delay, int loop_id) {
  return static_cast<double>(
      settimeout::set_timeout(timeout_marker, nullptr, delay, loop_id));
}

[[cpp4r::register]] double nativeFdTimeout() {
  return static_cast<double>(
      settimeout::set_timeout_fd(fd_timeout_marker, nullptr, 0, nullptr));
}

[[cpp4r::register]] bool nativeClearTimeout(double timer_id) {
  return settimeout::clear_timeout(static_cast<uint64_t>(timer_id));
}

[[cpp4r::register]] int nativeTimeoutCalls() { return timeout_calls; }
[[cpp4r::register]] int nativeFdTimeoutCalls() { return fd_timeout_calls; }
