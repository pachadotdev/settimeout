local({
  # later_fd C API works ----
  if (settimeout:::using_ubsan()) { return (NULL) }
  expect_equal(settimeouttest::testfd(), 0L)
  settimeout::run_now()
})
