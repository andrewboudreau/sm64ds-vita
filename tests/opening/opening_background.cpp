#include "opening_background.h"
#include "ntr/lz77.h"
#include <cstdio>
#include <cstring>

// Back the recovered game's sub-engine scroll registers on the Vita.
extern "C" {
short gSubBg0HOffset, gSubBg0VOffset;
short gSubBg1HOffset, gSubBg1VOffset;
}

namespace {
uint8_t tiles[32768], maps[2][8192], palette[512];
uint8_t packed[32768];

bool load(const char *dir, const char *name, uint8_t *dst, int size, bool compressed) {
    char path[1024];
    int length = std::snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (length < 0 || length >= static_cast<int>(sizeof(path))) return false;
    FILE *f = std::fopen(path, "rb");
    if (!f) return false;
    int n = static_cast<int>(std::fread(packed, 1, sizeof(packed), f));
    bool complete = std::fgetc(f) == EOF && !std::ferror(f);
    std::fclose(f);
    if (!complete) return false;
    if (compressed) return ntr::lz77_unpack(packed, n, dst, size) == size;
    if (n != size) return false;
    std::memcpy(dst, packed, size);
    return true;
}

unsigned color_index(const uint8_t *map, unsigned x, unsigned y) {
    unsigned block = (y / 256) * 2 + x / 256;
    unsigned offset = 2 * (block * 1024 + ((y / 8) % 32) * 32 + (x / 8) % 32);
    unsigned entry = map[offset] | (map[offset + 1] << 8);
    unsigned tx = (x & 7) ^ ((entry & 0x400) ? 7 : 0);
    unsigned ty = (y & 7) ^ ((entry & 0x800) ? 7 : 0);
    unsigned pair = tiles[(entry & 1023) * 32 + ty * 4 + tx / 2];
    unsigned color = (pair >> (4 * (tx & 1))) & 15;
    return color ? (entry >> 12) * 16 + color : 0;
}
}

bool load_opening_background(const char *dir) {
    return load(dir, "d_2d_op_bg_cl01_ncg.bin", tiles, sizeof(tiles), true)
        && load(dir, "d_2d_op_bg_cl02_nsc.bin", maps[0], sizeof(maps[0]), true)
        && load(dir, "d_2d_op_bg_cl01_nsc.bin", maps[1], sizeof(maps[1]), true)
        && load(dir, "d_2d_op_bg_cl_ncl.bin", palette, sizeof(palette), false);
}

uint32_t opening_pixel(unsigned x, unsigned y) {
    unsigned index = color_index(maps[0], (x + gSubBg0HOffset) & 511, (y + gSubBg0VOffset) & 511);
    if (!index) index = color_index(maps[1], (x + gSubBg1HOffset) & 511, (y + gSubBg1VOffset) & 511);
    unsigned c = palette[index * 2] | (palette[index * 2 + 1] << 8);
    unsigned r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    return 0xff000000u | ((b * 255 / 31) << 16) | ((g * 255 / 31) << 8) | (r * 255 / 31);
}
