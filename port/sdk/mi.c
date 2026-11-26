// DMA (NitroSDK MIi_DmaSetParams and MIi_DmaSetParams_wait, which every MI_Dma* call programs a channel through).
// The transfer runs at once, whatever its start timing, and the channel's enable bit is clear again before the call
// returns, so the SDK's `while (*dmaCntp & MI_CNT_ENABLE)` waits fall straight through. Source and destination are
// mostly host addresses already: the game's pointers, and DS_ADDR'd registers such as a channel's fill word. An
// address the game computed itself is a DS one (GX_BeginLoadTex: VRAM page 0x6800 << 12, the LCDC view of the
// texture banks); no host address is that low, so one below 0x10000000 is translated.
// A destination of the geometry FIFO or a geometry command port feeds the geometry engine, as GXFIFO DMA does.
#include "port.h"

#include <stdint.h>
#include <string.h>

#define DMA_DEST_CTL(c) (((c) >> 21) & 3) // 0 increment, 1 decrement, 2 fixed, 3 increment and reload
#define DMA_SRC_CTL(c) (((c) >> 23) & 3)  // 0 increment, 1 decrement, 2 fixed
#define DMA_32BIT (1u << 26)
#define DMA_ENABLE (1u << 31)

static uint32_t host(uint32_t a) { return a < 0x10000000u ? (uint32_t) (uintptr_t) DS_PTR(a) : a; }

static void run(uint32_t channel, uint32_t src, uint32_t dst, uint32_t ctrl) {
    volatile uint32_t *regs = (volatile uint32_t *) DS_PTR(0x040000b0 + channel * 12);
    regs[0] = src;
    regs[1] = dst;
    regs[2] = ctrl & ~DMA_ENABLE;
    if (!(ctrl & DMA_ENABLE)) {
        return;
    }
    uint32_t count = ctrl & 0x1fffff;
    if (count == 0) {
        count = 0x200000;
    }
    unsigned unit = (ctrl & DMA_32BIT) ? 4 : 2;
    src = host(src);
    dst = host(dst);
    uint32_t d_ofs = DS_OFS((void *) (uintptr_t) dst);
    if (d_ofs == 0x04000400 || (d_ofs >= 0x04000440 && d_ofs < 0x04000600)) {
        int step = DMA_SRC_CTL(ctrl) == 2 ? 0 : 1;
        if (d_ofs == 0x04000400) {
            gx3d_fifo_write_block((const volatile uint32_t *) (uintptr_t) src, count, step);
        } else {
            gx3d_port_write_block(d_ofs, (const volatile uint32_t *) (uintptr_t) src, count, step);
        }
        return;
    }
    int s_step = DMA_SRC_CTL(ctrl) == 2 ? 0 : DMA_SRC_CTL(ctrl) == 1 ? -1 : 1;
    int d_step = DMA_DEST_CTL(ctrl) == 2 ? 0 : DMA_DEST_CTL(ctrl) == 1 ? -1 : 1;
    if (s_step == 1 && d_step == 1) {
        memmove((void *) (uintptr_t) dst, (const void *) (uintptr_t) src, count * unit);
        return;
    }
    if (unit == 4) {
        const volatile uint32_t *s = (const volatile uint32_t *) (uintptr_t) src;
        volatile uint32_t *d = (volatile uint32_t *) (uintptr_t) dst;
        for (uint32_t i = 0; i < count; i++, s += s_step, d += d_step) {
            *d = *s;
        }
    } else {
        const volatile uint16_t *s = (const volatile uint16_t *) (uintptr_t) src;
        volatile uint16_t *d = (volatile uint16_t *) (uintptr_t) dst;
        for (uint32_t i = 0; i < count; i++, s += s_step, d += d_step) {
            *d = *s;
        }
    }
}

void MIi_DmaSetParams(uint32_t channel, uint32_t src, uint32_t dest, uint32_t ctrl) { run(channel, src, dest, ctrl); }
void MIi_DmaSetParams_wait(uint32_t channel, uint32_t src, uint32_t dest, uint32_t ctrl) {
    run(channel, src, dest, ctrl);
}

// A geometry command list sent to the FIFO, whole and at once. The SDK sends it in DMA chunks of 118 words: the
// synchronous send one after another, the asynchronous one a chunk per "FIFO under half full" interrupt, which never
// comes here, so a list past one chunk lost its tail and the 3D engine read the next list out of step. One block also
// lets the 3D engine cache the list whole (platform/gx3d.c).
void MI_SendGXCommand(uint32_t dmaNo, const void *src, uint32_t commandLength) {
    (void) dmaNo;
    if (commandLength) gx3d_fifo_write_block((const volatile uint32_t *) src, commandLength / 4, 1);
}

void MI_SendGXCommandAsync(uint32_t dmaNo, const void *src, uint32_t commandLength, void (*callback)(void *), void *arg) {
    MI_SendGXCommand(dmaNo, src, commandLength);
    if (callback) callback(arg);
}
