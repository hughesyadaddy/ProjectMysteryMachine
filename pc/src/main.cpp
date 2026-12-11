// PC entry point: sets up the platform, then runs the game's main loop.
#define SDL_MAIN_HANDLED
#include "pc_vr.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <float.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#include <errno.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>
#include <unwind.h>
#endif
#include <thread>
#include "pc_platform.h"
#ifdef __ANDROID__
#include "platform_android.h"
#endif

void scooby_main();
void pc_map_gc_memory();

// Called by generated stubs (pc/src/stubs_gen.S) for library functions that
// have no PC implementation yet. Reports each one the first time it runs.
extern "C" void pc_stub_hit(const char* name)
{
    static const char* seen[1024];
    static int nseen;
    for (int i = 0; i < nseen; i++)
    {
        if (seen[i] == name)
        {
            return;
        }
    }
    if (nseen < 1024)
    {
        seen[nseen++] = name;
    }
    fprintf(stderr, "[stub] %s\n", name);
}

extern "C" void pc_fptrap();

#ifdef _WIN32
// Logs and crash reports live in %APPDATA%\ProjectMysteryMachine\logs, not
// beside the executable: the release build is a GUI program, so it has no
// console to read, and it may sit in a folder the player cannot write to.
// The launcher's "Open log folder" button opens the same directory.
static const char* log_directory()
{
    static char dir[MAX_PATH];
    if (!dir[0])
    {
        char appdata[MAX_PATH];
        char over[MAX_PATH];
        // PC_LOG_DIR=<folder>: test runs keep their log and crash reports
        // there, never in the player's %APPDATA% log folder.
        if (GetEnvironmentVariableA("PC_LOG_DIR", over, MAX_PATH) && over[0])
        {
            _snprintf(dir, sizeof(dir), "%s", over);
        }
        else if (GetEnvironmentVariableA("APPDATA", appdata, MAX_PATH) && appdata[0])
        {
            _snprintf(dir, sizeof(dir), "%s\\ProjectMysteryMachine\\logs", appdata);
        }
        else
        {
            char exe[MAX_PATH];
            GetModuleFileNameA(NULL, exe, MAX_PATH);
            char* slash = strrchr(exe, '\\');
            if (slash)
            {
                *slash = 0;
            }
            _snprintf(dir, sizeof(dir), "%s\\logs", exe);
        }
        dir[sizeof(dir) - 1] = 0;
    }
    return dir;
}

static void ensure_directory(const char* path)
{
    char tmp[MAX_PATH];
    lstrcpynA(tmp, path, MAX_PATH);
    for (char* p = tmp + 1; *p; p++)
    {
        if (*p == '\\')
        {
            *p = 0;
            CreateDirectoryA(tmp, NULL);
            *p = '\\';
        }
    }
    CreateDirectoryA(tmp, NULL);
}

// Opens this session's log. If the previous one grew past 2 MB it is kept as
// scooby.1.log, so a crash still has the run that led up to it.
static void pc_log_init()
{
    const char* dir = log_directory();
    ensure_directory(dir);
    char path[MAX_PATH], old[MAX_PATH];
    _snprintf(path, sizeof(path), "%s\\scooby.log", dir);
    _snprintf(old, sizeof(old), "%s\\scooby.1.log", dir);
    path[sizeof(path) - 1] = old[sizeof(old) - 1] = 0;
    WIN32_FILE_ATTRIBUTE_DATA info;
    if (GetFileAttributesExA(path, GetFileExInfoStandard, &info) &&
        (((unsigned long long)info.nFileSizeHigh << 32) | info.nFileSizeLow) > 2ull * 1024 * 1024)
    {
        DeleteFileA(old);
        MoveFileA(path, old);
    }
    pc_log_stream = fopen(path, "a");
    if (!pc_log_stream)
    {
        return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    char exe[MAX_PATH] = "?";
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    fprintf(pc_log_stream, "--- Project: Mystery Machine %04u-%02u-%02u %02u:%02u:%02u ---\n",
            t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    fprintf(pc_log_stream, "exe: %s\n", exe);
    fflush(pc_log_stream);
}

static const char* exception_name(DWORD code)
{
    switch (code)
    {
    case EXCEPTION_ACCESS_VIOLATION: return "access violation";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "array bounds exceeded";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "datatype misalignment";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "float divide by zero";
    case EXCEPTION_FLT_INVALID_OPERATION: return "invalid float operation";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "illegal instruction";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "integer divide by zero";
    case EXCEPTION_PRIV_INSTRUCTION: return "privileged instruction";
    case EXCEPTION_STACK_OVERFLOW: return "stack overflow";
    case 0xE06D7363: return "C++ exception";
    default: return "unknown";
    }
}

// Crash reports keep the same shape on both builds; only the word size and the
// register names differ. PC_IMAGE_BASE is the linker's default base, so
// `addr2line -f -C -e scooby.exe <image+...>` names code without knowing where
// the image loaded. Both builds use a frame-pointer chain.
#ifdef _WIN64
typedef unsigned long long pc_word;
#define PC_WORD_FMT "%016llx"
#define PC_IMAGE_BASE 0x140000000ull
#define PC_CONTEXT_IP(c) ((pc_word)(c)->Rip)
#define PC_CONTEXT_FP(c) ((pc_word)(c)->Rbp)
#define PC_FP_SAVE(c) ((c)->FltSave)
#else
typedef unsigned long pc_word;
#define PC_WORD_FMT "%08lx"
#define PC_IMAGE_BASE 0x400000u
#define PC_CONTEXT_IP(c) ((pc_word)(uintptr_t)(c)->Eip)
#define PC_CONTEXT_FP(c) ((pc_word)(uintptr_t)(c)->Ebp)
#define PC_FP_SAVE(c) ((c)->FloatSave)
#endif

// One frame: the module and offset, then the address relative to the default
// image base so `addr2line -f -C -e scooby.exe <addr>` names it.
static void log_frame(FILE* o, pc_word addr)
{
    HMODULE base = GetModuleHandleA(NULL), m = NULL;
    if (!addr || !GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                         GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                     (LPCSTR)(uintptr_t)addr, &m))
    {
        m = NULL;
    }
    if (m)
    {
        char name[MAX_PATH] = "?";
        GetModuleFileNameA(m, name, MAX_PATH);
        const char* file = strrchr(name, '\\');
        fprintf(o, "  " PC_WORD_FMT "  %s+0x" PC_WORD_FMT, addr, file ? file + 1 : name,
                addr - (pc_word)(uintptr_t)m);
    }
    else
    {
        fprintf(o, "  " PC_WORD_FMT, addr);
    }
    // Only our own code has the image-relative form addr2line understands.
    if (m == base)
    {
        fprintf(o, "  (image+" PC_WORD_FMT ")\n", addr - (pc_word)(uintptr_t)base + PC_IMAGE_BASE);
    }
    else
    {
        fputc('\n', o);
    }
}

// Writes a crash report to the log folder: the exception, the faulting
// address, the registers and a frame-pointer stack walk.
static LONG WINAPI crash_handler(EXCEPTION_POINTERS* ep)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    char path[MAX_PATH];
    _snprintf(path, sizeof(path), "%s\\crash-%04u%02u%02u-%02u%02u%02u.log", log_directory(), t.wYear,
              t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    path[sizeof(path) - 1] = 0;
    // The session log holds what the game was doing; get it on disk first.
    if (pc_log_stream)
    {
        fflush(pc_log_stream);
    }
    FILE* f = fopen(path, "w");
    FILE* outs[2] = { stderr, f };
    CONTEXT* c = ep->ContextRecord;
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    for (FILE* o : outs)
    {
        if (!o)
        {
            continue;
        }
        fprintf(o, "Project: Mystery Machine crashed %04u-%02u-%02u %02u:%02u:%02u\n", t.wYear, t.wMonth,
                t.wDay, t.wHour, t.wMinute, t.wSecond);
        fprintf(o, "exception %08lx (%s) at " PC_WORD_FMT "\n", code, exception_name(code), PC_CONTEXT_IP(c));
        log_frame(o, PC_CONTEXT_IP(c));
        if (code == EXCEPTION_ACCESS_VIOLATION)
        {
            fprintf(o, "  %s address " PC_WORD_FMT "\n",
                    ep->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
                    (pc_word)ep->ExceptionRecord->ExceptionInformation[1]);
        }
#ifdef _WIN64
        fprintf(o, "registers: rax " PC_WORD_FMT " rbx " PC_WORD_FMT " rcx " PC_WORD_FMT " rdx " PC_WORD_FMT "\n",
                c->Rax, c->Rbx, c->Rcx, c->Rdx);
        fprintf(o, "           rsi " PC_WORD_FMT " rdi " PC_WORD_FMT " rsp " PC_WORD_FMT " rbp " PC_WORD_FMT "\n",
                c->Rsi, c->Rdi, c->Rsp, c->Rbp);
#else
        fprintf(o, "registers: eax %08lx ebx %08lx ecx %08lx edx %08lx\n", (DWORD)c->Eax, (DWORD)c->Ebx,
                (DWORD)c->Ecx, (DWORD)c->Edx);
        fprintf(o, "           esi %08lx edi %08lx esp %08lx ebp %08lx\n", (DWORD)c->Esi, (DWORD)c->Edi,
                (DWORD)c->Esp, (DWORD)c->Ebp);
#endif
        fprintf(o, "session log: %s\\scooby.log\n", log_directory());
        fprintf(o, "stack:\n");
        pc_word* fp = (pc_word*)(uintptr_t)PC_CONTEXT_FP(c);
        for (int i = 0; i < 48 && fp && !IsBadReadPtr(fp, 2 * sizeof(pc_word)); i++)
        {
            pc_word ret = fp[1];
            log_frame(o, ret);
            pc_word* next = (pc_word*)(uintptr_t)fp[0];
            if (next <= fp)
            {
                break;
            }
            fp = next;
        }
    }
    if (f)
    {
        fclose(f);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#else // !_WIN32: Android (Quest 3) and other POSIX hosts

// Logs and crash reports: PC_LOG_DIR, else on Android <storage root>/logs
// (adb pull /sdcard/Android/data/com.lokey.scoobyvr/files/logs), else
// $XDG_DATA_HOME or ~/.local/share/ProjectMysteryMachine/logs.
static const char* log_directory()
{
    static char dir[1024];
    if (!dir[0])
    {
        const char* over = getenv("PC_LOG_DIR");
        if (over && over[0])
        {
            snprintf(dir, sizeof(dir), "%s", over);
        }
        else
        {
#ifdef __ANDROID__
            snprintf(dir, sizeof(dir), "%s", pc_android_log_dir());
#else
            const char* xdg = getenv("XDG_DATA_HOME");
            const char* home = getenv("HOME");
            if (xdg && xdg[0])
                snprintf(dir, sizeof(dir), "%s/ProjectMysteryMachine/logs", xdg);
            else
                snprintf(dir, sizeof(dir), "%s/.local/share/ProjectMysteryMachine/logs", home ? home : ".");
#endif
        }
    }
    return dir;
}

static void ensure_directory(const char* path)
{
    char tmp[1024];
    snprintf(tmp, sizeof(tmp), "%s", path);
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

// The module the PC code lives in (libscooby.so on Android).
static const char* own_module()
{
    static char name[1024];
    if (!name[0])
    {
        Dl_info di;
        if (dladdr((void*)&own_module, &di) && di.dli_fname)
            snprintf(name, sizeof(name), "%s", di.dli_fname);
        else
            snprintf(name, sizeof(name), "?");
    }
    return name;
}

// Same rotation as on Windows: past 2 MB the old log becomes scooby.1.log.
static void pc_log_init()
{
    const char* dir = log_directory();
    ensure_directory(dir);
    char path[1100], old[1100];
    snprintf(path, sizeof(path), "%s/scooby.log", dir);
    snprintf(old, sizeof(old), "%s/scooby.1.log", dir);
    struct stat st;
    if (stat(path, &st) == 0 && (unsigned long long)st.st_size > 2ull * 1024 * 1024)
    {
        unlink(old);
        rename(path, old);
    }
    pc_log_stream = fopen(path, "a");
    if (!pc_log_stream)
    {
        return;
    }
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    fprintf(pc_log_stream, "--- Project: Mystery Machine %04d-%02d-%02d %02d:%02d:%02d ---\n", t.tm_year + 1900,
            t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
    fprintf(pc_log_stream, "exe: %s\n", own_module());
    fflush(pc_log_stream);
}

// Crash reports: signal, fault address and an unwound stack as module+offset
// (`llvm-addr2line -f -C -e libscooby.so <offset>` names it). Best effort: it
// runs in the signal handler, on its own stack.
struct PcUnwind
{
    FILE* o;
    int n;
};

static void log_frame(FILE* o, uintptr_t addr)
{
    Dl_info di;
    if (addr && dladdr((void*)addr, &di) && di.dli_fname)
    {
        const char* file = strrchr(di.dli_fname, '/');
        fprintf(o, "  %016llx  %s+0x%llx", (unsigned long long)addr, file ? file + 1 : di.dli_fname,
                (unsigned long long)(addr - (uintptr_t)di.dli_fbase));
        if (di.dli_sname)
            fprintf(o, "  (%s)", di.dli_sname);
        fputc('\n', o);
    }
    else
    {
        fprintf(o, "  %016llx\n", (unsigned long long)addr);
    }
}

static _Unwind_Reason_Code unwind_frame(struct _Unwind_Context* ctx, void* arg)
{
    PcUnwind* u = (PcUnwind*)arg;
    uintptr_t ip = (uintptr_t)_Unwind_GetIP(ctx);
    if (ip)
    {
        log_frame(u->o, ip);
    }
    return ++u->n < 48 ? _URC_NO_REASON : _URC_END_OF_STACK;
}

static const char* signal_name(int sig)
{
    switch (sig)
    {
    case SIGSEGV: return "segmentation fault";
    case SIGBUS: return "bus error";
    case SIGFPE: return "floating-point exception";
    case SIGILL: return "illegal instruction";
    case SIGABRT: return "abort";
    case SIGTRAP: return "trap";
    default: return "unknown";
    }
}

static void crash_signal(int sig, siginfo_t* si, void* uc)
{
    static volatile sig_atomic_t inCrash;
    if (!inCrash)
    {
        inCrash = 1;
        time_t now = time(NULL);
        struct tm t;
        localtime_r(&now, &t);
        char path[1200];
        snprintf(path, sizeof(path), "%s/crash-%04d%02d%02d-%02d%02d%02d.log", log_directory(), t.tm_year + 1900,
                 t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
        if (pc_log_stream)
        {
            fflush(pc_log_stream);
        }
        FILE* f = fopen(path, "w");
        FILE* outs[2] = { stderr, f };
        uintptr_t pc = 0;
#if defined(__aarch64__)
        pc = (uintptr_t)((ucontext_t*)uc)->uc_mcontext.pc;
#elif defined(__x86_64__)
        pc = (uintptr_t)((ucontext_t*)uc)->uc_mcontext.gregs[REG_RIP];
#endif
        for (FILE* o : outs)
        {
            if (!o)
                continue;
            fprintf(o, "Project: Mystery Machine crashed %04d-%02d-%02d %02d:%02d:%02d\n", t.tm_year + 1900,
                    t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec);
            fprintf(o, "signal %d (%s) code %d at %016llx, address %016llx\n", sig, signal_name(sig),
                    si ? si->si_code : 0, (unsigned long long)pc,
                    (unsigned long long)(uintptr_t)(si ? si->si_addr : 0));
            log_frame(o, pc);
#if defined(__aarch64__)
            const mcontext_t& m = ((ucontext_t*)uc)->uc_mcontext;
            fprintf(o, "registers: x0 %016llx x1 %016llx x2 %016llx x3 %016llx\n", (unsigned long long)m.regs[0],
                    (unsigned long long)m.regs[1], (unsigned long long)m.regs[2], (unsigned long long)m.regs[3]);
            fprintf(o, "           fp %016llx lr %016llx sp %016llx\n", (unsigned long long)m.regs[29],
                    (unsigned long long)m.regs[30], (unsigned long long)m.sp);
#endif
            fprintf(o, "session log: %s/scooby.log\n", log_directory());
            fprintf(o, "stack:\n");
            PcUnwind u = { o, 0 };
            _Unwind_Backtrace(unwind_frame, &u);
        }
        if (f)
        {
            fclose(f);
        }
    }
    // Chain to the default action (Android's debuggerd writes its tombstone).
    signal(sig, SIG_DFL);
    raise(sig);
}

static void install_crash_handler()
{
    static char altstack[64 * 1024];
    stack_t ss;
    memset(&ss, 0, sizeof(ss));
    ss.ss_sp = altstack;
    ss.ss_size = sizeof(altstack);
    sigaltstack(&ss, NULL);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crash_signal;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&sa.sa_mask);
    const int sigs[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT, SIGTRAP };
    for (int s : sigs)
    {
        sigaction(s, &sa, NULL);
    }
}
#endif // _WIN32

extern "C" const char* pc_base_path()
{
    static char* base;
    if (!base)
    {
#ifdef __ANDROID__
        // SDL2 has no base path on Android: the storage root (adb push target).
        base = SDL_strdup(pc_android_base_path());
#else
        base = SDL_GetBasePath();
#endif
        if (!base)
        {
            base = SDL_strdup("");
        }
    }
    return base;
}

extern "C" void pc_mkdir(const char* path)
{
#ifdef _WIN32
    CreateDirectoryA(path, NULL);
#else
    mkdir(path, 0775);
#endif
}

extern "C" void pc_thread_start(void (*fn)(void), const char* name)
{
    std::thread(fn).detach();
}

extern "C" unsigned long long pc_perf_counter() { return SDL_GetPerformanceCounter(); }
extern "C" double pc_perf_seconds(unsigned long long t) { return (double)t / SDL_GetPerformanceFrequency(); }

extern "C" unsigned int pc_ticks_ms()
{
    return SDL_GetTicks();
}

extern "C" void pc_exit(int code)
{
    SDL_Quit();
    if (pc_log_stream)
    {
        fclose(pc_log_stream);
        pc_log_stream = NULL;
    }
    exit(code);
}

bool pc_debug_menu_event(const SDL_Event& e);


// Window/system events; called once per presented frame.
void pc_events_pump()
{
    pc_achievements_frame();
    pc_debug_menu_frame();
    pc_debug_hooks_frame();
    // PC_FPTRAP=N: trap invalid FP operations from the Nth presented frame on.
    static int frame, trapAt = getenv("PC_FPTRAP") ? atoi(getenv("PC_FPTRAP")) : -1;
    if (++frame == trapAt)
    {
        pc_fptrap();
    }
    SDL_Event e;
    while (SDL_PollEvent(&e))
    {
        if (e.type == SDL_QUIT)
        {
            SDL_Quit();
            exit(0);
        }
        if (pc_debug_menu_event(e))
        {
            continue;
        }
        // Alt+Enter or F11 toggles borderless fullscreen.
        if (e.type == SDL_KEYDOWN && !e.key.repeat &&
            (e.key.keysym.sym == SDLK_F11 || (e.key.keysym.sym == SDLK_RETURN && (e.key.keysym.mod & KMOD_ALT))))
        {
            SDL_Window* w = SDL_GetWindowFromID(e.key.windowID);
            if (w)
            {
                bool full = (SDL_GetWindowFlags(w) & SDL_WINDOW_FULLSCREEN_DESKTOP) != 0;
                SDL_SetWindowFullscreen(w, full ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
            }
        }
    }
}

#ifdef _WIN32
// Logs each code address that performs an invalid x87 operation (NaN creation
// or a stack overflow), once, then lets execution continue.
static LONG CALLBACK fp_trap_handler(EXCEPTION_POINTERS* ep)
{
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_FLT_INVALID_OPERATION && code != EXCEPTION_FLT_STACK_CHECK)
    {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    CONTEXT* c = ep->ContextRecord;
    static pc_word seen[256];
    static int nseen;
    // Report addresses relative to the default image base so addr2line works.
    pc_word ip =
        (pc_word)PC_FP_SAVE(c).ErrorOffset - (pc_word)(uintptr_t)GetModuleHandleA(NULL) + PC_IMAGE_BASE;
    int known = 0;
    for (int i = 0; i < nseen; i++)
    {
        known |= seen[i] == ip;
    }
    if (!known && nseen < 256)
    {
        seen[nseen++] = ip;
        fprintf(stderr, "[fptrap] %s at 0x" PC_WORD_FMT " (status 0x%04lx top %lu)\n",
                code == EXCEPTION_FLT_STACK_CHECK ? "stack fault" : "invalid op", ip,
                PC_FP_SAVE(c).StatusWord & 0xffffu, (PC_FP_SAVE(c).StatusWord >> 11) & 7);
    }
    PC_FP_SAVE(c).StatusWord &= ~0x80ffu; // clear exception flags, ES and B
    return EXCEPTION_CONTINUE_EXECUTION;
}

// Debug: trap invalid floating-point operations on this thread.
extern "C" void pc_fptrap()
{
    static bool installed;
    if (!installed)
    {
        installed = true;
        AddVectoredExceptionHandler(1, fp_trap_handler);
    }
    _clearfp();
    _controlfp(_controlfp(0, 0) & ~_EM_INVALID, _MCW_EM);
}
#else
// x87 exception trapping is a Windows/x86 debug aid; arm64 has no FP traps.
extern "C" void pc_fptrap()
{
    static bool told;
    if (!told)
    {
        told = true;
        fprintf(stderr, "[fptrap] not available on this platform\n");
    }
}
#endif

#ifdef __ANDROID__
// Android: SDL's Java half (SDLActivity, android/app) loads libscooby.so and
// calls SDL_main on its own JNI-attached thread.
extern "C" __attribute__((visibility("default"))) int SDL_main(int argc, char** argv)
#else
int main(int argc, char** argv)
#endif
{
    // --vr: VR mode (opt-in; [vr] enabled = 1 does the same).
    for (int i = 1; i < argc; i++)
    {
        if (!strcmp(argv[i], "--vr"))
        {
            pc_vr_request(1);
        }
        else if (!strcmp(argv[i], "--flat"))
        {
            pc_vr_request(0); // scooby_vr.exe without VR
        }
    }
#ifdef __ANDROID__
    // Storage root, logcat, questvr's qvr_android_init_ex (platform_android.cpp).
    pc_android_init();
#endif
    pc_log_init();
    // Recomp Achievements: opens the launcher's channel if there is one.
    pc_achievements_init();
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_EVENTS | SDL_INIT_TIMER) != 0)
    {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    setvbuf(stderr, NULL, _IONBF, 0);
#ifdef _WIN32
    SetUnhandledExceptionFilter(crash_handler);
#else
    install_crash_handler();
#endif
    pc_map_gc_memory();
    scooby_main();
    SDL_Quit();
    if (pc_log_stream)
    {
        fclose(pc_log_stream);
        pc_log_stream = NULL;
    }
    return 0;
}
