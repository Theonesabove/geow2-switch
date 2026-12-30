// The Switch (libnx) side of the port: the app folder on the SD card,
// env.txt, the logs, thread stacks, crash backtraces, focus and pads.
#include <SDL2/SDL.h>
#include <pthread.h>
#include <switch.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unwind.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>

#include "app/platform.h"

extern "C" char __start__;  // the program's first byte: crash offsets are from here (nm/addr2line on the .elf)

namespace {

// log.txt: SDL_Log's lines, buffered (a write to the SD card per line made
// booting many times slower in sotc-nx), written out every 2 s (an SD
// write can hold the game up; every 250 ms made it stutter), past 32 KB
// and at the end. err.txt: stderr (Mesa, libnx); out.txt: stdout
// (--perf's reports).
FILE* g_log = nullptr;
std::recursive_mutex g_log_mutex;
uint64_t g_last_flush = 0;

void flush_log() {
  std::lock_guard lock(g_log_mutex);
  if (g_log) std::fflush(g_log);
  std::fflush(stdout);
  std::fflush(stderr);
  g_last_flush = armGetSystemTick();
}

void log_line(const char* fmt, ...) {
  std::lock_guard lock(g_log_mutex);
  if (!g_log) return;
  va_list a;
  va_start(a, fmt);
  std::vfprintf(g_log, fmt, a);
  va_end(a);
  std::fputc('\n', g_log);
}

void sdl_log(void*, int, SDL_LogPriority, const char* message) { log_line("%s", message); }

_Unwind_Reason_Code frame_pc(_Unwind_Context* c, void* depth) {
  const uintptr_t pc = _Unwind_GetIP(c);
  if (pc) log_line("  #%d  .elf+0x%lx", (*static_cast<int*>(depth))++, pc - uintptr_t(&__start__));
  return *static_cast<int*>(depth) < 48 ? _URC_NO_REASON : _URC_END_OF_STACK;
}

void backtrace(const char* why) {
  log_line("%s; backtrace (offsets into geow2.elf):", why);
  int depth = 0;
  _Unwind_Backtrace(frame_pc, &depth);
}

[[noreturn]] void on_terminate() {
  const char* what = "unknown";
  try {
    if (std::exception_ptr e = std::current_exception()) std::rethrow_exception(e);
    what = "std::terminate without an exception";
  } catch (const std::exception& e) {
    what = e.what();
  } catch (...) {
  }
  log_line("FATAL: %s", what);
  backtrace("terminate");
  flush_log();
  std::abort();
}

void log_memory(const char* when) {
  u64 total = 0, used = 0;
  svcGetInfo(&total, InfoType_TotalMemorySize, CUR_PROCESS_HANDLE, 0);
  svcGetInfo(&used, InfoType_UsedMemorySize, CUR_PROCESS_HANDLE, 0);
  log_line("memory %s: %lu of %lu MB used%s", when, used >> 20, total >> 20,
           total < (1ull << 30) ? " (applet mode: launch through a game, holding R)" : "");
}

// Before any other static initialiser: the app folder as the working
// directory (data/, profile/ and the logs live there), env.txt's
// KEY=VALUE lines as environment variables, then the logs.
__attribute__((constructor(101))) void switch_init() {
  mkdir("sdmc:/switch", 0777);
  mkdir("sdmc:/switch/geow2", 0777);
  chdir("sdmc:/switch/geow2");
  if (FILE* env = std::fopen("env.txt", "r")) {
    char line[512];
    while (std::fgets(line, sizeof(line), env)) {
      line[std::strcspn(line, "\r\n")] = 0;
      if (line[0] == '#') continue;
      if (char* eq = std::strchr(line, '=')) {
        *eq = 0;
        setenv(line, eq + 1, 1);
      }
    }
    std::fclose(env);
  }
  g_log = std::fopen("log.txt", "w");
  if (g_log) std::setvbuf(g_log, nullptr, _IOFBF, 32768);
  std::freopen("err.txt", "w", stderr);
  std::setvbuf(stderr, nullptr, _IOLBF, 4096);
  // Its own file: the SD card's file system opens a file for writing once.
  std::freopen("out.txt", "w", stdout);
  SDL_LogSetOutputFunction(sdl_log, nullptr);
  std::set_terminate(on_terminate);
  std::atexit(flush_log);
  log_line("geow2 for Nintendo Switch");
  log_memory("at start");
}

}  // namespace

// libnx has no thread detach (std::thread::detach fails with ENOSYS): a
// thread's resources stay until the program ends, which nothing here minds.
extern "C" int __syscall_thread_detach(struct __pthread_t*) { return 0; }

// Threads (-Wl,--wrap=pthread_create): libnx gives them 128 KB of stack
// and starts them on the game's core, where a thread of higher priority
// (SDL's audio thread, which runs the whole mixer) holds the game up for
// as long as it runs: libnx does not time-slice. At least 1 MB of stack,
// and each new thread on core 1 or 2 in turn (GEOW2_CORES=0: left on the
// game's core).
namespace {

struct Start {
  void* (*fn)(void*);
  void* arg;
  int core;
};

void* start_on_core(void* p) {
  const Start s = *static_cast<Start*>(p);
  delete static_cast<Start*>(p);
  if (s.core >= 0) svcSetThreadCoreMask(CUR_THREAD_HANDLE, s.core, 1u << s.core);
  return s.fn(s.arg);
}

}  // namespace

extern "C" int __real_pthread_create(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
extern "C" int __wrap_pthread_create(pthread_t* t, const pthread_attr_t* attr, void* (*fn)(void*), void* arg) {
  pthread_attr_t a;
  if (attr) a = *attr;
  else pthread_attr_init(&a);
  size_t stack = 0;
  pthread_attr_getstacksize(&a, &stack);
  if (stack < (1u << 20)) pthread_attr_setstacksize(&a, 1u << 20);
  static int next = 0;
  const char* cores = std::getenv("GEOW2_CORES");
  const int core = cores && std::atoi(cores) == 0 ? -1 : 1 + (next++ % 2);
  auto* s = new Start{fn, arg, core};
  const int rc = __real_pthread_create(t, &a, start_on_core, s);
  if (rc != 0) delete s;
  else log_line("thread started%s%d", core >= 0 ? " on core " : " on the game's core", core >= 0 ? core : 0);
  return rc;
}

namespace geow2::platform {

void frame() {
  if (armGetSystemTick() - g_last_flush > armGetSystemTickFreq() * 2) flush_log();
  static int frames = 0;
  if (++frames == 600) log_memory("after 10 s");
}

bool focused() { return appletGetFocusState() == AppletFocusState_InFocus; }

bool docked() { return appletGetOperationMode() == AppletOperationMode_Console; }

const char* system_language() {
  // SDL2 has no locale list on the Switch; the settings service has it.
  static char code[3] = {};
  u64 lang = 0;
  if (R_SUCCEEDED(setInitialize())) {
    if (R_SUCCEEDED(setGetSystemLanguage(&lang))) std::memcpy(code, &lang, 2);  // "en-US" etc.: the first two
    setExit();
  }
  return code[0] ? code : nullptr;
}

bool pad_live(int index) {
  // Player 1 is also the console in handheld mode.
  if (index == 0) return true;
  return hidGetNpadStyleSet(HidNpadIdType(HidNpadIdType_No1 + index)) != 0;
}

}  // namespace geow2::platform
