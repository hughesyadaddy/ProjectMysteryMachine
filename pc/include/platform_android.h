// Android / Meta Quest 3 platform layer (shard s6_android_shell).
// Storage, logcat, Activity lifecycle, the EGL ES 3.2 context questvr binds
// to, and the questvr Android init (H:/questvr-work/android/qvr_android.h:
// qvr_android_init_ex, qvr_android_get_paths, qvr_android_set_resumed).
// Everything here is empty off Android.
#ifndef PC_PLATFORM_ANDROID_H
#define PC_PLATFORM_ANDROID_H
#ifdef __ANDROID__
#include <stdarg.h>
#ifdef __cplusplus
extern "C" {
#endif

// ---- storage ---------------------------------------------------------------
// The storage root the game uses, without a trailing slash. Chosen at init:
//   1. setprop debug.scoobyvr.root <dir>                         (testing)
//   2. /sdcard/Android/data/com.lokey.scoobyvr/files   if it has game data
//   3. /sdcard/ScoobyVR (with All files access)        if it has game data
//   4. else 2. (created; adb push the game there)
// "Game data" = data/ or game/files/ or scooby.ini in the folder. Layout:
//   <root>/data/...    the extracted disc's files/ (pc_data_dir default)
//   <root>/scooby.ini  <root>/vr.ini  <root>/save/  <root>/logs/
const char* pc_android_data_dir(void);
// The same root with a trailing slash: what pc_base_path() returns on Android.
const char* pc_android_base_path(void);
// <root>/logs (created).
const char* pc_android_log_dir(void);
// App-private internal storage (/data/user/0/<pkg>/files), or "" before init.
const char* pc_android_internal_dir(void);

// ---- process init / lifecycle ----------------------------------------------
// Called first thing in SDL_main (pc/src/main.cpp), on SDL's JNI-attached main
// thread: routes stdout/stderr to logcat, picks the storage root, and calls
// qvr_android_init_ex with the JavaVM and the Activity when questvr's Android
// library is linked. Returns 1 on success (questvr missing is still success).
int pc_android_init(void);
// 1 once qvr_android_init_ex succeeded (questvr's Android backend is usable).
int pc_android_qvr_ready(void);
// questvr's paths (qvr_android_get_paths) when ready, else the storage root's:
// <root>/vr.ini and <root>/telemetry.
const char* pc_android_vr_ini_path(void);
const char* pc_android_telemetry_dir(void);
// Activity onResume/onPause (forwarded to qvr_android_set_resumed).
int pc_android_is_resumed(void);
void pc_android_set_resumed(int resumed);

// ---- EGL (OpenGL ES 3.2) -----------------------------------------------------
// The context questvr's GLES binding (qvr_gles_binding) needs: ES 3.2, RGBA8,
// depth 24 / stencil 8, current on the render thread. Either create one here
// (a 16x16 pbuffer: OpenXR swapchains are the real targets), optionally
// sharing objects with share_context (an EGLContext, may be NULL), or adopt
// the one already current on this thread (e.g. SDL_GL_CreateContext's).
// Return 1 on success.
int pc_android_egl_create(void* share_context);
int pc_android_egl_adopt_current(void);
int pc_android_egl_make_current(void);
void pc_android_egl_destroy(void);
void* pc_android_egl_display(void); // EGLDisplay
void* pc_android_egl_config(void);  // EGLConfig
void* pc_android_egl_context(void); // EGLContext

// Fills a questvr qvr_gles_binding (qvr_android.h) from the context above:
// display/config/context; flags and msaa are left as the caller set them.
// Pass a qvr_gles_binding*. Returns 0 without PC_HAVE_QVR_ANDROID or EGL.
int pc_android_fill_gles_binding(void* qvr_gles_binding_ptr);

// ---- logging ---------------------------------------------------------------
// logcat, tag "scooby". prio: android_LogPriority (4 = INFO, 6 = ERROR).
void pc_android_log(int prio, const char* fmt, ...);
void pc_android_vlog(int prio, const char* fmt, va_list ap);

#ifdef __cplusplus
}
#endif
#endif // __ANDROID__
#endif // PC_PLATFORM_ANDROID_H
