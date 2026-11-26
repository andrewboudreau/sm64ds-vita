// NitroSDK OS for SM64DS on the host: context switches, interrupts, ticks, alarms, VBlank, arenas.
// Adapted from mkds-vita's platform/os.c (MIT) to SM64DS's older SDK (include/nitro/os/...).
//
// Threads. The decomp's own scheduler (src/engine/os/OS_Thread.cpp) decides which OSThread runs.
// This file only replaces the three assembly primitives it switches with. Each OSContext gets a
// host thread, and exactly one host thread runs game code at a time, so the game sees the DS's
// single CPU:
//   OS_InitContext  records the entry point (the thread starts on its first load);
//   OS_SaveContext  returns 0 ("saved", never "resumed");
//   OS_LoadContext  hands the CPU to the target's host thread and blocks until the caller's own
//                   context is loaded again. Returning from it is the DS's "resumed" path:
//                   OS_RescheduleThread ends right after its OS_LoadContext call.
//
// Interrupts. Sources (VBlank, alarms, deferred completions) are delivered at safe points: when
// interrupts are re-enabled, in OS_Halt (the idle thread's loop), and in spin waits. The handler
// dispatch is OS_IrqHandler's (IRQHandler.cpp): IE & IF, lowest bit first, through OS_IRQTable,
// then OS_IrqHandler_ThreadSwitch's wake-up of OSi_IrqThreadQueue and the reschedule.
//
// Ticks and alarms run on host time, not on emulated timers 0 and 1: the decomp's OS_Tick.cpp and
// OS_Alarm.cpp are replaced (port/replaced.txt).
#include "port.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "hostapi.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
typedef int64_t s64;

// ------------------------------------------------------------------------------------------------ SDK layouts
// From include/nitro/os/{context,thread,alarm}.h. Checked below with the decomp's offsets.
typedef struct OSContext {
    u32 cpsr;
    u32 r[13];
    u32 sp;
    u32 lr;
    u32 pc_plus4;
    u32 sp_svc;
    u8 cp_context[0x1c];
} OSContext;
typedef struct OSThread {
    OSContext context;
    s32 state;
    struct OSThread *next;
    u32 id;
    u32 priority;
    void *profiler;
    void *mutex;
    void *mutexQueue[2];
    u32 stackTop;
    u32 stackBottom;
    u32 stackWarningOffset;
    u16 joinQueue;
} OSThread;
typedef struct OSThreadInfo {
    u16 isNeedRescheduling;
    u16 max_entry;
    u16 irqDepth;
    u16 padding;
    OSThread *current;
    OSThread *list;
    void (*switchCallback)(OSThread *, OSThread *);
    OSThread *entry[16];
} OSThreadInfo;
_Static_assert(sizeof(OSContext) == 0x64, "OSContext");
_Static_assert(__builtin_offsetof(OSThread, joinQueue) == 0x90, "OSThread");
_Static_assert(sizeof(OSThreadInfo) == 0x54, "OSThreadInfo");

#define OS_THREAD_STATE_WAITING 0
#define OS_THREAD_STATE_READY 1
#define OS_THREAD_STATE_TERMINATED 2

typedef void (*OSAlarmHandler)(void *);
typedef struct OSAlarm {
    OSAlarmHandler handler;
    void *arg;
    u32 tag;
    u64 fire;
    struct OSAlarm *prev;
    struct OSAlarm *next;
    u64 period;
    u64 start;
} __attribute__((packed, aligned(4))) OSAlarm;
_Static_assert(__builtin_offsetof(OSAlarm, prev) == 0x14 && sizeof(OSAlarm) == 0x2c, "OSAlarm");

extern OSThreadInfo OSi_ThreadInfo;
extern OSThread OSi_LauncherThread;
extern u32 OSi_IsThreadInitialized;
extern u16 OSi_IrqThreadQueue;
extern void (*OS_IRQTable[])(void);
void OS_RescheduleThread(void);
void OS_ExitThread(void);

#define SYSTEM_WORK_VBLANK_COUNT (*(volatile u32 *) DS_PTR(0x027ffc3c))

volatile bool g_quit;
volatile bool g_paused; // the app is in the background: the game stops at its next wait
uint32_t g_vblank_rate_mhz = 59826;

// ------------------------------------------------------------------------------------------------ logging
void port_log(const char *fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    hapi_log(line);
}

void port_fatal(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    port_log("FATAL: %s", buf);
    hapi_abort();
}

// ------------------------------------------------------------------------------------------------ time
uint64_t port_now_ns(void) { return hapi_now_ns(); }

// OS ticks run at the bus clock / 64 (33.513982 MHz / 64).
#define TICK_HZ 523655.96875
static uint64_t s_tick_origin_ns;
static uint64_t s_virtual_ns; // g_vblank_rate_mhz == 0 (tests): time moves only when every thread waits
static uint64_t os_time_ns(void) { return g_vblank_rate_mhz ? port_now_ns() - s_tick_origin_ns : s_virtual_ns; }
static uint64_t ns_to_ticks(uint64_t ns) { return (uint64_t) ((double) ns * (TICK_HZ / 1e9)); }
static uint64_t ticks_to_ns(uint64_t ticks) { return (uint64_t) ceil((double) ticks * (1e9 / TICK_HZ)) + 1; }

static u16 s_tick_initialized;
void OS_InitTick(void) { s_tick_initialized = 1; }
s64 OS_GetTick(void) { return (s64) ns_to_ticks(os_time_ns()); }
int OS_GetTickLo(void) { return (int) (OS_GetTick() & 0xffff); }
void OSi_CountUpTick(void) {}

// ------------------------------------------------------------------------------------------------ host threads
typedef struct HostThread {
    OSContext *ctx;
    void *run; // semaphore, posted when this context is loaded
    bool started;
} HostThread;

#define MAX_THREADS 64
static HostThread s_threads[MAX_THREADS];
static void *s_threads_lock;
#define t_self ((HostThread *) hapi_tls_get())

static volatile u32 s_irq_disabled; // the CPSR I bit of the running game code
static bool s_in_irq;

static HostThread *host_of(OSContext *ctx, bool fresh) {
    if (!s_threads_lock) s_threads_lock = hapi_mutex_new();
    hapi_mutex_lock(s_threads_lock);
    HostThread *slot = NULL;
    for (int i = 0; i < MAX_THREADS && !slot; i++) {
        if (s_threads[i].ctx == ctx) slot = &s_threads[i];
    }
    if (slot && fresh && slot->started) {
        slot->ctx = NULL; // a re-created thread: the old host thread is gone or parked forever
        slot = NULL;
    }
    if (!slot) {
        for (int i = 0; i < MAX_THREADS && !slot; i++) {
            if (!s_threads[i].ctx) slot = &s_threads[i];
        }
        if (!slot) port_fatal("os: more than %d threads", MAX_THREADS);
        slot->ctx = ctx;
        slot->started = false;
        slot->run = hapi_sem_new(); // never shared with a parked host thread
    }
    hapi_mutex_unlock(s_threads_lock);
    return slot;
}

static void host_thread_main(void *p) {
    HostThread *self = p;
    hapi_tls_set(self);
    hapi_sem_wait(self->run);
    s_irq_disabled = 0; // OS_InitContext's CPSR: system mode, interrupts enabled
    OSContext *ctx = self->ctx;
    ((void (*)(void *)) (uintptr_t) ctx->pc_plus4)((void *) (uintptr_t) ctx->r[0]);
    ((void (*)(void)) (uintptr_t) ctx->lr)(); // OS_ExitThread
    port_fatal("os: thread returned from its exit");
}

void OS_InitContext(OSContext *ctx, u32 func, u32 sp) {
    memset(ctx, 0, sizeof(*ctx));
    ctx->cpsr = 0x1f;
    ctx->pc_plus4 = func; // the entry point; the DS stores it + 4
    ctx->sp = sp;
    host_of(ctx, true);
}

int OS_SaveContext(OSContext *ctx) {
    (void) ctx;
    return 0;
}

void OS_LoadContext(OSContext *ctx) {
    HostThread *self = t_self;
    HostThread *next = host_of(ctx, false);
    if (next == self) return;
    u32 saved_irq = s_irq_disabled; // the I bit is part of each thread's context
    if (!next->started) {
        next->started = true;
        hapi_thread_start(host_thread_main, next);
    }
    hapi_sem_post(next->run);
    if (self && ((OSThread *) self->ctx)->state == OS_THREAD_STATE_TERMINATED) {
        hapi_mutex_lock(s_threads_lock);
        self->ctx = NULL; // the slot can be reused
        hapi_mutex_unlock(s_threads_lock);
        hapi_thread_exit();
    }
    hapi_sem_wait(self->run);
    s_irq_disabled = saved_irq;
}

// ------------------------------------------------------------------------------------------------ interrupts
bool port_os_in_irq(void) { return s_in_irq; }

static void os_poll(void);

u32 OS_DisableInterrupts(void) {
    u32 prev = s_irq_disabled;
    s_irq_disabled = 0x80;
    return prev;
}
u32 OS_EnableInterrupts(void) {
    u32 prev = s_irq_disabled;
    s_irq_disabled = 0;
    os_poll();
    return prev;
}
u32 OS_RestoreInterrupts(u32 state) {
    u32 prev = s_irq_disabled;
    s_irq_disabled = state & 0x80;
    if (!s_irq_disabled) os_poll();
    return prev;
}
u32 OS_DisableInterrupts_IrqAndFiq(void) { return OS_DisableInterrupts(); }
u32 OS_RestoreInterrupts_IrqAndFiq(u32 state) { return OS_RestoreInterrupts(state); }

// 0x12 is IRQ mode, 0x1f system mode. OS_RescheduleThread defers its switch in IRQ mode.
u32 OS_GetProcMode(void) { return s_in_irq ? 0x12 : 0x1f; }

static void enter_irq(bool *was) {
    *was = s_in_irq;
    s_in_irq = true;
}
static void leave_irq(bool was) { s_in_irq = was; }

// For a device that interrupts the game right away (port/sdk/arm7.c): whether an interrupt would be taken now
// (interrupts on, IME on, not already in a handler), and the handler bracket to run it in.
bool port_os_irq_ready(void) { return !s_irq_disabled && !s_in_irq && (IO16(0x208) & 1) && OSi_IsThreadInitialized; }
bool port_os_enter_irq(void) {
    bool was;
    enter_irq(&was);
    return was;
}
void port_os_leave_irq(bool was) {
    leave_irq(was);
    if (!was) os_poll();
}

// OS_IrqHandler and OS_IrqHandler_ThreadSwitch for the flags in mask. The switch itself happens
// at the safe point that delivered the interrupt (os_poll, OS_Halt).
void port_os_raise_irq(uint32_t mask) {
    IO32(0x214) |= mask; // IF
    if (!(IO16(0x208) & 1)) return; // IME off: stays pending
    bool was;
    enter_irq(&was);
    u32 pending;
    while ((pending = IO32(0x214) & IO32(0x210)) != 0) {
        int bit = __builtin_ctz(pending); // the lowest set bit has priority
        IO32(0x214) &= ~(1u << bit);
        if (bit < 22 && OS_IRQTable[bit]) OS_IRQTable[bit]();
        u16 waiting = OSi_IrqThreadQueue;
        if (waiting) {
            OSi_IrqThreadQueue = 0;
            OSi_ThreadInfo.isNeedRescheduling = 1;
            for (OSThread *t = OSi_ThreadInfo.list; t; t = t->next) {
                if (waiting & (1u << t->id)) t->state = OS_THREAD_STATE_READY;
            }
        }
    }
    leave_irq(was);
}

void OS_IrqHandler(void) { port_os_raise_irq(0); }

// ------------------------------------------------------------------------------------------------ alarms
static OSAlarm *s_alarms; // ordered by fire
static u16 s_alarm_initialized;

void OS_InitAlarm(void) {
    if (!s_alarm_initialized) {
        s_alarm_initialized = 1;
        s_alarms = NULL;
    }
}
int OS_IsAlarmAvailable(void) { return s_alarm_initialized; }
void OS_CreateAlarm(OSAlarm *alarm) {
    alarm->handler = NULL;
    alarm->tag = 0;
}

static void alarm_insert(OSAlarm *alarm) {
    OSAlarm **link = &s_alarms, *prev = NULL;
    while (*link && (*link)->fire <= alarm->fire) {
        prev = *link;
        link = &(*link)->next;
    }
    alarm->next = *link;
    alarm->prev = prev;
    if (*link) (*link)->prev = alarm;
    *link = alarm;
}

static void alarm_unlink(OSAlarm *alarm) {
    if (alarm->prev) {
        alarm->prev->next = alarm->next;
    } else if (s_alarms == alarm) {
        s_alarms = alarm->next;
    }
    if (alarm->next) alarm->next->prev = alarm->prev;
    alarm->prev = alarm->next = NULL;
}

void OSi_InsertAlarm(OSAlarm *alarm, u64 fire) {
    alarm->fire = fire;
    alarm_insert(alarm);
}

void OS_SetAlarm(OSAlarm *alarm, long long tick, OSAlarmHandler handler, void *arg) {
    if (!alarm || alarm->handler) port_fatal("OS_SetAlarm: alarm %p already armed", (void *) alarm);
    alarm->period = 0;
    alarm->handler = handler;
    alarm->arg = arg;
    OSi_InsertAlarm(alarm, (u64) OS_GetTick() + (u64) tick);
}

void OS_SetPeriodicAlarm(OSAlarm *alarm, u64 start, u64 period, OSAlarmHandler handler, void *arg) {
    alarm->handler = handler;
    alarm->arg = arg;
    alarm->period = period;
    alarm->start = start;
    u64 now = (u64) OS_GetTick(), fire = start;
    if (fire < now && period) fire += ((now - fire) / period + 1) * period;
    OSi_InsertAlarm(alarm, fire);
}

void OS_CancelAlarm(OSAlarm *alarm) {
    if (!alarm->handler) return;
    alarm_unlink(alarm);
    alarm->handler = NULL;
    alarm->period = 0;
}

// The DS's timer 1 path (OSi_SetTimer, OSi_AlarmHandler, OSi_ArrangeTimer) is not used.
void OSi_SetTimer(OSAlarm *alarm) { (void) alarm; }
void OSi_ArrangeTimer(void) {}
void OSi_AlarmHandler(void *arg) { (void) arg; }

static void run_due_alarms(u64 now) {
    while (s_alarms && s_alarms->fire <= now) {
        OSAlarm *alarm = s_alarms;
        alarm_unlink(alarm);
        OSAlarmHandler handler = alarm->handler;
        void *arg = alarm->arg;
        if (alarm->period) {
            alarm->fire += alarm->period;
            alarm_insert(alarm);
        } else {
            alarm->handler = NULL;
        }
        bool was;
        enter_irq(&was); // timer 1 interrupt on the DS
        handler(arg);
        leave_irq(was);
    }
}

// ------------------------------------------------------------------------------------------------ deferred calls
typedef struct Deferred {
    void (*fn)(void *);
    void *arg;
} Deferred;
static Deferred s_deferred[64];
static int s_deferred_count;

void port_os_defer(void (*fn)(void *), void *arg) {
    if (s_deferred_count == 64) port_fatal("os: deferred queue full");
    s_deferred[s_deferred_count].fn = fn;
    s_deferred[s_deferred_count].arg = arg;
    s_deferred_count++;
}

static bool run_deferred(void) {
    if (!s_deferred_count) return false;
    Deferred list[64];
    int n = s_deferred_count;
    memcpy(list, s_deferred, sizeof(Deferred) * n);
    s_deferred_count = 0;
    bool was;
    enter_irq(&was);
    for (int i = 0; i < n; i++) list[i].fn(list[i].arg);
    leave_irq(was);
    return true;
}

// ------------------------------------------------------------------------------------------------ VBlank pacing
uint64_t g_frame_count;
static uint64_t s_next_vblank_ns;
static uint64_t s_last_vblank_abs_ns;
static int64_t s_vblank_shift_request;

static uint64_t vblank_period_ns(void) { return 1000000000000ull / (g_vblank_rate_mhz ? g_vblank_rate_mhz : 59826); }
uint64_t port_os_last_vblank_abs_ns(void) { return __atomic_load_n(&s_last_vblank_abs_ns, __ATOMIC_ACQUIRE); }
void port_os_request_vblank_shift(int64_t ns) { __atomic_fetch_add(&s_vblank_shift_request, ns, __ATOMIC_RELAXED); }

void (*g_port_vblank_hook)(void); // tests

static void do_vblank(void) {
    __atomic_store_n(&s_last_vblank_abs_ns, port_now_ns(), __ATOMIC_RELEASE);
    if (g_port_vblank_hook) g_port_vblank_hook();
    port_frame_vblank();
    g_frame_count++;
    SYSTEM_WORK_VBLANK_COUNT++;
    if (IO16(0x004) & 0x0008) port_os_raise_irq(1); // DISPSTAT: VBlank IRQ enabled
}

// Runs every event that is due. Returns true when something ran.
static bool run_events(void) {
    bool ran = run_deferred();
    if (s_alarms) {
        u64 now = (u64) OS_GetTick();
        if (s_alarms->fire <= now) {
            run_due_alarms(now);
            ran = true;
        }
    }
    int64_t shift = __atomic_exchange_n(&s_vblank_shift_request, 0, __ATOMIC_RELAXED);
    if (shift && g_vblank_rate_mhz) s_next_vblank_ns += (uint64_t) shift;
    uint64_t now_ns = os_time_ns();
    if (now_ns >= s_next_vblank_ns) {
        s_next_vblank_ns += vblank_period_ns();
        if (now_ns > s_next_vblank_ns + vblank_period_ns() * 4) {
            s_next_vblank_ns = now_ns + vblank_period_ns(); // fell far behind: resynchronise
        }
        do_vblank();
        ran = true;
    }
    return ran;
}

// Sleeps until the next event.
static void wait_for_event(void) {
    uint64_t wake = s_next_vblank_ns;
    if (s_alarms) {
        uint64_t alarm_ns = ticks_to_ns(s_alarms->fire);
        if (alarm_ns < wake) wake = alarm_ns;
    }
    if (!g_vblank_rate_mhz) {
        if (wake > s_virtual_ns) s_virtual_ns = wake;
        return;
    }
    uint64_t now = os_time_ns();
    if (wake > now) hapi_sleep_ns(wake - now);
}

static void reschedule_if_needed(void) {
    if (OSi_ThreadInfo.isNeedRescheduling) {
        OSi_ThreadInfo.isNeedRescheduling = 0;
        OS_RescheduleThread();
    }
}

// Safe point: deliver due interrupts and switch if one of them readied a higher-priority thread.
static void os_poll(void) {
    if (s_irq_disabled || s_in_irq || !OSi_IsThreadInitialized) return;
    if (run_events()) reschedule_if_needed();
}
void port_os_poll(void) { os_poll(); }

// The idle thread's loop body (OSi_IdleThreadProc): wait for the next interrupt and take it.
void OS_Halt(void) {
    if (g_quit) hapi_thread_exit();
    while (g_paused && !g_quit) hapi_sleep_ns(20000000);
    if (!run_events()) {
        wait_for_event();
        run_events();
    }
    reschedule_if_needed();
}

void OS_SpinWait(u32 cycles) {
    (void) cycles;
    os_poll();
}

// Starts the game on the calling host thread, which becomes the launcher thread's.
void port_os_run(void (*entry)(void)) {
    if (!s_tick_origin_ns) s_tick_origin_ns = port_now_ns();
    s_next_vblank_ns = os_time_ns() + vblank_period_ns();
    HostThread *self = host_of(&OSi_LauncherThread.context, false);
    self->started = true;
    hapi_tls_set(self);
    entry();
}

// ------------------------------------------------------------------------------------------------ arenas
// The game's fixed DS bounds (OS_Arena.cpp), as native addresses in the platform's blocks.
enum { ARENA_MAIN = 0, ARENA_MAINEX = 2, ARENA_ITCM = 3, ARENA_DTCM = 4, ARENA_SHARED = 5, ARENA_WRAM_MAIN = 6 };
unsigned int OS_GetInitArenaLo(int id) {
    switch (id) {
    case ARENA_MAIN: return (u32) (uintptr_t) DS_PTR(0x0214eaa0);
    case ARENA_ITCM: return (u32) (uintptr_t) DS_PTR(0x01ffdf40);
    case ARENA_DTCM: return (u32) (uintptr_t) DS_PTR(0x023c0020);
    case ARENA_SHARED: return (u32) (uintptr_t) DS_PTR(0x027ff000);
    default: return 0;
    }
}
unsigned int OS_GetInitArenaHi(int id) {
    switch (id) {
    case ARENA_MAIN: return (u32) (uintptr_t) DS_PTR(0x023c0000);
    case ARENA_ITCM: return (u32) (uintptr_t) DS_PTR(0x02000000 - 1) + 1;
    case ARENA_DTCM: return (u32) (uintptr_t) DS_PTR(0x023c0020); // SDK_SYS_STACKSIZE 0: empty
    case ARENA_SHARED: return (u32) (uintptr_t) DS_PTR(0x027ff800);
    default: return 0;
    }
}
// No main-ex arena: a retail 4 MB console.
void OS_InitArenaEx(void) {}

// ------------------------------------------------------------------------------------------------ OS_Init
// The decomp's OS_Init (src/OS_Init.cpp) less what is DS hardware only (exception vectors, WRAM banks, the reset and
// cartridge-slot handlers). The ARM7's side of the link, card and power management is port/sdk/arm7.c. PM_Init
// registers power management's callback: without it the game's first PM register read (PM_GetBackLight at boot)
// waits for a reply nobody hears.
void OS_InitArena(void);
void OS_InitIrqTable(void);
void OS_InitThread(void);
void PXI_Init(void);
void CARD_Init(void);
void PM_Init(void);
void OS_InitLock(void) {}
void OS_Init(void) {
    static bool done;
    if (done) return;
    done = true;
    OS_InitArena();
    PXI_Init();
    OS_InitIrqTable();
    OS_InitThread();
    CARD_Init();
    PM_Init();
}

// ------------------------------------------------------------------------------------------------ CPU and caches
// Caches, the write buffer and the protection unit do not exist here.
void DC_StoreAll(void) {}
void DC_FlushAll(void) {}
void DC_InvalidateRange(void *a, u32 n) { (void) a, (void) n; }
void DC_StoreRange(const void *a, u32 n) { (void) a, (void) n; }
void DC_FlushRange(const void *a, u32 n) { (void) a, (void) n; }
void DC_WaitWriteBufferEmpty(void) {}
void IC_InvalidateRange(void *a, u32 n) { (void) a, (void) n; }
void OS_EnableProtectionUnit(void) {}
void OS_DisableProtectionUnit(void) {}
void OS_EnableDTCM(void) {}
u32 OS_GetDTCMAddress(void) { return (u32) (uintptr_t) DS_PTR(0x023c0000); }

// ------------------------------------------------------------------------------------------------ lock IDs
// One CPU and no ARM7: lock words are free whenever asked for.
static u32 s_lock_ids;
s32 OS_GetLockID(void) {
    for (int i = 0; i < 32; i++) {
        if (!(s_lock_ids & (1u << i))) {
            s_lock_ids |= 1u << i;
            return 0x40 + i;
        }
    }
    return -3;
}
void OS_ReleaseLockID(u16 id) {
    if (id >= 0x40 && id < 0x60) s_lock_ids &= ~(1u << (id - 0x40));
}
s32 OS_UnLockCartridge(u16 id) {
    (void) id;
    return 0;
}
