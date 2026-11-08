# nocov start
# tested implicitly

.onLoad <- function(libname, pkgname) {
  ensureInitialized()
  .globals$next_id <- 0L
  # Store a ref to the global loop so it doesn't get GC'd.
  .globals$global_loop <- create_loop(parent = NULL)
}

# nocov end

.globals <- new.env(parent = emptyenv())
# A registry of weak refs to loop handle objects. Given an ID number, we can
# get the corresponding loop handle. We use weak refs because we don't want
# this registry to keep the loop objects alive.
.loops <- new.env(parent = emptyenv())

.loop_id <- function(loop) {
  if (!inherits(loop, "event_loop") || !is.integer(loop$id) ||
      length(loop$id) != 1L || is.na(loop$id) || loop$id < 0L) {
    stop("`loop` must be an event_loop object.")
  }
  loop$id
}

.milliseconds <- function(value, name, finite = FALSE) {
  if (!is.numeric(value) || length(value) != 1L || is.na(value) ||
      (finite && !is.finite(value))) {
    stop("`", name, "` must be a single ",
         if (finite) "finite" else "non-missing", " number.")
  }
  value
}

.forget_loop <- function(loop, removed) {
  if (removed) {
    rm(list = as.character(loop$id), envir = .loops)
  }
  invisible(removed)
}

#' @title Private event loops
#'
#' @description Normally, later uses a global event loop for scheduling and
#' running functions. However, in some cases, it is useful to create a
#' \emph{private} event loop to schedule and execute tasks without disturbing
#' the global event loop. For example, you might have asynchronous code that
#' queries a remote data source, but want to wait for a full back-and-forth
#' communication to complete before continuing in your code -- from the caller's
#' perspective, it should behave like synchronous code, and not do anything with
#' the global event loop (which could run code unrelated to your operation). To
#' do this, you would run your asynchronous code using a private event loop.
#'
#' \code{create_loop} creates and returns a handle to a private event loop,
#' which is useful when for scheduling tasks when you do not want to interfere
#' with the global event loop.
#'
#' \code{destroy_loop} destroys a private event loop.
#'
#' \code{exists_loop} reports whether an event loop exists -- that is, that it
#' has not been destroyed.
#'
#' \code{current_loop} returns the currently-active event loop. Any calls to
#' \code{\link{set_timeout}()} or \code{\link{run_now}()} will use the current loop by
#' default.
#'
#' \code{with_loop} evaluates an expression with a given event loop as the
#' currently-active loop.
#'
#' \code{with_temp_loop} creates an event loop, makes it the current loop, then
#' evaluates the given expression. Afterwards, the new event loop is destroyed.
#'
#' \code{global_loop} returns a handle to the global event loop.
#'
#' @param loop A handle to an event loop.
#' @param expr An expression to evaluate.
#' @param parent The parent event loop for the one being created. Whenever the
#'   parent loop runs, this loop will also automatically run, without having to
#'   manually call \code{\link{run_now}()} on this loop. If \code{NULL}, then
#'   this loop will not have a parent event loop that automatically runs it; the
#'   only way to run this loop will be by calling \code{\link{run_now}()} on this
#'   loop.
#' 
#' @rdname create_loop
#' 
#' @return An object of class `event_loop`.
#'
#' @export
create_loop <- function(parent = current_loop()) {
  if (!is.null(parent) && !inherits(parent, "event_loop")) {
    stop("`parent` must be NULL or an event_loop object.")
  }
  parent_id <- if (is.null(parent)) -1L else .loop_id(parent)
  id <- .globals$next_id
  if (id == .Machine$integer.max) {
    stop("Event loop identifiers exhausted.")
  }
  createCallbackRegistry(id, parent_id)
  .globals$next_id <- id + 1L

  # Create the handle for the loop
  loop <- new.env(parent = emptyenv())
  class(loop) <- "event_loop"
  loop$id <- id
  lockBinding("id", loop)

  # Add a weak reference to the loop object in our registry.
  .loops[[as.character(id)]] <- new_weakref(loop)

  if (id != 0L) {
    # Inform the C++ layer that there are no more R references when the handle
    # is GC'd (unless it's the global loop.) The global loop handle never gets
    # GC'd under normal circumstances because .globals$global_loop refers to it.
    # However, if the package is unloaded it can get GC'd, and we don't want the
    # destroy_loop() finalizer to give an error message about not being able to
    # destroy the global loop.
    reg.finalizer(loop, notify_r_ref_deleted, onexit = TRUE)
  }

  loop
}

notify_r_ref_deleted <- function(loop) {
  .forget_loop(loop, notifyRRefDeleted(loop$id))
}

#' @rdname create_loop
#' @export
destroy_loop <- function(loop) {
  .forget_loop(loop, deleteCallbackRegistry(.loop_id(loop)))
}

#' @rdname create_loop
#' @export
exists_loop <- function(loop) {
  existsCallbackRegistry(.loop_id(loop))
}

#' @rdname create_loop
#' @export
current_loop <- function() {
  id <- getCurrentRegistryId()
  loop_weakref <- .loops[[as.character(id)]]

  loop <- wref_key(loop_weakref)
  if (is.null(loop)) {
    stop("Current loop with id ", id, " not found.")
  }

  loop
}

#' @rdname create_loop
#' @export
with_temp_loop <- function(expr) {
  loop <- create_loop(parent = NULL)
  on.exit(destroy_loop(loop))

  with_loop(loop, expr)
}

#' @rdname create_loop
#' @export
with_loop <- function(loop, expr) {
  if (!exists_loop(loop)) {
    stop("loop has been destroyed!")
  }
  old_loop <- current_loop()
  if (!identical(loop, old_loop)) {
    on.exit(setCurrentRegistryId(.loop_id(old_loop)))
    setCurrentRegistryId(.loop_id(loop))
  }

  force(expr)
}

#' @rdname create_loop
#' @export
global_loop <- function() {
  .globals$global_loop
}

#' @title Format an event loop
#' @param x An event loop object.
#' @param ... Further arguments passed to or from other methods (currently
#'   unused).
#' @return A character string.
#' @keywords internal
#' @exportS3Method
format.event_loop <- function(x, ...) {
  str <- paste0("<event loop> ID: ", x$id)
  if (!exists_loop(x)) {
    str <- paste(str, "(destroyed)")
  }
  str
}

#' @title Print an event loop
#' @param x An event loop object.
#' @param ... Further arguments passed to or from other methods (currently
#'   unused).
#' @return `NULL`, invisibly. Called for its side effect of printing.
#' @keywords internal
#' @exportS3Method
print.event_loop <- function(x, ...) {
  cat(format(x, ...))
}


#' @title Schedule a timeout in milliseconds
#'
#' @description Schedule an R function or formula to run after a specified
#' period of time. Similar to JavaScript's `setTimeout` function. Like
#' JavaScript, R is single-threaded so there's no guarantee that the operation
#' will run exactly at the requested time, only that at least that much time
#' will elapse.
#'
#' The mechanism used by this package is inspired by Simon Urbanek's
#' [background](https://github.com/s-u/background) package and similar code in
#' Rhttpd.
#'
#' To avoid bugs due to reentrancy, by default, scheduled operations only run
#' when there is no other R code present on the execution stack; i.e., when R is
#' sitting at the top-level prompt. You can force past-due operations to run at
#' a time of your choosing by calling [run_now()].
#'
#' Error handling is not particularly well-defined and may change in the future.
#' options(error=browser) should work and errors in `func` should generally not
#' crash the R process, but not much else can be said about it at this point.
#' If you must have specific behavior occur in the face of errors, put error
#' handling logic inside of `func`.
#'
#' @param func A function, one-sided formula, or a single R-code string.
#'   Strings are evaluated in the caller's environment when the timer runs.
#' @param delay A single finite delay in milliseconds. Negative values are treated
#'   as zero. There is no
#'   guarantee that the function will be executed at the desired time, but it
#'   should not execute earlier.
#' @param loop A handle to an event loop. Defaults to the currently-active loop.
#'
#' @param ... Arguments to pass to the function or formula, captured when scheduling.
#'   Extra arguments are ignored for R-code strings.
#' @return A numeric timer ID that can be passed to [clear_timeout()].
#'
#' @examples
#' # Example of formula style
#' set_timeout(~ cat("Hello from the past\n"), 3000)
#'
#' # Example of function style
#' set_timeout(function() {
#'   print(summary(cars))
#' }, 2000)
#'
#' @export
set_timeout <- function(func, delay = 0, ..., loop = current_loop()) {
  args <- list(...)
  env <- parent.frame()
  callback <- .timeout_callback(func, args, env)
  execSetTimeout(callback, .milliseconds(delay, "delay", finite = TRUE), .loop_id(loop))
}

.timeout_callback <- function(func, args, env) {
  if (is.character(func)) {
    if (length(func) != 1L || is.na(func))
      stop("`func` must be a single non-missing R-code string.")
    expr <- parse(text = func, keep.source = FALSE)
    force(env)
    return(function() eval(expr, envir = env))
  }
  func <- as_function(func)
  if (!length(args)) return(func)
  force(func)
  force(args)
  function() do.call(func, args, quote = TRUE)
}

# Converts a one-sided formula (e.g. `~ .x + 1`) into a function, using `.`
# and `.x` as the pronoun for the first argument. Plain functions are
# returned unchanged. This is a small base-R stand-in for
# `rlang::as_function()`, used so that `later`/`set_timeout_fd` don't need to
# depend on `rlang`.
as_function <- function(x) {
  if (is.function(x)) {
    return(x)
  }
  if (inherits(x, "formula")) {
    if (length(x) != 2L) {
      stop("`func` must be a function or a one-sided formula, e.g. `~ .x + 1`.")
    }
    rhs <- x[[2L]]
    env <- attr(x, ".Environment")
    f <- function(...) {
      dots <- list(...)
      value <- if (length(dots)) dots[[1L]] else NULL
      eval(rhs, envir = list(. = value, .x = value), enclos = env)
    }
    return(f)
  }
  stop("`func` must be a function or a formula.")
}

#' @title Cancel a pending timer
#' @param timer_id A numeric ID returned by [set_timeout()] or [set_timeout_fd()].
#' @return An invisible logical: `TRUE` if pending work was cancelled, otherwise
#'   `FALSE`. Unknown, invalid, completed, and previously cancelled IDs are no-ops.
#' @export
clear_timeout <- function(timer_id) {
  if (!is.numeric(timer_id) || is.complex(timer_id) || length(timer_id) != 1L ||
      is.na(timer_id)) return(invisible(FALSE))
  invisible(clearTimeout(timer_id))
}

#' @title Executes a function when a file descriptor is ready
#'
#' @description Schedule an R function or formula to run after an indeterminate
#' amount of time when file descriptors are ready for reading or writing,
#' subject to an optional timeout.
#'
#' On the occasion the system-level `poll` (on Windows `WSAPoll`) returns an
#' error, the callback will be made on a vector of all `NA`s. This is
#' indistinguishable from a case where the `poll` succeeds but there are error
#' conditions pending against each file descriptor. If no file descriptors are
#' supplied, the callback is scheduled for immediate execution and made on the
#' empty logical vector `logical(0)`.
#'
#' @param func A function that takes a single argument, a logical vector that
#'   indicates which file descriptors are ready (a concatenation of `readfds`,
#'   `writefds` and `exceptfds`). This may be all `FALSE` if the
#'   `timeout` argument is non-`Inf`. File descriptors with error conditions
#'   pending are represented as `NA`, as are invalid file descriptors such as
#'   those already closed.
#' @param readfds Integer vector of file descriptors, or Windows SOCKETs, to
#'   monitor for being ready to read.
#' @param writefds Integer vector of file descriptors, or Windows SOCKETs, to
#'   monitor being ready to write.
#' @param exceptfds Integer vector of file descriptors, or Windows SOCKETs, to
#'   monitor for error conditions pending.
#' @param timeout Number of milliseconds to wait before giving up, and calling `func`
#'   with all `FALSE`. The default `Inf` implies waiting indefinitely.
#'   Specifying `0` will check once without blocking, and supplying a negative
#'   value defaults to a timeout of 1000ms.
#' @param loop A handle to an event loop. Defaults to the currently-active loop.
#'
#' @inherit set_timeout return note
#'
#' @examples
#' \dontrun{
#' # Unix-only example
#' 
#' # Use the base R 'parallel' package to fork child processes and obtain
#' # real, pollable file descriptors. A child's `fd` becomes ready for
#' # reading once the child finishes running.
#'
#' # 1. timeout: prints FALSE, FALSE
#' job1 <- parallel::mcparallel({
#'   Sys.sleep(1)
#'   TRUE
#' })
#' job2 <- parallel::mcparallel({
#'   Sys.sleep(1)
#'   TRUE
#' })
#' fd1 <- job1$fd[1]
#' fd2 <- job2$fd[1]
#' set_timeout_fd(print, c(fd1, fd2), timeout = 100)
#' Sys.sleep(0.2)
#' run_now()
#'
#' # 2. fd1 ready: prints TRUE, FALSE
#' job1 <- parallel::mcparallel(TRUE)
#' fd1 <- job1$fd[1]
#' Sys.sleep(0.1)
#' set_timeout_fd(print, c(fd1, fd2), timeout = 1000)
#' Sys.sleep(0.1)
#' run_now()
#'
#' # 3. both ready: prints TRUE, TRUE
#' job2 <- parallel::mcparallel(TRUE)
#' fd2 <- job2$fd[1]
#' Sys.sleep(0.1)
#' set_timeout_fd(print, c(fd1, fd2), timeout = 1000)
#' Sys.sleep(0.1)
#' run_now()
#'
#' # 4. fd2 ready: prints FALSE, TRUE
#' parallel::mccollect(job1)
#' job1 <- parallel::mcparallel({
#'   Sys.sleep(1)
#'   TRUE
#' })
#' fd1 <- job1$fd[1]
#' set_timeout_fd(print, c(fd1, fd2), timeout = 1000)
#' Sys.sleep(0.1)
#' run_now()
#'
#' # 5. fds invalid: prints NA, NA
#' parallel::mccollect(job1)
#' parallel::mccollect(job2)
#' set_timeout_fd(print, c(fd1, fd2), timeout = 0)
#' Sys.sleep(0.1)
#' run_now()
#' }
#'
#' @return A numeric timer ID that can be passed to [clear_timeout()].
#'
#' @export
set_timeout_fd <- function(
  func,
  readfds = integer(),
  writefds = integer(),
  exceptfds = integer(),
  timeout = Inf,
  loop = current_loop()
) {
  execSetTimeoutFd(as_function(func), readfds, writefds, exceptfds,
                   .milliseconds(timeout, "timeout"), .loop_id(loop))
}

#' @title Execute scheduled operations
#'
#' @description Normally, operations scheduled with [set_timeout()] will not execute
#' unless/until no other R code is on the stack (i.e. at the top-level). If you
#' need to run blocking R code for a long time and want to allow scheduled
#' operations to run at well-defined points of your own operation, you can call
#' `run_now()` at those points and any operations that are due to run will do
#' so.
#'
#' If one of the callbacks throws an error, the error will _not_ be caught, and
#' subsequent callbacks will not be executed (until `run_now()` is called again,
#' or control returns to the R prompt). You must use your own
#' [tryCatch][base::conditions] if you want to handle errors.
#'
#' @param timeoutMillis Wait (block) for up to this number of milliseconds waiting for
#'   an operation to be ready to run. If `0`, then return immediately if there
#'   are no operations that are ready to run. If `Inf` or negative, then wait as
#'   long as it takes (if none are scheduled, then this will block forever).
#' @param all If `FALSE`, `run_now()` will execute at most one scheduled
#'   operation (instead of all eligible operations). This can be useful in cases
#'   where you want to interleave scheduled operations with your own logic.
#' @param loop A handle to an event loop. Defaults to the currently-active loop.
#'
#' @return A logical indicating whether any callbacks were actually run.
#'
#' @export
run_now <- function(timeoutMillis = 0L, all = TRUE, loop = current_loop()) {
  if (!is.logical(all) || length(all) != 1L || is.na(all)) {
    stop("`all` must be TRUE or FALSE.")
  }
  invisible(execCallbacks(.milliseconds(timeoutMillis, "timeoutMillis"), all,
                           .loop_id(loop)))
}

#' @title Check if later loop is empty
#' @description Returns true if there are currently no callbacks that are scheduled to
#' execute in the present or future.
#' @inheritParams create_loop
#' @keywords internal
#' @return A logical value.
#' @export
loop_empty <- function(loop = current_loop()) {
  idle(.loop_id(loop))
}

#' @title Relative time to next scheduled operation
#' @description Returns the duration between now and the earliest operation that
#' is currently scheduled, in milliseconds. If the operation is in the past, the
#' value will be negative. If no operation is currently scheduled, the value
#' will be `Inf`.
#' @inheritParams create_loop
#' @return A numeric value.
#' @export
next_op_millis <- function(loop = current_loop()) {
  nextOpMillis(.loop_id(loop))
}

#' @title Get the contents of an event loop, as a list
#' @description This function is for debugging only.
#' @keywords internal
list_queue <- function(loop = current_loop()) {
  list_queue_(.loop_id(loop))
}
