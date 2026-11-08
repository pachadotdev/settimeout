local({
  settimeout::with_temp_loop({
    p <- settimeout::promise(function(resolve, reject) {
      resolve(invisible(7))
      reject(stop("A repeated rejection must not be evaluated"))
      resolve(stop("A repeated resolution must not be evaluated"))
    })
    result <- NULL
    visible <- NULL
    settimeout::then(p, function(value, .visible) {
      result <<- value
      visible <<- .visible
    })
    while (!settimeout::loop_empty()) settimeout::run_now()
    expect_identical(result, 7)
    expect_identical(visible, FALSE)
  })
})

local({
  settimeout::with_temp_loop({
    reject_pending <- NULL
    p <- settimeout::promise(function(resolve, reject) {
      reject_pending <<- reject
    })
    value <- NULL
    settimeout::catch(p, function(e) conditionMessage(e)) |>
      settimeout::finally(function() invisible(NULL)) |>
      settimeout::then(function(x) value <<- x)
    reject_pending("original error")
    while (!settimeout::loop_empty()) settimeout::run_now()
    expect_identical(value, "original error")
  })
})

local({
  # later C++ BackgroundTask class works with settimeout's own promise
  # implementation ----
  #
  # Note: this deliberately uses settimeout::promise/then/catch (not the
  # `promises` package). `promises` schedules its callbacks via
  # `later::later()`, which runs on a different event loop than settimeout, so
  # `settimeout::run_now()` would never trigger their resolution.

  # test that resolve works
  result <- 0
  settimeout::promise(function(resolve, reject) {
    settimeouttest::asyncFib(resolve, reject, 3)
  }) |>
    settimeout::then(\(x) {
      result <<- x
    })

  expect_identical(result, 0)
  settimeout::run_now(1000)
  while (!settimeout::loop_empty()) {
    settimeout::run_now(100)
  }
  expect_identical(result, 2)

  # test that reject works (swap resolve/reject)
  err_result <- 0
  settimeout::promise(function(resolve, reject) {
    settimeouttest::asyncFib(reject, resolve, 6)
  }) |>
    settimeout::catch(\(x) {
      err_result <<- x
    })

  expect_identical(err_result, 0)
  settimeout::run_now(1000)
  while (!settimeout::loop_empty()) {
    settimeout::run_now(100)
  }
  expect_identical(err_result, 8)
})

