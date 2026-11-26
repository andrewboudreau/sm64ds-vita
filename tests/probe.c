#include <stddef.h>
#include <stdint.h>
#include <psp2/ctrl.h>
#include <psp2/display.h>
#include <psp2/kernel/sysmem.h>

int main(void)
{
    enum { width = 960, height = 544, stride = 960 };
    SceUID block = sceKernelAllocMemBlock("display", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,
                                          2 * 1024 * 1024, NULL);
    void *base = NULL;
    if (block < 0 || sceKernelGetMemBlockBase(block, &base) < 0)
        return 1;

    uint32_t *pixels = base;
    SceDisplayFrameBuf frame = {
        .size = sizeof(frame), .base = base, .pitch = stride,
        .pixelformat = SCE_DISPLAY_PIXELFORMAT_A8B8G8R8, .width = width, .height = height
    };
    int previous = -1;
    for (;;) {
        SceCtrlData pad = {0};
        sceCtrlPeekBufferPositive(0, &pad, 1);
        if (pad.buttons & SCE_CTRL_START)
            return 0;
        int held = (pad.buttons & SCE_CTRL_CROSS) != 0;
        if (held != previous) {
            for (int i = 0; i < stride * height; ++i)
                pixels[i] = held ? 0xff50bf30 : 0xffbb6030;
            if (sceDisplaySetFrameBuf(&frame, SCE_DISPLAY_SETBUF_NEXTFRAME) < 0)
                return 1;
            previous = held;
        }
        sceDisplayWaitVblankStart();
    }
}
