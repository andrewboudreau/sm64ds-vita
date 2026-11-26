// Native versions of the SDK and runtime primitives the decomp keeps in ARM assembly
// (tools/portify.py removes those `asm` functions). Semantics are from the decomp's own asm
// bodies (each file's header comment) and, where the SDK is the same, mkds-vita's platform/mi.c
// and platform/asm_replacements.c.
//
// Self-contained on purpose: no game headers, so the C prototypes here cannot drift from the
// ABI the game was compiled with. Everything is plain 32-bit words and pointers.
#include "port.h"

#include <stdint.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;

#define FX_ONE 0x1000
#define GXFIFO_ADDR 0x04000400u
#define G3_PORTS_START 0x04000440u
#define G3_PORTS_END 0x04000600u

void port_os_poll(void);

// Some callers pass a DS hardware address as a plain integer argument (G3X_ClearFifo's GXi_NopClearFifo128_(0x4000400)),
// which tools/portify.py cannot see. No Vita pointer is that low, so such an address is translated here.
#define RAW(p) ((uintptr_t) (p) < 0x10000000u ? DS_PTR((uintptr_t) (p)) : (void *) (uintptr_t) (p))

// ------------------------------------------------------------------------------------------------ geometry sends
// A word stream written to the geometry FIFO or a command port feeds the 3D engine (platform/gx3d.c).
static void send_words(const u32 *src, volatile void *dst, u32 bytes) {
    dst = RAW(dst);
    uint32_t d_ofs = DS_OFS(dst);
    if (d_ofs == GXFIFO_ADDR) {
        gx3d_fifo_write_block(src, bytes / 4, 1);
    } else if (d_ofs >= G3_PORTS_START && d_ofs < G3_PORTS_END) {
        gx3d_port_write_block(d_ofs, src, bytes / 4, 1);
    } else {
        volatile u32 *d = dst;
        for (u32 i = 0; i < bytes / 4; i++) *d = src[i];
    }
}

static int is_g3(const volatile void *p) {
    uint32_t o = DS_OFS(p);
    return o == GXFIFO_ADDR || (o >= G3_PORTS_START && o < G3_PORTS_END);
}

void MIi_CpuSend32(const void *src, volatile void *dst, u32 size) { send_words(src, dst, size); }
void GX_SendFifo48B(const void *src, void *dst) { send_words(src, dst, 48); }
void GXi_NopClearFifo128_(void *dst) {
    static const u32 zeros[128];
    send_words(zeros, dst, sizeof(zeros));
}

// ------------------------------------------------------------------------------------------------ MI copies
void MIi_CpuClear16(u16 data, void *dst, u32 size) {
    u16 *d = RAW(dst);
    for (u32 i = 0; i < size / 2; i++) d[i] = data;
}
void MIi_CpuCopy16(const void *src, void *dst, u32 size) { memmove(RAW(dst), RAW(src), size & ~1u); }
void MIi_CpuClear32(u32 data, void *dst, u32 size) {
    u32 *d = RAW(dst);
    for (u32 i = 0; i < size / 4; i++) d[i] = data;
}
void MIi_CpuCopy32(const void *src, void *dst, u32 size) {
    src = RAW(src);
    dst = RAW(dst);
    if (is_g3(dst)) {
        send_words(src, dst, size);
        return;
    }
    memmove(dst, src, size & ~3u);
}
void MIi_CpuClearFast(u32 data, void *dst, u32 size) { MIi_CpuClear32(data, dst, size); }
void MIi_CpuCopyFast(const void *src, void *dst, u32 size) { MIi_CpuCopy32(src, dst, size); }
// The fixed-size copies double as the SDK's FIFO senders (gxasm.h: GX_SendFifo36B is MI_Copy36B onto REG_GXFIFO),
// so a geometry destination feeds the 3D engine, as MIi_CpuCopy32's does.
static void copy_fixed(const void *src, void *dst, u32 bytes) {
    if (is_g3(dst)) {
        send_words(src, dst, bytes);
    } else {
        memmove(dst, src, bytes);
    }
}
void MI_Copy32B(const void *src, void *dst) { copy_fixed(src, dst, 32); }
void MI_Copy36B(const void *src, void *dst) { copy_fixed(src, dst, 36); }
void MI_Copy48B(const void *src, void *dst) { copy_fixed(src, dst, 48); }
void MI_CpuFill8(void *dst, u8 data, u32 size) { memset(dst, data, size); }
void MI_CpuCopy8(const void *src, void *dst, u32 size) { memmove(dst, src, size); }

// One CPU: the swap is atomic as far as the game can tell (only the running thread touches it).
u32 MI_SwapWord(u32 value, volatile u32 *dst) {
    u32 old = *dst;
    *dst = value;
    return old;
}
// The same `swp` under another name (cstd4.cpp's lock).
u32 func_0206dab4(u32 value, volatile u32 *lock) { return MI_SwapWord(value, lock); }

// ------------------------------------------------------------------------------------------------ BIOS calls
// CpuSet: bit 24 fill (the source word or halfword repeated), bit 26 32-bit units, count in units.
void SVC_CpuSet(const void *src, void *dst, u32 control) {
    u32 count = control & 0x1fffff;
    int fill = (control >> 24) & 1;
    if ((control >> 26) & 1) {
        const u32 *s = src;
        u32 *d = dst;
        u32 v = *s;
        for (u32 i = 0; i < count; i++) d[i] = fill ? v : s[i];
    } else {
        const u16 *s = src;
        u16 *d = dst;
        u16 v = *s;
        for (u32 i = 0; i < count; i++) d[i] = fill ? v : s[i];
    }
}

void SVC_WaitByLoop(s32 count) {
    (void) count;
    port_os_poll();
}

// LZ77 (type 0x10): header word (size << 8), then a flag byte per 8 items, top bit first:
// 0 = literal byte, 1 = copy (top nibble + 3) bytes from (low 12 bits + 1) back. The DS writes
// halfwords because the destination is often VRAM; the result is the same bytes.
void DecompressLZ16(const void *src, void *dst) {
    const u8 *s = src;
    u8 *d = dst;
    u32 size = (s[0] | s[1] << 8 | s[2] << 16 | (u32) s[3] << 24) >> 8;
    s += 4;
    u8 *end = d + size;
    while (d < end) {
        u8 flags = *s++;
        for (int i = 0; i < 8 && d < end; i++, flags <<= 1) {
            if (!(flags & 0x80)) {
                *d++ = *s++;
            } else {
                u32 len = (s[0] >> 4) + 3;
                u32 disp = (((s[0] & 0xf) << 8) | s[1]) + 1;
                s += 2;
                while (len-- && d < end) {
                    *d = d[-(s32) disp];
                    d++;
                }
            }
        }
    }
}

// Backward LZ (the compressed ARM9 binary and overlays): the footer before compressedEnd gives
// the sizes. Used by the ROM loader (port/romload.c) as well as the game.
void MIi_UncompressBackward(void *compressedEnd) {
    u8 *end = compressedEnd;
    u32 footer, extra;
    memcpy(&footer, end - 8, 4);
    memcpy(&extra, end - 4, 4);
    if (!extra && !footer) return;
    u32 header_len = footer >> 24;
    u32 compressed_len = footer & 0xffffff;
    u8 *src = end - header_len;
    u8 *dst = end + extra;
    u8 *stop = end - compressed_len;
    while (src > stop) {
        u8 flags = *--src;
        for (int i = 0; i < 8 && src > stop; i++, flags <<= 1) {
            if (!(flags & 0x80)) {
                *--dst = *--src;
            } else {
                u32 hi = *--src, lo = *--src;
                u32 disp = (((hi & 0xf) << 8) | lo) + 3;
                u32 len = (hi >> 4) + 3;
                while (len--) {
                    dst--;
                    *dst = dst[disp];
                }
            }
        }
    }
}

// ------------------------------------------------------------------------------------------------ matrices (fx32)
static void set(s32 *m, int n, const s32 *v) { memcpy(m, v, sizeof(s32) * n); }

void MTX_Identity33_(void *m) { set(m, 9, (const s32[]) {FX_ONE, 0, 0, 0, FX_ONE, 0, 0, 0, FX_ONE}); }
void MTX_Identity43_(void *m) { set(m, 12, (const s32[]) {FX_ONE, 0, 0, 0, FX_ONE, 0, 0, 0, FX_ONE, 0, 0, 0}); }
void MTX_Identity44_(void *m) {
    set(m, 16, (const s32[]) {FX_ONE, 0, 0, 0, 0, FX_ONE, 0, 0, 0, 0, FX_ONE, 0, 0, 0, 0, FX_ONE});
}
void MTX_Copy33To44_(const void *src, void *dst) {
    const s32 *s = src;
    s32 t[16] = {s[0], s[1], s[2], 0, s[3], s[4], s[5], 0, s[6], s[7], s[8], 0, 0, 0, 0, FX_ONE};
    memcpy(dst, t, sizeof(t));
}
void MTX_Scale43_(void *m, s32 x, s32 y, s32 z) { set(m, 12, (const s32[]) {x, 0, 0, 0, y, 0, 0, 0, z, 0, 0, 0}); }
void MTX_RotY33_(void *m, s32 s, s32 c) { set(m, 9, (const s32[]) {c, 0, -s, 0, FX_ONE, 0, s, 0, c}); }
void MTX_RotZ33_(void *m, s32 s, s32 c) { set(m, 9, (const s32[]) {c, s, 0, -s, c, 0, 0, 0, FX_ONE}); }
void MTX_RotX43_(void *m, s32 s, s32 c) { set(m, 12, (const s32[]) {FX_ONE, 0, 0, 0, c, s, 0, -s, c, 0, 0, 0}); }
void MTX_RotY43_(void *m, s32 s, s32 c) { set(m, 12, (const s32[]) {c, 0, -s, 0, FX_ONE, 0, s, 0, c, 0, 0, 0}); }
void MTX_RotZ43_(void *m, s32 s, s32 c) { set(m, 12, (const s32[]) {c, s, 0, -s, c, 0, 0, 0, FX_ONE, 0, 0, 0}); }

// ------------------------------------------------------------------------------------------------ ITCM soft-float
// The game calls a few of the ROM's soft-float routines by address name. Floats travel as raw
// IEEE bit patterns in integer registers; doubles are native (both sides are compiled here).
static float f_of(s32 bits) {
    float f;
    memcpy(&f, &bits, 4);
    return f;
}
static s32 bits_of(float f) {
    s32 b;
    memcpy(&b, &f, 4);
    return b;
}
// func_01ff8000 is _dadd, but the game only uses its address: the start of ITCM, which card
// DMA must stay out of (CARD_Rom.c). Native buffers are never in DS address range, so any
// object will do.
char func_01ff8000;
double func_01ff8708(double x, double y) { return x * y; }                // _dmul
s32 func_01ff98f4(s32 a, s32 b) { return f_of(a) < f_of(b); }              // float less-than
s32 func_01ff99a4(s32 a, s32 b) { return f_of(a) > f_of(b); }              // float greater-than
s32 func_01ff9e2c(double a, double b) { return a < b; }                    // double less-than
s32 func_01ffa344(s32 a) { return (s32) f_of(a); }                         // float to int
s32 func_01ffa4bc(s32 a) { return bits_of((float) a); }                    // int to float
s32 func_01ffaa34(long long num, long long den) { return den ? (s32) (num / den) : 0; } // _ll_sdiv

// ------------------------------------------------------------------------------------------------ CPSR bits
// IRQ::SetFIQState / SetIRQState: set the F or I bit's enable, return whether it was enabled.
// The DS's FIQ is unused; the I bit is the platform's interrupt-disable flag (port/sdk/os.c).
u32 OS_DisableInterrupts(void);
u32 OS_RestoreInterrupts(u32 state);
static int s_fiq_enabled = 1;
int port_set_fiq_state(int enable) __asm__("_ZN3IRQ11SetFIQStateEb");
int port_set_fiq_state(int enable) {
    int prev = s_fiq_enabled;
    s_fiq_enabled = enable != 0;
    return prev;
}
int port_set_irq_state(int enable) __asm__("_ZN3IRQ11SetIRQStateEb");
int port_set_irq_state(int enable) {
    u32 prev = OS_DisableInterrupts();
    OS_RestoreInterrupts(enable ? 0 : 0x80);
    return !(prev & 0x80);
}
int func_0206d9cc(void) { return port_set_fiq_state(0); }
int func_0206da18(void) { return port_set_irq_state(0); }

// ------------------------------------------------------------------------------------------------ never reached
// Exception unwinding (the decomp's mwcc runtime): the build has no exceptions.
void func_02071790(void *context, void *iterator, int pad) {
    (void) context, (void) iterator, (void) pad;
    port_fatal("C++ exception landing pad reached (func_02071790)");
}
void OSi_DoBoot(void) { port_fatal("OSi_DoBoot: the game asked for a reset"); }
void OSi_ExceptionHandler(void) { port_fatal("OSi_ExceptionHandler"); }
void port_asm_removed(const char *file, int line) { port_fatal("removed asm statement reached at %s:%d", file, line); }

// The MSL console hooks (OS_Printf and the C library's stdout).
void sys_exit(int status) { port_fatal("game exit(%d)", status); }
int sys_readc(void) { return -1; }
void sys_writec(const char *c) {
    (void) c;
}
// ARM RTABI: read and update the soft-float status word. Nothing reads it here.
u32 __ieee_status(u32 mask, u32 flags) {
    static u32 status;
    u32 old = status;
    status = (status & ~mask) | (flags & mask);
    return old;
}

// The crash screen's printf finds its arguments on the stack after the format, as mwcc lays them
// out. The crash screen draws nothing here; the message goes to the log.
void nds_printf(void *dst, const char *fmt, ...) {
    (void) dst;
    port_log("crash screen: %s", fmt);
}

// Trivial destructors: mwcc emitted them and the ROM's tables name them, GCC emits none
// (tools/gen_aliases.py points those names here).
void *port_noop_dtor(void *self) { return self; }
