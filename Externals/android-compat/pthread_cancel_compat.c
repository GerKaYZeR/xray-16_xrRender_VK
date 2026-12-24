/* See pthread_cancel_compat.h for why this exists. */

#include "pthread_cancel_compat.h"

#ifdef __ANDROID__

#include <errno.h>

/* Reports "not implemented" rather than silently claiming success, so callers
 * that check the return value get the truth. Threads that GameSpy would have
 * cancelled keep running until the process exits; multiplayer is not part of
 * the Android build, so nothing reaches this in practice. */
int pthread_cancel(pthread_t thread)
{
    (void)thread;
    return ENOSYS;
}

#endif /* __ANDROID__ */
