// abort(), exit() and raise() (-Wl,--wrap in cmake/vita.cmake). newlib ends the process through _exit, which leaves no core
// dump, so an assert, std::terminate or a failed allocation would look like the game vanishing. Here the caller goes
// to the log and the process faults instead, so tools/vita.ps1 crash shows where it was.
#include "port.h"
#include "hostapi.h"

static void __attribute__((noreturn)) die(const char *what, int status, void *caller) {
    port_log("%s(%d) called from %p", what, status, caller);
    hapi_log_flush();
    for (;;) *(volatile int *) 0 = status;
}

void __wrap_abort(void) { die("abort", 0, __builtin_return_address(0)); }
void __wrap_exit(int status) { die("exit", status, __builtin_return_address(0)); }
void __wrap__exit(int status) { die("_exit", status, __builtin_return_address(0)); }
// newlib's raise, whose default action for most signals is _kill_r: the process ends at once. The game's MSL
// floating-point dispatcher (func_0206de14) raises 2 when an exception has no handler.
int __wrap_raise(int sig) { die("raise", sig, __builtin_return_address(0)); }
