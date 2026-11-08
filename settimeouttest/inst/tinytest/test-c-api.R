local({
  # header and DLL API versions match ----
  expect_equal(settimeouttest::settimeout_dll_api_version(), settimeouttest::settimeout_h_api_version())
})
