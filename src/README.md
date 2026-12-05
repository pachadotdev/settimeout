Build notes
===========

The handwritten C++ implementations are private headers included once by
`settimeout.cpp`. They are not reusable header-only interfaces. `cpp4r.cpp`
is generated. Threading uses the C++ standard library.
