/* Force-included in every decomp translation unit of the Vita build.
 * Maps the DS address space and mwcc extensions onto the native platform layer. */
#pragma once
#define PLATFORM_PORT 1
#define SM64DS_PLATFORM_VITA 1

#ifdef __cplusplus
extern "C" {
#endif
/* Every absolute DS hardware address goes through DS_ADDR (tools/portify.py rewrites the casts).
 * Each 16 MiB area of the DS address space (top byte: 0x02 main RAM / shared work area, 0x04 I/O,
 * 0x05 palettes, 0x06 VRAM, 0x07 OAM, 0x08 GBA slot) lives where the platform allocated it:
 * g_ds_off[area] is added (platform/vita/memory.c). */
extern unsigned long g_ds_off[16];
/* The divider and square-root units (port/sdk/hw.c): the result registers are computed when read.
 * nitro/hw/registers.h's result macros call these (tools/portify_fixes.py). */
unsigned char *port_cp_div(void);
unsigned char *port_cp_sqrt(void);
/* Stores to I/O registers with side effects (geometry command ports, VRAMCNT, IF): tools/portify_io.py turns
 * `REG = value` into PORT_IO_WRITE, which hands the store to the platform layer (port/sdk/hw.c). */
void port_io_write(volatile void *reg, unsigned size, unsigned value);
/* The platform log (bring-up traces portify_fixes.py adds). */
void port_log(const char *fmt, ...);
#ifdef __cplusplus
}
#endif
#define DS_ADDR(address) ((unsigned long) (address) + g_ds_off[((unsigned long) (address) >> 24) & 15])
#define PORT_IO_WRITE(reg, value) port_io_write(&(reg), sizeof(reg), (unsigned) (value))

/* mwcc intrinsics */
#define __memcpy(d, s, n) __builtin_memcpy((d), (s), (n))

/* mwcc follows the pre-EABI ARM rule: 64-bit types (long long, double) align to 4 bytes inside structs.
 * GCC's EABI aligns them to 8. Capping struct member alignment at 4 reproduces the ROM's layouts;
 * the decomp's own size/offset asserts check it. The platform layer compiles game headers the same way. */
#pragma pack(4)

/* portify replaces mwcc `asm { }` statements with this. Reaching one means a platform
 * replacement is missing. */
#ifdef __cplusplus
extern "C"
#endif
void port_asm_removed(const char *file, int line);
#define PORT_ASM_REMOVED() port_asm_removed(__FILE__, __LINE__)

/* mwcc's __builtin__clear(p, n) intrinsic zeroes n bytes. */
#define __builtin__clear(p, n) __builtin_memset((p), 0, (n))
