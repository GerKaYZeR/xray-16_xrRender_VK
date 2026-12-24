/*
  Simple DirectMedia Layer
  Copyright (C) 1997-2025 Sam Lantinga <slouken@libsdl.org>

  This software is provided 'as-is', without any express or implied
  warranty.  In no event will the authors be held liable for any damages
  arising from the use of this software.

  Permission is granted to anyone to use this software for any purpose,
  including commercial applications, and to alter it and redistribute it
  freely, subject to the following restrictions:

  1. The origin of this software must not be misrepresented; you must not
     claim that you wrote the original software. If you use this software
     in a product, an acknowledgment in the product documentation would be
     appreciated but is not required.
  2. Altered source versions must be plainly marked as such, and must not be
     misrepresented as being the original software.
  3. This notice may not be removed or altered from any source distribution.
*/
#include "../../SDL_internal.h"

#if defined(SDL_VIDEO_DRIVER_ANDROID) && defined(SDL_VIDEO_OPENGL_EGL)

/* Android SDL video driver implementation */

#include "SDL_video.h"
#include "../SDL_egl_c.h"
#include "SDL_androidwindow.h"

#include "SDL_androidvideo.h"
#include "SDL_androidgl.h"
#include "../../core/android/SDL_android.h"

#include <android/log.h>
#include <android/native_window.h>

#include <dlfcn.h>

int Android_GLES_MakeCurrent(_THIS, SDL_Window *window, SDL_GLContext context)
{
    if (window && context) {
        return SDL_EGL_MakeCurrent(_this, ((SDL_WindowData *)window->driverdata)->egl_surface, context);
    } else {
        return SDL_EGL_MakeCurrent(_this, NULL, NULL);
    }
}

SDL_GLContext Android_GLES_CreateContext(_THIS, SDL_Window *window)
{
    SDL_GLContext ret;

    Android_ActivityMutex_Lock_Running();

    ret = SDL_EGL_CreateContext(_this, ((SDL_WindowData *)window->driverdata)->egl_surface);

    SDL_UnlockMutex(Android_ActivityMutex);

    return ret;
}

/* OpenXRay: последняя виденная геометрия окна активности. */
static int openxray_window_w = 0;
static int openxray_window_h = 0;

int Android_GLES_SwapWindow(_THIS, SDL_Window *window)
{
    int retval;

    SDL_LockMutex(Android_ActivityMutex);

    /* The following two calls existed in the original Java code
     * If you happen to have a device that's affected by their removal,
     * please report to our bug tracker. -- Gabriel
     */

    /*_this->egl_data->eglWaitNative(EGL_CORE_NATIVE_ENGINE);
    _this->egl_data->eglWaitGL();*/
    {
        SDL_WindowData *data = (SDL_WindowData *)window->driverdata;

        retval = SDL_EGL_SwapBuffers(_this, data->egl_surface);

        /* OpenXRay: recover from a drawing surface that went stale.
         *
         * Coming back from the background, the handle kept here can stop
         * belonging to anything. onNativeSurfaceDestroyed only releases the
         * surface once the context has been backed up, and when that does not
         * happen in time the surface dies with the activity window while this
         * pointer lives on. It is not EGL_NO_SURFACE, so onNativeSurfaceChanged
         * never rebuilds it -- that branch only fires on EGL_NO_SURFACE -- and
         * every swap from then on fails with EGL_BAD_SURFACE. The game keeps
         * running at full speed and the screen stays black, which is exactly
         * what a player sees after switching away and back.
         *
         * So rebuild it from the native window the activity holds now. */
        /* OpenXRay: and rebuild it when the size underneath has changed.
         *
         * Changing the display resolution while the game runs does not kill
         * the surface, so the recovery below never fires on its own -- but
         * onNativeSurfaceChanged only builds a new EGL surface when the old
         * one is EGL_NO_SURFACE, so the one being drawn into keeps the
         * geometry it was created with. The frame then lands in a corner of
         * the screen, or spills off it, and only restarting the game puts it
         * right. Watch the activity window instead: when its size changes
         * under us, the surface has to be made again.
         *
         * SDL does not load eglQuerySurface, so the surface cannot be asked
         * what it thinks its size is; the native window can, and it is the
         * thing that actually changed. */
        if (retval >= 0 && (window->flags & SDL_WINDOW_OPENGL) && data->native_window) {
            const int nw = ANativeWindow_getWidth(data->native_window);
            const int nh = ANativeWindow_getHeight(data->native_window);

            if (nw > 0 && nh > 0) {
                if (openxray_window_w && (nw != openxray_window_w || nh != openxray_window_h)) {
                    retval = -1; /* fall into the rebuild below */
                    __android_log_print(ANDROID_LOG_INFO, "OpenXRay",
                        "SDL: activity window went from %dx%d to %dx%d, rebuilding the surface",
                        openxray_window_w, openxray_window_h, nw, nh);
                }
                openxray_window_w = nw;
                openxray_window_h = nh;
            }
        }

        if (retval < 0 && (window->flags & SDL_WINDOW_OPENGL)) {
            ANativeWindow *fresh = Android_JNI_GetNativeWindow();
            if (fresh) {
                if (data->egl_surface != EGL_NO_SURFACE) {
                    SDL_EGL_DestroySurface(_this, data->egl_surface);
                    data->egl_surface = EGL_NO_SURFACE;
                }
                if (data->native_window) {
                    ANativeWindow_release(data->native_window);
                }
                data->native_window = fresh;
                data->egl_surface = SDL_EGL_CreateSurface(_this,
                    (NativeWindowType)data->native_window);
                if (data->egl_surface != EGL_NO_SURFACE) {
                    openxray_window_w = ANativeWindow_getWidth(data->native_window);
                    openxray_window_h = ANativeWindow_getHeight(data->native_window);
                    SDL_EGL_MakeCurrent(_this, data->egl_surface,
                        SDL_GL_GetCurrentContext());
                    __android_log_print(ANDROID_LOG_INFO, "OpenXRay",
                        "SDL: drawing surface was stale, rebuilt");
                }
            }
        }
    }

    SDL_UnlockMutex(Android_ActivityMutex);

    return retval;
}

int Android_GLES_LoadLibrary(_THIS, const char *path)
{
    return SDL_EGL_LoadLibrary(_this, path, (NativeDisplayType)0, 0);
}

#endif /* SDL_VIDEO_DRIVER_ANDROID */

/* vi: set ts=4 sw=4 expandtab: */
