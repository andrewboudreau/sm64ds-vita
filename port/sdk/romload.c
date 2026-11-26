// Loads the game's ROM-only data from the player's cartridge dump at run time.
//
// The code is native, but much of the initialised data (tables, strings, model and animation
// descriptors) exists only as bytes in the ROM. tools/gen_romdata.py emits storage for it with
// the DS layout, plus tables saying which DS address range each storage run mirrors and which
// words in it are pointers (rewritten to the native symbols). This file reads the bytes:
//   main, ITCM, DTCM  at boot, from the ARM9 binary (backward-LZ compressed) and its autoloads;
//   overlay N         each time the game loads it (FS_LoadOverlay), from its file in the FAT.
// Loading an overlay resets its data and zeroes its bss, as the DS does, then runs its static
// initializers.
#include "port.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "hostapi.h"

typedef uint8_t u8;
typedef uint32_t u32;

void MIi_UncompressBackward(void *compressedEnd);
typedef void (*Ctor)(void);
void port_run_ctors(const Ctor *start, const Ctor *stop);

enum { MOD_MAIN = 0x100, MOD_ITCM = 0x101, MOD_DTCM = 0x102 };

// tools/gen_romdata.py
typedef struct Run {
    u8 *dst;
    u32 module;
    u32 ds_addr;
    u32 length; // bit 31: bss (zero it)
} Run;
typedef struct Fixup {
    u32 *dst;
    u32 value;
} Fixup;
typedef struct ModuleRow {
    u32 code;
    u32 run_first, run_count;
    u32 fix_first, fix_count;
    u32 load_first, load_count; // pointers elsewhere that point into this overlay
} ModuleRow;
extern const Run port_romdata_runs[];
extern const Fixup port_romdata_fixups[];
extern const Fixup port_romdata_load_fixups[];
extern const ModuleRow port_romdata_modules[];
extern const u32 port_romdata_module_count;

static const u8 *s_rom;
static u32 s_rom_size;

static u32 rd32(const u8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (u32) p[3] << 24; }

// ------------------------------------------------------------------------------------------------ images
// A module's bytes as the DS has them in RAM after loading: [base, base + size).
typedef struct Image {
    const u8 *bytes;
    u32 base, size;
} Image;

static Image s_main, s_itcm, s_dtcm;
#define MAX_OVERLAYS 103
static Image s_ov[MAX_OVERLAYS];

static bool rom_range(u32 off, u32 len) { return off <= s_rom_size && len <= s_rom_size - off; }

static bool load_arm9(void) {
    u32 rom_off = rd32(s_rom + 0x20), ram = rd32(s_rom + 0x28), size = rd32(s_rom + 0x2c);
    if (!rom_range(rom_off, size) || size < 0x1000) return false;
    // The module parameters end with the nitro code pair 0xdec00621, 0x2106c0de (big- then little-endian
    // reading of the same bytes); the pair starts at +0x1c.
    const u8 *arm9 = s_rom + rom_off;
    u32 params = 0;
    for (u32 i = 0; i + 8 <= size && i < 0x8000; i += 4) {
        if (rd32(arm9 + i) == 0xdec00621 && rd32(arm9 + i + 4) == 0x2106c0de) {
            params = i - 0x1c;
            break;
        }
    }
    if (!params) {
        port_log("romload: no ARM9 module parameters");
        return false;
    }
    u32 autoload_list = rd32(arm9 + params), autoload_list_end = rd32(arm9 + params + 4);
    u32 autoload_start = rd32(arm9 + params + 8), compressed_end = rd32(arm9 + params + 0x14);
    u32 extra = 0;
    if (compressed_end) {
        if (compressed_end - ram > size) return false;
        extra = rd32(arm9 + (compressed_end - ram) - 4);
    }
    u8 *img = malloc(size + extra);
    if (!img) return false;
    memcpy(img, arm9, size);
    if (compressed_end) MIi_UncompressBackward(img + (compressed_end - ram));
    u32 total = size + extra;
    if (autoload_start - ram > total || autoload_list_end - ram > total) return false;

    s_main = (Image) {img, ram, autoload_start - ram};
    // Autoload blocks follow main's static image, in list order: {address, size, bss size}.
    u32 src = autoload_start - ram;
    for (u32 e = autoload_list - ram; e + 12 <= autoload_list_end - ram; e += 12) {
        u32 addr = rd32(img + e), len = rd32(img + e + 4);
        Image block = {img + src, addr, len};
        if (addr >> 24 == 0x01) s_itcm = block;
        else if (addr >> 24 == 0x02) s_dtcm = block;
        src += len;
    }
    port_log("romload: ARM9 %u bytes (%u unpacked), ITCM %u, DTCM %u", size, total, s_itcm.size, s_dtcm.size);
    return true;
}

static const Image *load_overlay_image(u32 id) {
    if (id >= MAX_OVERLAYS) return NULL;
    if (s_ov[id].bytes) return &s_ov[id];
    u32 ovt = rd32(s_rom + 0x50), ovt_size = rd32(s_rom + 0x54), fat = rd32(s_rom + 0x48);
    if ((id + 1) * 32 > ovt_size || !rom_range(ovt, ovt_size)) return NULL;
    const u8 *e = s_rom + ovt + id * 32;
    u32 ram = rd32(e + 4), ram_size = rd32(e + 8), file_id = rd32(e + 0x18), comp = rd32(e + 0x1c);
    const u8 *f = s_rom + fat + file_id * 8;
    u32 start = rd32(f), end = rd32(f + 4);
    if (!rom_range(start, end - start) || end < start) return NULL;
    u8 *img = calloc(1, ram_size + 4);
    if (!img) return NULL;
    u32 stored = (comp >> 24) & 1 ? comp & 0xffffff : ram_size;
    if (stored > end - start || stored > ram_size) stored = end - start < ram_size ? end - start : ram_size;
    memcpy(img, s_rom + start, stored);
    if ((comp >> 24) & 1) MIi_UncompressBackward(img + stored);
    s_ov[id] = (Image) {img, ram, ram_size};
    return &s_ov[id];
}

static const Image *image_of(u32 code) {
    switch (code) {
    case MOD_MAIN: return &s_main;
    case MOD_ITCM: return &s_itcm;
    case MOD_DTCM: return &s_dtcm;
    default: return load_overlay_image(code);
    }
}

// ------------------------------------------------------------------------------------------------ runs
static const ModuleRow *row_of(u32 code) {
    for (u32 i = 0; i < port_romdata_module_count; i++) {
        if (port_romdata_modules[i].code == code) return &port_romdata_modules[i];
    }
    return NULL;
}

// The pointers an overlay sets elsewhere when it loads: into ARM9 data, or into another overlay's data when the DS
// pointer means "this object in whichever of several overlays is loaded" (gen_romdata's load fixups).
static void apply_load_fixups(const ModuleRow *row) {
    for (u32 i = 0; i < row->load_count; i++) {
        const Fixup *f = &port_romdata_load_fixups[row->load_first + i];
        memcpy(f->dst, &f->value, 4);
    }
}

static bool load_module(u32 code) {
    const ModuleRow *row = row_of(code);
    if (!row) return true;
    const Image *img = image_of(code);
    if (!img || !img->bytes) {
        port_log("romload: module %#x is not in the ROM", code);
        return false;
    }
    u32 bad = 0;
    for (u32 i = 0; i < row->run_count; i++) {
        const Run *r = &port_romdata_runs[row->run_first + i];
        u32 len = r->length & 0x7fffffff;
        if (r->length & 0x80000000) {
            memset(r->dst, 0, len);
        } else if (r->ds_addr >= img->base && r->ds_addr - img->base + len <= img->size) {
            memcpy(r->dst, img->bytes + (r->ds_addr - img->base), len);
        } else {
            bad++;
            memset(r->dst, 0, len);
        }
    }
    for (u32 i = 0; i < row->fix_count; i++) {
        const Fixup *f = &port_romdata_fixups[row->fix_first + i];
        memcpy(f->dst, &f->value, 4); // DS data keeps pointers only 4-aligned within packed structs
    }
    apply_load_fixups(row);
    if (bad) port_log("romload: module %#x: %u runs outside its image", code, bad);
    return true;
}

bool port_romload_main(void) {
    s_rom = hapi_rom(&s_rom_size);
    if (!s_rom || s_rom_size < 0x160 || !load_arm9()) return false;
    // The firmware leaves the ROM header in main memory (HW_ROM_HEADER_BUF, HW_CARD_ROM_HEADER): FSi_InitRom finds
    // the file name and allocation tables there.
    memcpy(DS_PTR(0x027ffe00), s_rom, 0x160);
    memcpy(DS_PTR(0x027ffa80), s_rom, 0x160);
    // And the user settings at 0x027ffc80. Their touch calibration (+0x58, NVRAMConfigTpCalibData): two points where
    // the raw reading is 16 per dot, the units port/sdk/arm7.c reports. Left zero, TP_GetUserInfo fails and
    // TP_GetCalibratedPoint passes raw readings through, 16 times too large.
    static const uint16_t cal[6] = {32 * 16, 24 * 16, 32 | 24 << 8, 224 * 16, 168 * 16, 224 | 168 << 8};
    memcpy(DS_PTR(0x027ffcd8), cal, sizeof(cal));
    return load_module(MOD_ITCM) && load_module(MOD_DTCM) && load_module(MOD_MAIN);
}

// ------------------------------------------------------------------------------------------------ overlays
// Each overlay's static initializers (tools/ctor_launcher.sh): weak, so an overlay without any
// leaves both bounds null.
#define OV_CTORS(n)                                                                                \
    extern const Ctor __start_port_ctors_ov##n[] __attribute__((weak));                            \
    extern const Ctor __stop_port_ctors_ov##n[] __attribute__((weak));
#define OV10(t) OV_CTORS(t##0) OV_CTORS(t##1) OV_CTORS(t##2) OV_CTORS(t##3) OV_CTORS(t##4) \
    OV_CTORS(t##5) OV_CTORS(t##6) OV_CTORS(t##7) OV_CTORS(t##8) OV_CTORS(t##9)
OV10(00) OV10(01) OV10(02) OV10(03) OV10(04) OV10(05) OV10(06) OV10(07) OV10(08) OV10(09)
OV_CTORS(100) OV_CTORS(101) OV_CTORS(102)
#define OV_ROW(n) {__start_port_ctors_ov##n, __stop_port_ctors_ov##n},
#define OV10_ROW(t) OV_ROW(t##0) OV_ROW(t##1) OV_ROW(t##2) OV_ROW(t##3) OV_ROW(t##4) \
    OV_ROW(t##5) OV_ROW(t##6) OV_ROW(t##7) OV_ROW(t##8) OV_ROW(t##9)
static const struct {
    const Ctor *start, *stop;
} s_ov_ctors[MAX_OVERLAYS] = {
    OV10_ROW(00) OV10_ROW(01) OV10_ROW(02) OV10_ROW(03) OV10_ROW(04)
    OV10_ROW(05) OV10_ROW(06) OV10_ROW(07) OV10_ROW(08) OV10_ROW(09)
    OV_ROW(100) OV_ROW(101) OV_ROW(102)
};

static bool s_ov_loaded[MAX_OVERLAYS];

void port_overlays_init(void) {}

// FS_LoadOverlay(target, id): the game's whole overlay load (FS_LoadOverlayInfo, reading the
// image from the card, FS_StartOverlay). Returns 1 on success.
int FS_LoadOverlay(int target, u32 id) {
    if (target != 0 || id >= MAX_OVERLAYS) return 0;
    if (!load_module(id)) port_fatal("romload: overlay %u could not be loaded", id);
    // The new overlay's data copy also resets pointers that overlays loaded before it had set inside that data
    // (Tick Tock Clock: its level overlay points overlay 65's gear animation table into itself, then overlay 65
    // loads). Set them again. Overlays sharing an address are never loaded together, so no two disagree.
    s_ov_loaded[id] = true;
    for (u32 j = 0; j < MAX_OVERLAYS; j++) {
        const ModuleRow *row = s_ov_loaded[j] && j != id ? row_of(j) : NULL;
        if (row) apply_load_fixups(row);
    }
    port_run_ctors(s_ov_ctors[id].start, s_ov_ctors[id].stop);
    return 1;
}

// The DS runs the overlay's registered global destructors (FS_EndOverlay). GCC registers them
// with __aeabi_atexit, which never runs here, so there is nothing to undo.
int FS_UnloadOverlay(int target, u32 id) {
    if (target == 0 && id < MAX_OVERLAYS) s_ov_loaded[id] = false;
    return 1;
}

// ------------------------------------------------------------------------------------------------ files
// The ROM archive's read function (FS_LoadArchive's read_func and table_func): on the DS one asynchronous card read,
// ending in FSi_OnRomReadDone. Here the bytes are in memory, so the read is done at once and answers success, the
// synchronous archives' result, which every caller handles (FSi_ReadTable, FSi_TranslateCommand).
int FSi_ReadRomCallback(void *arc, void *dst, u32 src, u32 len) {
    (void) arc;
    if (!rom_range(src, len)) {
        port_log("romload: read of %#x+%#x is outside the ROM", src, len);
        return 1; // FS_RESULT_FAILURE
    }
    memcpy(dst, s_rom + src, len);
    return 0; // FS_RESULT_SUCCESS
}
