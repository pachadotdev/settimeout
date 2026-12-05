local({
  if (.Platform$OS.type != "unix") return(NULL)

  marker <- tempfile()
  on.exit(unlink(marker))
  commands <- c(
    "library(settimeout)",
    sprintf(
      'seen <- character(); record <- function(x) { cat(paste0("DONE_", x), "\\n"); seen <<- c(seen, x); if (length(seen) == 6L) file.create(%s) }',
      encodeString(marker, quote = '"')
    ),
    'busy <- FALSE; local({ busy <<- TRUE; set_timeout(function() record(if (busy) "early" else "deferred"), 1); Sys.sleep(.2); busy <<- FALSE })',
    'n <- 0L; for (i in seq_len(50)) set_timeout(function() { n <<- n + 1L; if (n == 50L) record("batch") }, 0)',
    'chain <- function() { record("first"); set_timeout(function() record("second"), 30) }; set_timeout(chain, 10)',
    'set_timeout_fd(function(x) record("background"))',
    'set_timeout(function() stop("expected callback error"), 1); set_timeout(function() record("after_error"), 40)'
  )

  producer <- sprintf(
    "{ printf '%%s\\n' %s; i=0; while [ ! -f %s ] && [ \"$i\" -lt 100 ]; do sleep 0.1; i=$((i+1)); done; printf '%%s\\n' %s; }",
    paste(shQuote(commands), collapse = " "), shQuote(marker), shQuote('q("no")')
  )
  command <- paste(producer, "|", shQuote(file.path(R.home("bin"), "R")),
                   "--vanilla --interactive --no-readline --quiet")
  output <- system2(
    "sh", c("-c", shQuote(command)), stdout = TRUE, stderr = TRUE,
    env = c("R_TESTS=",
            paste0("R_LIBS=", shQuote(paste(.libPaths(), collapse = .Platform$path.sep)))),
    timeout = 15
  )

  expect_null(attr(output, "status"))
  expect_true(any(grepl("DONE_deferred", output, fixed = TRUE)))
  expect_false(any(grepl("DONE_early", output, fixed = TRUE)))
  expect_true(any(grepl("DONE_batch", output, fixed = TRUE)))
  expect_true(any(grepl("DONE_first", output, fixed = TRUE)))
  expect_true(any(grepl("DONE_second", output, fixed = TRUE)))
  expect_true(any(grepl("DONE_background", output, fixed = TRUE)))
  expect_true(any(grepl("DONE_after_error", output, fixed = TRUE)))
})
