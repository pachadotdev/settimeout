## settimeout 0.1

Renamed from later2 while retaining cpp4r and the existing R/native APIs.
Refactored monotonic timestamps, indexed cancellation, registry traversal,
descriptor thread startup, and shared R/promise helpers.

Replaced later()/later_fd() with set_timeout()/set_timeout_fd() in R and C++.
Both use milliseconds and return timer IDs for clear_timeout(); the R timer
accepts additional arguments and caller-scoped R-code strings. Native API
version 1.0 requires client recompilation.

Converted all package timing interfaces and internals to milliseconds:
run_now(timeoutMillis), next_op_millis(), queue timestamps, native clock
differences, condition-variable waits, and native test helpers. The old
next_op_secs() name is removed.

* First release.
