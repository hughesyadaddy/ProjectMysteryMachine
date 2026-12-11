// Android / Meta Quest 3 platform layer (shard s6_android_shell). See
// pc/include/platform_android.h. Compiles to nothing off Android.
//
// questvr: built with PC_HAVE_QVR_ANDROID (android/app/src/main/cpp/
// CMakeLists.txt sets it when qvr_android.h is found), this calls
// qvr_android_init_ex / qvr_android_get_paths / qvr_android_set_resumed. The
// questvr functions are referenced weakly, so an APK built before
// libquestvr.so (Android) exists still links and runs flat.
#ifdef __ANDROID__
#include "platform_android.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <SDL.h>
#include <SDL_system.h>
#include <android/log.h>
#include <errno.h>
#include <jni.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <unistd.h>

#ifdef PC_HAVE_QVR_ANDROID
#include "qvr_android.h"
// Weak: resolved to NULL when libquestvr.so is not linked.
extern "C" {
__attribute__((weak)) void qvr_android_init_info_init(qvr_android_init_info* info);
__attribute__((weak)) qvr_result qvr_android_init_ex(const qvr_android_init_info* info);
__attribute__((weak)) qvr_result qvr_android_get_paths(qvr_android_paths* out);
__attribute__((weak)) void qvr_android_set_resumed(int resumed);
}
#endif

#define PKG "com.lokey.scoobyvr"
#define TAG "scooby"

namespace {

char s_root[512];          // storage root, no trailing slash
char s_base[516];          // root + '/'
char s_logs[528];
char s_internal[512];
char s_vrIni[640];
char s_telemetry[640];
char s_javaExternal[512];  // from GameActivity.nativeSetStoragePaths
char s_javaShared[512];
int s_javaSharedAccess;
int s_qvrReady;
volatile int s_resumed = 1;

EGLDisplay s_dpy = EGL_NO_DISPLAY;
EGLConfig s_cfg = NULL;
EGLContext s_ctx = EGL_NO_CONTEXT;
EGLSurface s_pbuf = EGL_NO_SURFACE;
bool s_ownCtx;

void copy_str(char* dst, size_t n, const char* src)
{
    snprintf(dst, n, "%s", src ? src : "");
}

bool is_dir(const char* p)
{
    struct stat st;
    return p && *p && stat(p, &st) == 0 && S_ISDIR(st.st_mode);
}

bool exists(const char* p)
{
    struct stat st;
    return p && *p && stat(p, &st) == 0;
}

void mkdirs(const char* path)
{
    char tmp[640];
    copy_str(tmp, sizeof(tmp), path);
    for (char* p = tmp + 1; *p; p++)
    {
        if (*p == '/')
        {
            *p = 0;
            mkdir(tmp, 0775);
            *p = '/';
        }
    }
    mkdir(tmp, 0775);
}

bool has_game_data(const char* root)
{
    if (!is_dir(root))
    {
        return false;
    }
    char p[640];
    snprintf(p, sizeof(p), "%s/data", root);
    if (is_dir(p))
        return true;
    snprintf(p, sizeof(p), "%s/game/files", root);
    if (is_dir(p))
        return true;
    snprintf(p, sizeof(p), "%s/scooby.ini", root);
    return exists(p);
}

// stdout/stderr -> logcat, line by line (fprintf(stderr) is how the PC
// port reports stubs and crashes).
int s_pipe[2] = { -1, -1 };

void* log_pump(void*)
{
    char buf[1024];
    size_t have = 0;
    for (;;)
    {
        ssize_t n = read(s_pipe[0], buf + have, sizeof(buf) - 1 - have);
        if (n <= 0)
        {
            if (n < 0 && errno == EINTR)
                continue;
            break;
        }
        have += (size_t)n;
        buf[have] = 0;
        char* start = buf;
        char* nl;
        while ((nl = strchr(start, '\n')) != NULL)
        {
            *nl = 0;
            __android_log_write(ANDROID_LOG_INFO, TAG, start);
            start = nl + 1;
        }
        have = strlen(start);
        if (have == sizeof(buf) - 1)
        {
            __android_log_write(ANDROID_LOG_INFO, TAG, start); // over-long line
            have = 0;
        }
        else
        {
            memmove(buf, start, have);
        }
    }
    return NULL;
}

void redirect_stdio()
{
    static bool done;
    if (done || pipe(s_pipe) != 0)
    {
        return;
    }
    done = true;
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    dup2(s_pipe[1], STDOUT_FILENO);
    dup2(s_pipe[1], STDERR_FILENO);
    pthread_t t;
    if (pthread_create(&t, NULL, log_pump, NULL) == 0)
    {
        pthread_detach(t);
    }
}

void choose_root()
{
    const char* ext = s_javaExternal[0] ? s_javaExternal : SDL_AndroidGetExternalStoragePath();
    char fallback[512];
    if (!ext || !*ext)
    {
        snprintf(fallback, sizeof(fallback), "/sdcard/Android/data/%s/files", PKG);
        ext = fallback;
    }
    // Java passes the shared folder only with All files access; without Java
    // (a bare test run) try the usual one.
    const char* shared = s_javaShared[0] ? s_javaShared : (s_javaExternal[0] ? NULL : "/sdcard/ScoobyVR");
    char prop[PROP_VALUE_MAX] = "";
    if (__system_property_get("debug.scoobyvr.root", prop) > 0 && is_dir(prop))
    {
        copy_str(s_root, sizeof(s_root), prop);
    }
    else if (has_game_data(ext))
    {
        copy_str(s_root, sizeof(s_root), ext);
    }
    else if (has_game_data(shared))
    {
        copy_str(s_root, sizeof(s_root), shared);
    }
    else
    {
        copy_str(s_root, sizeof(s_root), ext);
    }
    size_t n = strlen(s_root);
    while (n > 1 && s_root[n - 1] == '/')
    {
        s_root[--n] = 0;
    }
    mkdirs(s_root);
    snprintf(s_base, sizeof(s_base), "%s/", s_root);
    snprintf(s_logs, sizeof(s_logs), "%s/logs", s_root);
    mkdirs(s_logs);
    snprintf(s_vrIni, sizeof(s_vrIni), "%s/vr.ini", s_root);
    snprintf(s_telemetry, sizeof(s_telemetry), "%s/telemetry", s_root);
    const char* in = SDL_AndroidGetInternalStoragePath();
    copy_str(s_internal, sizeof(s_internal), in);
    pc_android_log(ANDROID_LOG_INFO, "storage root %s%s (external %s, shared %s%s)", s_root,
                   has_game_data(s_root) ? "" : " - no game data yet: adb push it to <root>/data", ext, shared ? shared : "-",
                   s_javaSharedAccess ? "" : ", no All files access");
}

void init_questvr()
{
#ifdef PC_HAVE_QVR_ANDROID
    if (!qvr_android_init_ex || !qvr_android_init_info_init)
    {
        pc_android_log(ANDROID_LOG_WARN, "questvr Android library not linked: VR off, playing flat");
        return;
    }
    JNIEnv* env = (JNIEnv*)SDL_AndroidGetJNIEnv();
    jobject activity = (jobject)SDL_AndroidGetActivity(); // local ref
    JavaVM* vm = NULL;
    if (!env || !activity || env->GetJavaVM(&vm) != JNI_OK || !vm)
    {
        pc_android_log(ANDROID_LOG_ERROR, "questvr: no JavaVM/Activity from SDL");
        if (env && activity)
            env->DeleteLocalRef(activity);
        return;
    }
    qvr_android_init_info info;
    qvr_android_init_info_init(&info);
    info.java_vm = vm;
    info.activity = activity; // questvr takes its own global ref
    info.internal_data_path = s_internal[0] ? s_internal : NULL;
    info.external_data_path = s_root;
    info.log_tag = "questvr";
    qvr_result r = qvr_android_init_ex(&info);
    env->DeleteLocalRef(activity);
    if (r != QVR_OK)
    {
        pc_android_log(ANDROID_LOG_ERROR, "qvr_android_init_ex failed (%d): VR off", (int)r);
        return;
    }
    s_qvrReady = 1;
    if (qvr_android_set_resumed)
        qvr_android_set_resumed(s_resumed);
    if (qvr_android_get_paths)
    {
        qvr_android_paths paths;
        memset(&paths, 0, sizeof(paths));
        paths.struct_size = sizeof(paths);
        if (qvr_android_get_paths(&paths) == QVR_OK)
        {
            if (paths.config_path && *paths.config_path)
                copy_str(s_vrIni, sizeof(s_vrIni), paths.config_path);
            if (paths.telemetry_dir && *paths.telemetry_dir)
                copy_str(s_telemetry, sizeof(s_telemetry), paths.telemetry_dir);
            pc_android_log(ANDROID_LOG_INFO, "questvr paths: internal %s, external %s, config %s, telemetry %s",
                           paths.internal_data_path ? paths.internal_data_path : "?",
                           paths.external_data_path ? paths.external_data_path : "?", s_vrIni, s_telemetry);
        }
    }
#else
    pc_android_log(ANDROID_LOG_INFO, "built without qvr_android.h: VR off, playing flat");
#endif
}

bool egl_choose(EGLDisplay dpy, EGLConfig* out)
{
    const EGLint attrs[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT_KHR,
                             EGL_SURFACE_TYPE, EGL_PBUFFER_BIT | EGL_WINDOW_BIT,
                             EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                             EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
                             EGL_SAMPLES, 0,
                             EGL_NONE };
    EGLint n = 0;
    return eglChooseConfig(dpy, attrs, out, 1, &n) && n > 0;
}

} // namespace

extern "C" {

void pc_android_vlog(int prio, const char* fmt, va_list ap)
{
    __android_log_vprint(prio, TAG, fmt, ap);
}

void pc_android_log(int prio, const char* fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    pc_android_vlog(prio, fmt, ap);
    va_end(ap);
}

int pc_android_init(void)
{
    static int done;
    if (done)
    {
        return 1;
    }
    done = 1;
    redirect_stdio();
    choose_root();
    if (chdir(s_root) != 0)
    {
        pc_android_log(ANDROID_LOG_WARN, "chdir %s: %s", s_root, strerror(errno));
    }
    init_questvr();
    return 1;
}

const char* pc_android_data_dir(void)
{
    if (!s_root[0])
    {
        choose_root();
    }
    return s_root;
}

const char* pc_android_base_path(void)
{
    pc_android_data_dir();
    return s_base;
}

const char* pc_android_log_dir(void)
{
    pc_android_data_dir();
    return s_logs;
}

const char* pc_android_internal_dir(void) { return s_internal; }
int pc_android_qvr_ready(void) { return s_qvrReady; }

const char* pc_android_vr_ini_path(void)
{
    pc_android_data_dir();
    return s_vrIni;
}

const char* pc_android_telemetry_dir(void)
{
    pc_android_data_dir();
    return s_telemetry;
}

int pc_android_is_resumed(void) { return s_resumed; }

void pc_android_set_resumed(int resumed)
{
    s_resumed = resumed ? 1 : 0;
#ifdef PC_HAVE_QVR_ANDROID
    if (s_qvrReady && qvr_android_set_resumed)
    {
        qvr_android_set_resumed(s_resumed);
    }
#endif
}

// ---- EGL ----------------------------------------------------------------------

int pc_android_egl_create(void* share_context)
{
    if (s_ctx != EGL_NO_CONTEXT)
    {
        return pc_android_egl_make_current();
    }
    s_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (s_dpy == EGL_NO_DISPLAY || !eglInitialize(s_dpy, NULL, NULL))
    {
        pc_android_log(ANDROID_LOG_ERROR, "eglInitialize failed (0x%x)", eglGetError());
        return 0;
    }
    if (!egl_choose(s_dpy, &s_cfg))
    {
        pc_android_log(ANDROID_LOG_ERROR, "no ES3 RGBA8/D24S8 EGL config (0x%x)", eglGetError());
        return 0;
    }
    const EGLint ctxAttrs[] = { EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 2, EGL_NONE };
    s_ctx = eglCreateContext(s_dpy, s_cfg, share_context ? (EGLContext)share_context : EGL_NO_CONTEXT, ctxAttrs);
    if (s_ctx == EGL_NO_CONTEXT)
    {
        pc_android_log(ANDROID_LOG_ERROR, "eglCreateContext ES 3.2 failed (0x%x)", eglGetError());
        return 0;
    }
    const EGLint pbAttrs[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
    s_pbuf = eglCreatePbufferSurface(s_dpy, s_cfg, pbAttrs);
    s_ownCtx = true;
    if (!pc_android_egl_make_current())
    {
        return 0;
    }
    pc_android_log(ANDROID_LOG_INFO, "EGL ES 3.2 context %p (config %p, display %p)", s_ctx, s_cfg, s_dpy);
    return 1;
}

int pc_android_egl_adopt_current(void)
{
    EGLContext c = eglGetCurrentContext();
    EGLDisplay d = eglGetCurrentDisplay();
    if (c == EGL_NO_CONTEXT || d == EGL_NO_DISPLAY)
    {
        return 0;
    }
    EGLint id = 0, n = 0;
    eglQueryContext(d, c, EGL_CONFIG_ID, &id);
    const EGLint attrs[] = { EGL_CONFIG_ID, id, EGL_NONE };
    EGLConfig cfg = NULL;
    if (!eglChooseConfig(d, attrs, &cfg, 1, &n) || n < 1)
    {
        return 0;
    }
    s_dpy = d;
    s_ctx = c;
    s_cfg = cfg;
    s_ownCtx = false;
    return 1;
}

int pc_android_egl_make_current(void)
{
    if (s_ctx == EGL_NO_CONTEXT)
    {
        return 0;
    }
    if (!s_ownCtx)
    {
        return eglGetCurrentContext() == s_ctx;
    }
    if (!eglMakeCurrent(s_dpy, s_pbuf, s_pbuf, s_ctx))
    {
        pc_android_log(ANDROID_LOG_ERROR, "eglMakeCurrent failed (0x%x)", eglGetError());
        return 0;
    }
    return 1;
}

void pc_android_egl_destroy(void)
{
    if (s_ownCtx && s_dpy != EGL_NO_DISPLAY)
    {
        eglMakeCurrent(s_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (s_pbuf != EGL_NO_SURFACE)
            eglDestroySurface(s_dpy, s_pbuf);
        if (s_ctx != EGL_NO_CONTEXT)
            eglDestroyContext(s_dpy, s_ctx);
    }
    s_pbuf = EGL_NO_SURFACE;
    s_ctx = EGL_NO_CONTEXT;
    s_cfg = NULL;
    s_ownCtx = false;
}

void* pc_android_egl_display(void) { return s_dpy; }
void* pc_android_egl_config(void) { return s_cfg; }
void* pc_android_egl_context(void) { return s_ctx; }

int pc_android_fill_gles_binding(void* p)
{
#ifdef PC_HAVE_QVR_ANDROID
    qvr_gles_binding* b = (qvr_gles_binding*)p;
    if (!b || s_ctx == EGL_NO_CONTEXT)
    {
        return 0;
    }
    b->egl_display = s_dpy;
    b->egl_config = s_cfg;
    b->egl_context = s_ctx;
    return 1;
#else
    (void)p;
    return 0;
#endif
}

// ---- JNI: com.lokey.scoobyvr.GameActivity --------------------------------------

JNIEXPORT void JNICALL Java_com_lokey_scoobyvr_GameActivity_nativeSetResumed(JNIEnv*, jclass, jboolean resumed)
{
    pc_android_set_resumed(resumed ? 1 : 0);
}

JNIEXPORT void JNICALL Java_com_lokey_scoobyvr_GameActivity_nativeSetStoragePaths(JNIEnv* env, jclass, jstring external,
                                                                                  jstring shared, jboolean access)
{
    const char* e = external ? env->GetStringUTFChars(external, NULL) : NULL;
    const char* s = shared ? env->GetStringUTFChars(shared, NULL) : NULL;
    copy_str(s_javaExternal, sizeof(s_javaExternal), e);
    // The shared folder only counts when the app may read it.
    copy_str(s_javaShared, sizeof(s_javaShared), access ? s : NULL);
    s_javaSharedAccess = access ? 1 : 0;
    if (e)
        env->ReleaseStringUTFChars(external, e);
    if (s)
        env->ReleaseStringUTFChars(shared, s);
}

} // extern "C"
#endif // __ANDROID__
