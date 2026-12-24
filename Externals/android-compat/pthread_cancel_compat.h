/* Android compatibility shim for third-party code in Externals/.
 *
 * bionic does not implement pthread_cancel(), and never will: Android has no
 * thread cancellation support, because unwinding an arbitrary thread at an
 * arbitrary point cannot be made safe. There is no header declaring it, so
 * calls to it fail to compile rather than merely fail to link.
 *
 * The GameSpy SDK calls it from gsiCancelThread() when tearing down its
 * background workers. Declaring it here, and defining it in the matching .c
 * to return ENOSYS, keeps the SDK compiling without pretending the operation
 * succeeded: the sole caller (gsPlatformUtil.c) already logs the failure and
 * continues, and GameSpy itself ships a no-op gsiCancelThread for platforms
 * in exactly this position -- see the "#define gsiCancelThread(a)" branch in
 * common/gsPlatformThread.h.
 *
 * This is force-included into the GameSpy target on Android only; see
 * cmake/XRay.Android.cmake. Nothing in the engine itself uses it.
 */

#pragma once

#ifdef __ANDROID__

#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

int pthread_cancel(pthread_t thread);

#ifdef __cplusplus
}
#endif

#endif /* __ANDROID__ */
