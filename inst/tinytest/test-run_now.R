# tests that compile snippets were moved to side pkg latertest

jitter <- 17 * 2 # Compensate for imprecision in system timer

source(system.file("tinytest", "helper.R", package = "settimeout"))

expect_true(settimeout:::testMilliseconds())

local({
  called <- FALSE
  distant <- set_timeout(function() called <<- TRUE, 3e13, loop = global_loop())
  on.exit(clear_timeout(distant))
  ready <- FALSE
  set_timeout(function() ready <<- TRUE, 20, loop = global_loop())
  expect_true(run_now(1000, loop = global_loop()))
  expect_true(ready)
  expect_false(called)
})

local({
  with_temp_loop({
    result <- NULL
    arg <- 2
    id <- set_timeout(function(x, y) result <<- c(x, y), 0, arg, y = 3)
    arg <- 99
    expect_true(is.numeric(id) && length(id) == 1L && id > 0)
    expect_null(result)
    expect_true(run_now())
    expect_identical(result, c(2, 3))
    expect_false(clear_timeout(id))

    set_timeout(function(x) result <<- x, 0, quote(not_evaluated()))
    run_now()
    expect_identical(result, quote(not_evaluated()))
    set_timeout(~ { result <<- .x }, 0, "formula argument")
    run_now()
    expect_identical(result, "formula argument")

    make_timer <- function() {
      local_value <- 1
      set_timeout("local_value <- local_value + 2")
      local_value <- 5
      environment()
    }
    env <- make_timer()
    expect_identical(env$local_value, 5)
    run_now()
    expect_identical(env$local_value, 7)

    result <- FALSE
    id <- set_timeout(function() result <<- TRUE, 60)
    expect_false(run_now())
    expect_true(next_op_millis() > 0)
    start <- proc.time()[["elapsed"]]
    expect_true(run_now(1000))
    expect_true(1000 * (proc.time()[["elapsed"]] - start) >= 40)
    expect_true(result)

    set_timeout(function() result <<- "negative", -10)
    run_now()
    expect_identical(result, "negative")
    for (bad in list(NULL, NA_real_, Inf, -1, 1.5, "1", c(1, 2))) {
      expect_false(clear_timeout(bad))
    }
    expect_error(set_timeout(NA_character_), "R-code string")
    expect_error(set_timeout(c("1", "2")), "R-code string")
  })
})

local({
  with_temp_loop({
    called <- FALSE
    id <- set_timeout(function() called <<- TRUE, 1000)
    start <- proc.time()[["elapsed"]]
    expect_false(run_now(timeoutMillis = 10))
    expect_true(1000 * (proc.time()[["elapsed"]] - start) >= 5)
    expect_false(called)
    remaining <- next_op_millis()
    expect_true(remaining > 100 && remaining <= 1000)
    when <- settimeout:::list_queue()[[1]]$when
    expect_true(when > 100 && when <= remaining)
    expect_true(clear_timeout(id))
  })
})

local({
  with_temp_loop({
    expect_error(set_timeout(function() NULL, 1000 * (NA_real_)), "single finite")
    expect_error(set_timeout(function() NULL, 1000 * (Inf)), "single finite")
    expect_error(set_timeout(function() NULL, 1000 * (c(0, 1))), "single finite")
    expect_error(set_timeout_fd(function(x) NULL, timeout = 1000 * (NA_real_)), "non-missing")
    expect_error(run_now(NA_real_), "non-missing")
    expect_error(run_now(all = NA), "TRUE or FALSE")
    expect_error(run_now(all = c(TRUE, FALSE)), "TRUE or FALSE")
    expect_error(exists_loop(NULL), "event_loop object")
    expect_true(loop_empty())
  })
})

local({
  # run_now waits and returns FALSE if no tasks ----

  x <- system.time({
    result <- run_now(500)
  })
  expect_true(1000 * as.numeric(x[["elapsed"]]) >= 500 - jitter)
  expect_identical(result, FALSE)

  x <- system.time({
    result <- run_now(3000)
  })
  expect_true(1000 * as.numeric(x[["elapsed"]]) >= 3000 - jitter)
  expect_identical(result, FALSE)
})

local({
  # run_now returns immediately after executing a task ----

  x <- system.time({
    set_timeout(~ {}, 0)
    result <- run_now(2000)
  })
  expect_true(1000 * as.numeric(x[["elapsed"]]) < 250)
  expect_identical(result, TRUE)
})

local({
  # run_now executes all scheduled tasks, not just one ----

  set_timeout(~ {}, 0)
  set_timeout(~ {}, 0)
  result1 <- run_now()
  result2 <- run_now()
  expect_identical(result1, TRUE)
  expect_identical(result2, FALSE)
})

local({
  # run_now executes just one scheduled task, if requested ----

  result1 <- run_now()
  expect_identical(result1, FALSE)

  set_timeout(~ {}, 0)
  set_timeout(~ {}, 0)

  result2 <- run_now(all = FALSE)
  expect_identical(result2, TRUE)

  result3 <- run_now(all = FALSE)
  expect_identical(result3, TRUE)

  result4 <- run_now()
  expect_identical(result4, FALSE)
})

local({
  # run_now doesn't go past a failed task ----

  set_timeout(~ stop("boom"), 0)
  set_timeout(~ {}, 0)
  expect_error(run_now())
  expect_true(run_now())
})


local({
  # Callbacks cannot affect the caller ----

  # This is based on a pattern used in the callCC function. Normally, simply
  # touching `throw` will cause the expression to be evaluated and f() to return
  # early. (This test does not involve later.)
  f <- function() {
    delayedAssign("throw", return(100))
    g <- function() {
      throw
    }
    g()
    return(200)
  }
  expect_equal(f(), 100)

  # When later runs callbacks, it wraps the call in R_ToplevelExec(), which
  # creates a boundary on the call stack that the early return can't cross.
  f <- function() {
    delayedAssign("throw", return(100))
    set_timeout(function() {
      throw
    })

    run_now(1000)
    return(200)
  }
  # jcheng 2024-10-24: Apparently this works now, maybe because having
  # RCPP_USING_UNWIND_PROTECT means we don't need to use R_ToplevelExec to call
  # callbacks?
  # expect_error(f())
  expect_identical(f(), 100)

  # In this case, f() should return normally, and then when g() causes later to
  # run the callback with `throw`, it should be an error -- there's no function
  # to return from because it (f()) already returned.
  f <- function() {
    delayedAssign("throw", return(100))
    set_timeout(function() {
      throw
    })
    return(200)
  }
  g <- function() {
    run_now(2000)
  }
  expect_equal(f(), 200)
  expect_error(g())
})


local({
  # interrupt and exception handling, R ----

  # =======================================================
  # Errors and interrupts in R callbacks
  # =======================================================

  # R error
  error_obj <- FALSE
  tryCatch(
    {
      set_timeout(function() {
        stop("oopsie")
      })
      run_now()
    },
    error = function(e) {
      error_obj <<- e
    }
  )
  expect_true(grepl("oopsie", error_obj$message))

  # interrupt
  interrupted <- FALSE
  tryCatch(
    {
      set_timeout(function() {
        simulate_interrupt()
        Sys.sleep(100)
      })
      run_now()
    },
    interrupt = function(e) {
      interrupted <<- TRUE
    }
  )
  expect_true(interrupted)
})
