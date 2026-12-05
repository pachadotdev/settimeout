local({
  settimeout::with_temp_loop({
    before <- settimeouttest:::nativeTimeoutCalls()
    id <- settimeouttest:::nativeTimeout(50, settimeout::current_loop()$id)
    expect_true(settimeout::clear_timeout(id))
    expect_false(settimeouttest:::nativeClearTimeout(id))
    settimeout::run_now(100)
    expect_identical(settimeouttest:::nativeTimeoutCalls(), before)

    result <- FALSE
    id <- settimeout::set_timeout(function() result <<- TRUE)
    expect_true(settimeouttest:::nativeClearTimeout(id))
    expect_false(settimeout::run_now())
    expect_false(result)

    id <- settimeouttest:::nativeTimeout(50, settimeout::current_loop()$id)
    start <- proc.time()[["elapsed"]]
    expect_true(settimeout::run_now(1000))
    expect_true(1000 * (proc.time()[["elapsed"]] - start) >= 30)
    expect_identical(settimeouttest:::nativeTimeoutCalls(), before + 1L)
    expect_false(settimeouttest:::nativeClearTimeout(id))
  })

  before <- settimeouttest:::nativeFdTimeoutCalls()
  id <- settimeouttest:::nativeFdTimeout()
  expect_true(settimeout::clear_timeout(id))
  settimeout::run_now(100)
  expect_identical(settimeouttest:::nativeFdTimeoutCalls(), before)
  id <- settimeouttest:::nativeFdTimeout()
  expect_true(settimeout::run_now(1000))
  expect_identical(settimeouttest:::nativeFdTimeoutCalls(), before + 1L)
  expect_false(settimeouttest:::nativeClearTimeout(id))
})

local({
  # run_now wakes up when a background thread calls set_timeout() ----

  # Skip due to false positives on UBSAN
  if (isTRUE(settimeout:::using_ubsan())) { return (NULL) }

  # The background task sleeps
  settimeouttest::launchBgTask(1000)

  x <- system.time({
    result <- settimeout::run_now(3000)
  })
  # Wait for up to 1500ms (for slow systems)
  expect_true(1000 * as.numeric(x[["elapsed"]]) < 1500)
  expect_true(result)
})

local({
  # When callbacks have tied timestamps, they respect order of creation ----

  # Skip due to false positives on UBSAN
  if (isTRUE(settimeout:::using_ubsan())) { return (NULL) }

  expect_silent(settimeout:::testCallbackOrdering())

  settimeouttest::checkLaterOrdering()

  while (!settimeout::loop_empty()) {
    settimeout::run_now(100)
  }
})

local({
  # interrupt and exception handling, C++ ----

  if (Sys.getenv("SETTIMEOUT_FULL_TEST") != "yes") { return(NULL) }
  
  if (isTRUE(settimeout:::using_ubsan())) { return (NULL) }

  if (R.version$os == "mingw32" && R.version$arch == "i386") {
    skip("C++ exceptions in later callbacks are known bad on Windows i386")
  }

  .GlobalEnv$r_interrupt <- function() {
    cond <- structure(
      class = c("interrupt", "condition"),
      list(message = "", call = sys.call())
    )
    signalCondition(cond)
  }
  .GlobalEnv$r_error <- function() stop("oopsie")
  on.exit(rm(r_interrupt, r_error, envir = .GlobalEnv), add = TRUE)

  errored <- FALSE
  tryCatch({ cpp_error(1); settimeout::run_now(Inf) }, error = function(e) errored <<- TRUE)
  expect_true(errored)

  errored <- FALSE
  tryCatch({ cpp_error(2); settimeout::run_now(-1) }, error = function(e) errored <<- TRUE)
  expect_true(errored)

  errored <- FALSE
  tryCatch({ cpp_error(5); settimeout::run_now() }, error = function(e) errored <<- TRUE)
  expect_true(errored)

  errored <- FALSE
  tryCatch({ cpp_error(6); settimeout::run_now() }, error = function(e) errored <<- TRUE)
  expect_true(errored)

  interrupted <- FALSE
  tryCatch({ cpp_error(3); settimeout::run_now() }, interrupt = function(e) interrupted <<- TRUE)
  expect_true(interrupted)

  interrupted <- FALSE
  tryCatch({ cpp_error(4); settimeout::run_now() }, interrupt = function(e) interrupted <<- TRUE)
  expect_true(interrupted)

  completed <- FALSE
  settimeout::set_timeout(function() completed <<- TRUE)
  expect_true(settimeout::run_now())
  expect_true(completed)
})
