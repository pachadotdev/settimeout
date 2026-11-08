local({
  # logLevel works ----
  
  current <- settimeout:::logLevel()
  expect_true(current %in% c("OFF", "ERROR", "WARN", "INFO", "DEBUG"))

  previous <- settimeout:::logLevel("DEBUG")
  expect_equal(previous, current)
  expect_equal(settimeout:::logLevel(), "DEBUG")

  expect_equal(settimeout:::logLevel(current), "DEBUG")
  expect_equal(settimeout:::logLevel(), current)
})
