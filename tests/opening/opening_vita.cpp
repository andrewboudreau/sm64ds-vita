#include "opening_background.h"
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/kernel/sysmem.h>
#include <cstring>

int main() {
    if (!load_opening_background("app0:/opening")) return 1;
    SceUID block = sceKernelAllocMemBlock("opening", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                                          4 * 1024 * 1024, nullptr);
    void *base = nullptr;
    if (block < 0 || sceKernelGetMemBlockBase(block, &base) < 0) return 1;
    std::memset(base, 0, 4 * 1024 * 1024);
    constexpr int width = 960, height = 544;
    SceDisplayFrameBuf frame = {};
    frame.size = sizeof(frame);
    frame.pitch = width;
    frame.width = width;
    frame.height = height;
    frame.pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8;
    unsigned x = 0, y = 0, page = 0, tick = 0;
    for (;;) {
        SceCtrlData pad = {};
        sceCtrlPeekBufferPositive(0, &pad, 1);
        if (pad.buttons & SCE_CTRL_START) return 0;
        int dx = !!(pad.buttons & SCE_CTRL_RIGHT) - !!(pad.buttons & SCE_CTRL_LEFT);
        int dy = !!(pad.buttons & SCE_CTRL_DOWN) - !!(pad.buttons & SCE_CTRL_UP);
        x = (x + dx) & 511;
        y = (y + dy) & 511;
        if ((tick & 1) == 0 || dx || dy) {
            int scroll = static_cast<int>((tick / 2) & 511);
            SetSubBg0Offset(48 + scroll, 32);
            SetSubBg1Offset(-scroll, 0);
            auto *pixels = static_cast<uint32_t *>(base) + page * width * height;
            for (int row = 0; row < 192; ++row) {
                auto *line = pixels + (80 + row * 2) * width + 224;
                for (int col = 0; col < 256; ++col)
                    line[2 * col] = line[2 * col + 1] = opening_pixel(x + col, y + row);
                std::memcpy(line + width, line, 512 * sizeof(*line));
            }
            frame.base = pixels;
            if (sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0) return 1;
            page ^= 1;
        }
        sceDisplayWaitVblankStart();
        ++tick;
    }
}
