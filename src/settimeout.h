#ifndef _SETTIMEOUT_H_
#define _SETTIMEOUT_H_

#include "callback_registry.h"
#include <memory>

// This should be kept in sync with SETTIMEOUT_H_API_VERSION in
// inst/include/settimeout_api.h. Whenever the interface between
// inst/include/settimeout_api.h and the code in src/ changes, these values
// should be incremented.
#define SETTIMEOUT_DLL_API_VERSION_MAJOR 1
#define SETTIMEOUT_DLL_API_VERSION_MINOR 0
#define SETTIMEOUT_DLL_API_VERSION_PATCH 0
#define SETTIMEOUT_DLL_API_VERSION                                             \
  (SETTIMEOUT_DLL_API_VERSION_MAJOR * 10000 +                                  \
   SETTIMEOUT_DLL_API_VERSION_MINOR * 100 + SETTIMEOUT_DLL_API_VERSION_PATCH)

#define GLOBAL_LOOP 0

std::shared_ptr<CallbackRegistry> getGlobalRegistry();

bool execCallbacksForTopLevel();
bool at_top_level();

bool execCallbacks(double timeoutMillis, bool runAll, int loop_id);
bool idle(int loop);

void ensureInitialized();
// Declare platform-specific functions that are implemented in later_posix.cpp
// and later_win32.cpp.
void ensureAutorunnerInitialized();

uint64_t doExecSetTimeout(std::shared_ptr<CallbackRegistry> callbackRegistry,
                          SEXP callback, double delayMillis, bool resetTimer);
uint64_t doExecSetTimeout(std::shared_ptr<CallbackRegistry> callbackRegistry,
                          void (*callback)(void *), void *data,
                          double delayMillis, bool resetTimer);

#endif // _SETTIMEOUT_H_
