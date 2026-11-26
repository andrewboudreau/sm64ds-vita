// The DS's boot (src/_start.c) on the host, and the guest hooks platform/ expects from a game.
//
// _start sets up the CPU, unpacks the ARM9 binary and its autoloads (ITCM, DTCM), clears DTCM,
// palettes and OAM, stores the interrupt-check word, then runs _fp_init, NitroStartUp, main's
// static initializers and NitroMain. On the Vita the code is native and the ROM's data is copied
// in by port/sdk/romload.c, so the sequence is: load, clear, NitroStartUp, ctors, NitroMain.
#include "port.h"

#include <stdint.h>
#include <string.h>

void NitroStartUp(void);
void NitroMain(void) __asm__("_Z9NitroMainv"); // src/NitroMain.cpp has C++ linkage
bool port_romload_main(void);

// Static initializers per DS module (tools/ctor_launcher.sh). Weak, so a module without any links.
typedef void (*Ctor)(void);
extern const Ctor __start_port_ctors_main[] __attribute__((weak));
extern const Ctor __stop_port_ctors_main[] __attribute__((weak));

void port_run_ctors(const Ctor *start, const Ctor *stop) {
    for (const Ctor *c = start; c && c < stop; c++) (*c)();
}

void GameMain(void) {
    if (!port_romload_main()) port_fatal("boot: the game's data could not be loaded from the ROM");
    memset(DS_PTR(0x023c0000), 0, 0x4000); // DTCM: thread stacks, interrupt check word
    memset(DS_PTR(0x05000000), 0, 0x800);  // palettes
    memset(DS_PTR(0x07000000), 0, 0x800);  // OAM
    NitroStartUp();
    port_run_ctors(__start_port_ctors_main, __stop_port_ctors_main);
    port_log("boot: NitroMain");
    NitroMain();
    port_fatal("boot: NitroMain returned");
}

// ------------------------------------------------------------------------------------------------ guest hooks
// platform/frame.c tags each frame with the scene (MKDS's HUD layout); unused here.
int GetCurrentSceneNumber(void) { return 0; }
int g_port_language = 1;
uint16_t g_port_player_name[12];

// Saves arrive with the card backup layer.
void port_save_flush(void) {}
void port_save_sync(void) {}

// The game's sized deletes (port/redefined.txt): GCC emits them, the game's Heap.cpp defines only the
// unsized ones.
void port_game_ZdlPv(void *p);
void port_game_ZdaPv(void *p);
void port_game_ZdlPvj(void *p, unsigned size) { (void) size; port_game_ZdlPv(p); }
void port_game_ZdaPvj(void *p, unsigned size) { (void) size; port_game_ZdaPv(p); }
