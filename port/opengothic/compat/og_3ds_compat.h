// Force-included compatibility declarations for building unmodified upstream
// OpenGothic sources on devkitARM/newlib.
#pragma once

#include <stdexcept>

#ifdef __3DS__
#include <pthread.h>

// newlib's pthread.h has no pthread_setname_np; workers.cpp calls it under
// __GNUC__. The no-op implementation lives in port/opengothic/src/og_runtime.cpp.
extern "C" int pthread_setname_np(pthread_t thread, const char* name);
#endif
