# SM64DS on PS Vita — plan and status

Decided with the owner on 2026-11-22: a **hybrid port**.

- **Game code:** the 100%-matched decomp, the `decomp/` git submodule (pinned to tangosdev/sm64ds-decomp `bddb9d36a`, the commit the PC-port fork pins; mounted read-only in compose), compiled natively for the Vita's ARM CPU with VitaSDK GCC. The decomp's ABI is ARM, so struct layout, pointer size and endianness already match.
- **DS hardware stand-in and Vita shell:** taken from [mkds-vita](https://github.com/PupueStudios/mkds-vita)'s `platform/` (MIT): vitaGL 3D, the 2D engine, compositing and screen layouts, OS threads, interrupts, card, input and the settings menu. It is adapted to SM64DS's official NitroSDK names (`include/nitro/...`).
- **From the PC port:** portable pieces where they fit SM64DS better than mkds's, such as the SDAT sequencer and mixer, LZ77 and save handling. Its docs and naming lab are the behaviour reference. Its Windows/MSVC glue is not used: it needs fixed DS addresses and x86 MSVC ABI tricks.

## Key design: ROM data at runtime

Much of the game's initialised data (`.data`, `.rodata`, overlay data) exists only in the ROM; the decomp links it from delinked ROM bytes. The PC port works because it maps DS memory at the real addresses. The Vita cannot do that, so:

1. `tools/gen_romdata.py` reads `decomp/config/**/symbols.txt` + `relocs.txt`, and the symbols the compiled game already defines (`nm`). For every data/bss symbol the source does not define, it emits zero-filled storage under the right linker name, plus a table: *(module, offset, size) → symbol*. It also emits a relocation table written as C (`{&sym + off, &target + addend}`), so the native linker resolves every pointer target. **No Nintendo bytes go into the build.**
2. At startup `port/romload.c` opens the owner's ROM (`app0:rom.nds` inside the private VPK, else `ux0:data/sm64ds/rom.nds`), decompresses arm9 and the overlays, copies each symbol's bytes, and applies the relocations. Overlay loads restore that overlay's data and zero its BSS, as the DS would.

DS hardware addresses (registers 0x04000000, palettes, VRAM, OAM) go through mkds's `DS_ADDR` translation (`g_ds_off`).

## Milestones

| # | Milestone | Done when |
|---|---|---|
| M0 | git, plan, device tooling (`tools/vita.ps1`) | ✅ 2026-11-22 |
| M1 | Every decomp TU compiles for Vita (`game` static lib), asm TUs replaced or excluded | ✅ 2026-11-23 |
| M2 | ROM-data generator + platform layer copied and adapted; `--no-undefined` link succeeds | ✅ 2026-11-23 |
| M3 | Boots on hardware: ROM loaded, relocations applied, `main` runs, log file readable over FTP | ✅ 2026-11-23 |
| M4 | Title screen visible (2D + 3D) with input | ✅ 2026-11-24 |
| M5 | File select → Castle grounds playable; sound | ✅ 2026-11-24 (sound confirmed by ear on the Vita: music, ambience, voices and effects) |
| M6 | Polish: layouts (mkds-style), settings menu, performance (444 MHz, threads), LiveArea | |

## Layout

```
platform/        mkds-vita's platform layer (MIT, see platform/LICENSE.mkds-vita), adapted
port/            SM64DS-specific glue: prefix header, register map, asm replacements, ROM loader
tools/           vita.ps1 (device control), gen_romdata.py, setup scripts
cmake/           game.cmake (decomp TU list), tests
tests/           probe.c and the opening-clouds hardware test from the Codex phase
```

## Device loop

`.\tools\vita.ps1 loop <app>` builds, FTP-deploys `eboot.bin`, launches and screenshots the result over USB video. Buttons via `press`; touch and analog can't be sent remotely. See the header of `tools/vita.ps1`.

## Status log

- 2026-11-26: **Repo prepared for public release at the user's request** (commit 409e6fd).
  - **Decomp:** now the `decomp/` git submodule, pinned to tangosdev/sm64ds-decomp `bddb9d36a` (the commit the PC-port fork pins), no longer the sibling PC-port checkout. CMake's `DECOMP_ROOT` is `${CMAKE_SOURCE_DIR}/decomp`, and compose mounts it read-only. To bump the pin: `git -C decomp fetch --depth 1 origin <sha> && git -C decomp checkout <sha>`, then commit the submodule.
  - **Public-facing files:** README rewritten (unofficial; no ROM, Nintendo code, assets or builds; links the decomp commit); MIT `LICENSE` added; `HANDOFF.md` removed; the LiveArea name is now "SM64DS Vita".
  - **No local details:** the Vita's address comes from `VITA_IP` or a gitignored `.vita-ip`, not the scripts. The old PC-port mount moved to a gitignored `compose.override.yaml`, used only by the first-phase tests.

- 2026-11-24: **Crash going through a door fixed** (commit b4137d3, deployed to the Vita; the user is testing it).
  - **Symptom:** the user hit it entering the Bob-omb Battlefield painting room.
  - **Cause:** `dCamera_c::GoBehindPlayer` (called by every door and star door) passes `func_0200c66c` an uninitialized view slot, as the ROM does. On the DS the garbage reads harmlessly; on the Vita it faulted (view 0xffcf143b).
  - **Fix:** `tools/portify_fixes.py` starts the slot at zero, as the other caller does.
  - **Open:** the user's confirmation that doors work.

- 2026-11-24: **Tick Tock Clock crash on load fixed; warp sweep of levels 2-51** (commit 4a99267, verified on the Vita).
  - **Cause:** a level overlay sets a pointer inside overlay 65's data (the TTC gear animation table, `data_ov065_0211d16c`). When overlay 65 loaded after it, its data reset wiped that pointer, so `daObjCtMecha04_c::InitResources` read the raw DS address 0x0211208c.
  - **Fix:** `FS_LoadOverlay` (`port/sdk/romload.c`) now reapplies the load fixups of every loaded overlay after each load.
  - **Warp sweep:** levels 2-51 all loaded without a dump apart from TTC. A last pass on courses 9/13/17/21/25/31, entered from Castle Grounds, is running.
  - **Level log (23de04a):** every level change logs "Level: now N", so the user's own crashes can be placed.
  - **Open:** the user's in-play crash dumps are truncated (`.tmp`, about 6 KB), so where that crash happened is still unknown.

- 2026-11-24: **Bob-omb Battlefield done: the user beat King Bob-omb on the Vita; the castle-entry crash is fixed** (commit 65c12be).
  - **Playtest:** the user played on their own: beat King Bob-omb, collected the star and got the key from the rabbit. The app crashed as the castle door transition began, and its dump was left unfinished (a 6 KB `.tmp`).
  - **Cause:** reproduced with `warp '2 0 0'` from Castle Grounds into Castle 1F: a data abort in `fBase_c::fBase_make`. The ARM9 actor profile table holds four pointers to overlay profiles whose addresses other overlays also use: actor 0x133 PICTURE_GATE (ov80, spawned when the castle hall loads), 0xc1 BATTA_BLOCK (ov80), 0x7 RESULT (ov75) and 0x32 BK_UKISIMA (ov15). The decomp dropped those `relocs.txt` rows as overlay-ambiguous, so the port left them as raw DS addresses.
  - **Fix:** `tools/gen_romdata.py` adds the four rows (`EXTRA_RELOCS`) and skips any row the decomp restores itself. A scan of every ARM9 word finds no other unrelocated pointer to an overlay-ambiguous symbol.
  - **Verified on the Vita:** the castle hall loads with Bowser's "Welcome. No one's home!" message and no crash. The user's save holds 2 stars (King Bob-omb, Behind Chain-Chomp's Gate). This completes Bob-omb Battlefield from the user's goal.
  - **Still open:** dropping the opaque-blob skip once decomp PR #5763 lands.

- 2026-11-24: **Player cleanup crash: soak passed, closed unless it comes back** (commit 5555dad).
  - **Soak:** 10 warps between Bob-omb Battlefield and Castle Grounds; 7 level changes went through and 3 were refused at the course card as intended. Each change rebuilds the player, which runs `daPly_c::CleanupResources`. No crash, no stall. The only CleanupResources dump (02:17, `NNS_FndResizeForMBlockExpHeap` with a misaligned block) came from a build before the field-alias movement fix (db1db50). Status: not seen since db1db50.
  - **Debug warp:** a warp sent during the boot logo was accepted (`gCurrentSublevel` is already 0 there) and stalled the boot. A warp now needs a live player.
  - **Save log:** every normal save logged "Save: the file is incomplete", because the file keeps only the bytes the game has used. It now logs "Save loaded (N bytes)".
  - **Still open:** Mario unlock or the full King Bob-omb fight; dropping the opaque-blob skip once decomp PR #5763 lands.

- 2026-11-24: **Attract movie closed: not a bug, the game has none.** On the title, the end of the head animation calls `func_ov007_020aec94(8)` (`src/unnamed/ov007/func_ov007_020b1cf0.cpp`), which only fades out, swaps the head between Mario and Yoshi (`func_ov007_020b066c`) and fades back in: the ~25 s loop seen on the Vita. The ov007 relocs show menu results 3-9 only, and none maps to the opening scene. The intro cutscene starts only for a new file, when `FILE_FLAGS2_INTRO_DONE` is clear (`LevelObjects.cpp:355`). The Vita's idle title matches the DS.
  - **Still open:** Mario unlock or the full King Bob-omb fight; the heap crash in `daPly_c::CleanupResources` (not seen today); dropping the opaque-blob skip once decomp PR #5763 lands.

- 2026-11-24: **GPU vertices on, bring-up diagnostics gone, private VPK works.** All verified on the Vita.
  - **GPU vertices (fd2b5e5):** on by default, so the GPU transforms vertices and the CPU no longer does. Checked against CPU vertices and the DS references in the opening (Peach's letter, the pipes, the Mario/Wario/Luigi bump; Mario's close-up through the dust matches DS frame 4144), in Castle Grounds and in Bob-omb Battlefield. Speed is unchanged.
  - **Diagnostics removed (23d9d11):** the touch/menu/input-record logs; the sub-engine, VRAM and scene-tree dumps; the gx3d invalid-command recorder and `gxbad.bin`; the per-frame pixel count in `present.c`; the Sound/Staged status lines. The watchdog no longer crashes the app on purpose (the 12 s dark-display check and the 5 s stuck checks) and logs "Stuck:" instead, so a player never sees a crash dialog from a diagnostic. Headless mode (no shader compiler, no picture) keeps its core dumps.
  - **Private VPK (72eca67):** `.\tools\vita.ps1 package [rom.nds]` builds `build/private/sm64ds-private.vpk` (gitignored, 14.5 MB) with the owner's ROM inside as `app0:rom.nds`; without a path it fetches the ROM already on the Vita. The app reads `app0:rom.nds` first, then `ux0:data/sm64ds/rom.nds`. Verified: the log says "Game: ROM from app0:rom.nds". Install it with VitaShell.
  - **Attract movie:** an idle title doesn't play the opening movie. It fades out and back about every 25 s, with the bottom face alternating Mario and Yoshi. The DS trigger is being looked up in the decomp. (Closed later the same day: not a bug, see above.)
  - **Save state on the Vita:** File A has 1 star (Behind Chain-Chomp's Gate) from the star-collect test, so it skips the intro; File B was started for the intro test.
  - **Still open:** the attract movie; Mario unlock or the full King Bob-omb fight; the heap crash in `daPly_c::CleanupResources` (not seen today); dropping the opaque-blob skip once decomp PR #5763 lands.

- 2026-11-24: **First Power Star collected and saved on the Vita** (Bob-omb Battlefield red-coin mission; commits 717630f and 16f9b76).
  - **Debug teleport:** `.\tools\vita.ps1 warp 'tp ID [DX DY DZ [N]]'` moves the player to the Nth live actor with that actor ID, plus an optional offset, through the same `warp.cmd` channel; `warp pos` logs the player's position.
  - **Red coins and star:** Yoshi collected all 8 red coins (ID 289); the red-coin HUD and minimap updated and the Power Star (ID 178) appeared. Grabbing it ran the full sequence: star dance, return to the castle, course-clear card with high score, save menu. Save & Continue wrote `ux0:data/sm64ds/sm64ds.sav` (star count 1), followed by "You've recovered 1 of the stolen Power Stars!".
  - **King Bob-omb (ID 189):** on the summit, his intro dialogue and talk camera play and the fight starts (he throws Bob-ombs). Finishing that star needs Mario, who can pick him up; this save's player is Yoshi, and Mario isn't unlocked yet.
  - **Controls:** Cross is the DS's B (jump) and Circle is the DS's A, matching the buttons' physical positions.
  - **Still open:** Mario unlock or the full King Bob-omb fight; the heap crash in `daPly_c::CleanupResources` (not seen today); removing the bring-up diagnostics; re-testing GPU vertices; the attract-movie idle; a private VPK; dropping the opaque-blob skip once decomp PR #5763 lands.

- 2026-11-24: **Widescreen edges fixed; the inset moved off the HUD.** Three commits, all verified on the Vita. Speed still matches the DS: 60 game frames a second, 3D at 30.
  - **Polygon culling (3f56ff7):** a polygon is dropped only when it is off the widened picture, not off the DS's 4:3 view. This fixes the side-fill flicker and the black wedges at the screen edges in the opening animation (no wedges in 48 checked video frames).
  - **Bottom-screen inset (08c0c3d):** moved from the top-right corner to the bottom-right, so it no longer covers the HUD's coin counter.
  - **Actor view test (da960d3):** the game's own actor visibility test is widened to the display aspect, so enemies in the side strips are drawn instead of popping in at the 4:3 edge (a Goomba showed in the right strip in Bob-omb Battlefield).
  - **User-reported issues re-checked:** the Mario/Wario bump at the end of the opening matches the DS on the current build (the close-up of Mario running past the camera); "nothing there / huge 2D Mario" did not reproduce in two runs and was probably an older build. File select matches the DS reference, and the stray boxes are no longer seen.
  - **Still open:** an intermittent heap crash in `daPly_c::CleanupResources`; removing the bring-up diagnostics; dropping the opaque-blob skip once decomp PR #5763 lands; re-testing GPU vertices; the attract-movie idle; a private VPK; progressing Bob-omb Battlefield toward King Bob-omb.

- 2026-11-24: **Bob-omb Battlefield loads and plays on the Vita** (commit 1dc2e19). The castle door correctly says "You need a key" (Yoshi needs the rabbit's key first), so a debug warp now gets there: `tools/vita.ps1 warp '6 0 1'` (SUBLEVEL ENTRANCE STAR). It writes `ux0:data/sm64ds/warp.cmd`, polled like remote touch, and the app queues the change through the game's own LoadLevel, only while a stage is running and no change is pending.
  - **Verified on the Vita:** the course card ("Big Bob-omb on the Summit"); the level renders (cannon, pink Bob-ombs, fence, path, brick block, signs); the pink Bob-omb's opening dialogue; walking with the camera following, standing jump and running jump. Walking to the castle door was also verified after the movement fix (db1db50).
  - **New glitch:** the minimap overlay half-covers the HUD coin counter (top right of the DS top screen).
  - **Still open:** the opening's close-up cut and the "huge 2D Mario" blink; the widescreen side-fill flicker; the stray boxes at file select.
  - **Next:** work through Bob-omb Battlefield toward King Bob-omb, looking for glitches.

- 2026-11-24: **Yoshi walks, and the boot logo is fixed.** Both verified on the Vita. The user's playtest found that the player flapped his arms but never walked: the walk state started and fell straight back to Wait.
  - **Walk (stick magnitude read as 0):** the DS symbol table splits some objects into per-field names. The controller record `data_0209f498` has a separate name, `data_0209f4a0`, for its stick magnitude at +8, and `tools/gen_romdata.py` gave such field names their own zeroed storage. `St_Walk_Main` read magnitude 0 every frame and returned to Wait. gen_romdata now reads native sizes (`nm -S`), and any ROM name inside a natively defined object becomes a linker alias (`build/vita/gen/romdata.ld`). `LD_FEATURE("SANE_EXPR")` keeps the aliases section-relative; without it ld makes them absolute and vita-elf-create never relocates them. 22 names were reconnected: the controller fields, the red-coin and star counters, the wall-ray collision line in `dBgW_KcMbg::DetectClsn`, and some menu positions. Walk now holds, speed reaches 32760 and the position changes; Yoshi walks in all four directions and jumps in Castle Grounds (commit db1db50).
  - **Boot Nintendo logo:** the decomp's relocation list marks some bytes inside ROM data as pointers. The loader patched native addresses into them, which corrupted the logo's compressed tiles and 7 other blobs in overlay 7 and main. It now skips data like that, and the logo matches melonDS (commit 7dec453).
  - **melonDS comparison:** TOUCH TO START over the castle at file select is correct, so it is not a bug. The stray boxes on the castle (from a BG layer or 3D, not sprites) and the missing Mario/Wario at the opening's bump are real bugs.
  - **Upstream decomp:** vita-agent opened PRs #5762 (missing returns) and #5763 (bogus load relocations, including the boot-logo row).
  - **Goal (from the user):** finish the plan, clean up the opening, then movement, then Bob-omb Battlefield.
  - **Next:** test every direction, jumping and running; the opening's bump scene; Bob-omb Battlefield.

- 2026-11-24: **M5: sound works on the Vita.** A sequence plays from the boot jingle, through the title, and in Castle Grounds, with 5-11 channels active and peaks around 20000 of 32767 (per-second status log; commit 22ffe72). With it, every item in the done definition has evidence on the device: LiveArea launch, title, file select, a controllable player in Castle Grounds, sound, and 60 frames a second.
  - **ARM7 sound driver:** mkds-vita's host-side driver (sequences, banks, PCM/ADPCM/PSG/noise channels, 5.2 ms driver frame) moved from `platform/sound.c` to `port/sdk/sound.c` and now builds against SM64DS's own structs. The ARM7 stand-in hands it the sound channel's PXI words, and its alarms reply on that channel. The silent `port_snd_render` stub is gone.
  - **Command numbers:** SM64DS's older SDK numbers its sound commands lower, since it has no prepare, start-prepared, skip or master-pan commands. They are translated where each command list arrives.
  - **Open:** no surround/capture effect yet (the replay channels play silence, so the output is the dry stereo mix); one moment of clipping (peak 32767); pitch and tempo not yet confirmed by ear (later the same day the user listened on the Vita: music, ambience, voices and effects all sound right).
  - **Next:** the visual glitches (TOUCH TO START over file select, stray boxes, magenta bars, the black wedge); removing the bring-up diagnostics; restoring GPU vertices (`g_gx3d_gpu_vertices`); a private VPK.

- 2026-11-24: **M4: Castle Grounds playable (no sound yet).** On the real Vita, FILE A plays through Peach's letter and the Lakitu flyover into Castle Grounds, and the player (Yoshi) can be controlled: the D-pad walks, cross jumps and the camera follows, at 60 frames a second with 30 3D frames a second (commit cea77f9).
  - **Palette addresses:** stage code passes palette RAM as a bare int (`LoadFileAt(0x980b, 0x5000000)`), which the cast rewrite cannot see. LoadFileAt now translates a DS address (`portify_fixes.py`).
  - **Player static initializer:** `d_a_ply_methods.cpp` registers `__sinit_ov002_021019d0` itself, through mwcc's `pinit` section. Its pointer now goes in `.init_array`, so it runs when ov002 loads, and Mario's model file handles are no longer file id 0.
  - **`-fno-devirtualize`:** GCC had turned virtual calls made through the decomp's local stand-in classes, which are never constructed, into traps.
  - **Mario's trail array:** it was allocated on the host heap and freed into the DS heap. It is now one game-heap array without a cookie.
  - **Open visual glitches:** TOUCH TO START stays drawn over file select; stray boxes over the castle; magenta side bars; a black wedge at the left edge in a level.
  - **Next:** sound; then the visual glitches, removing the bring-up diagnostics, and a private VPK.

- 2026-11-24: **M4: touch works and the full title screen shows.** A tap on the opening's star plays the opening as on melonDS (the night sky brightens, the star trails sparkles), and the title follows at 60 frames a second: logo, star and TOUCH TO START on top; Mario's head with VS / ADVENTURE / REC ROOM below (USB capture).
  - **Touch, ARM7 side:** the game turns on the touch panel's auto-sampling (TP_RequestAutoSamplingStart, 4 samples a frame), and nothing answered it before. The ARM7 stand-in now acknowledges it, and every VBlank (`port_tp_vblank`) writes the stylus into OSSystemWork and sends AUTO_SAMPLING notifications, which fill TP's ring buffer.
  - **Touch calibration:** the firmware's TP calibration (NVRAM user info at 0x027ffcd8) is filled with an identity mapping at boot (`port_romload_main`), so raw samples come out as screen dots.
  - **Missing-return functions:** about 30 decomp C++ functions are declared non-void and fall off their end (legal for mwccarm). GCC made those ends unreachable and emitted no return, so `func_0204fa2c` ran into `func_0204f9c4`, which then returned into itself: the title froze as it stopped the opening music. The game's C++ now builds with `-fsanitize=unreachable -fsanitize-trap=unreachable`, which keeps the return.
  - **Tools:** `vita.ps1 touch 'X Y' [frames]` taps the DS bottom screen (the app polls `ux0:data/sm64ds/touch.cmd`; VitaCompanion cannot touch). The watchdog also dumps every thread when the game makes no frame for 5 s, and it keeps the display on with a power tick (the lock screen needs a human swipe).
  - **Next:** file select (ADVENTURE); the menu's magenta side bars and the box behind the bottom-screen inset; remove the bring-up diagnostics; sound.

- 2026-11-24: **M4 in progress: the title scene runs, 3D on screen.** With vitaGL hardware rendering the game boots past the boot and DSMT scenes into the title at 60 frames a second, with 60 3D frames a second; the bottom DS screen shows the Power Star cursor and "TOUCH TO START" (USB capture). Fixes on the way:
  - **ARM7 stand-in:** PXI init keeps the callbacks already registered (CARD_Init registers before the first PXI_Init); PM register reads answer "both backlights on"; OS_Init calls PM_Init.
  - **ROM file system:** the ROM header is copied to 0x027ffe00/0x027ffa80 as the firmware does, and FSi_ReadRomCallback reads from the ROM in memory.
  - **DS addresses:** portify also catches 7-digit literals (`0x6800000`) and the VRAM base macros; DMA and the CPU copy primitives translate addresses below 0x10000000 the game computed itself (GX_BeginLoadTex's LCDC pages).
  - **3D command stream:** stores to side-effect registers (geometry ports, VRAMCNT, IF), by name or through a pointer taken to one, become PORT_IO_WRITE (`tools/portify_io.py`); MI_Copy32B/36B/48B feed the 3D engine when the destination is a geometry register (GX_SendFifo36B is MI_Copy36B); geometry command lists go to the 3D engine whole (MI_SendGXCommand/Async: the SDK's chunked async send waits for a FIFO interrupt that never comes).
  - **Renderer:** the texture cache keys an entry before indexing it (it never hit before).
  - **Tools:** the watchdog dumps every thread when the screen is stuck 5 s; `vita.ps1 crash` writes `last.txt` from PowerShell (the container's copy read stale); the log status line carries the last 3D frame's polygon count; gx3d records the first invalid command word (bring-up diagnostics, to remove).
  - **Open:** the top DS screen (sub engine, BG2/BG3/OBJ on) is black; the game is on CPU vertices for bring-up (`g_gx3d_gpu_vertices`); touch and the rest of M4.
- 2026-11-23: **M3 done.** On the Vita (no libshacccg, so headless: no picture, the log counts frames) the game boots from `ux0:data/sm64ds/rom.nds`, runs NitroMain and holds 61-62 game frames a second for as long as it runs (`Headless: 70s, frame 4302 (+62)`, read over FTP with `tools/vita.ps1 log`). No 3D frames yet: the boot screens are 2D and wait for a touch.
  - **Native SDK pieces:**
    - `port/sdk/mi.c`: DMA (`MIi_DmaSetParams*`) copies at once. A geometry FIFO or command-port destination feeds gx3d.
    - `port/sdk/arm7.c`: the PXI link plus the ARM7's answers. FS/card goes to the save file, and PM, touch (Vita touch samples), CTRDG and sound get replies (sound only advances its finished tag). Replies are delivered like the receive interrupt: at once when interrupts are on, otherwise deferred (`port_os_defer`) until the game turns them back on.
    - Divider and sqrt results come from `port_cp_div`/`port_cp_sqrt`. More register addresses go through `DS_ADDR` (`portify_fixes.py`: DMA fill, edge/fog/toon tables, divider, sqrt).
  - **Vita platform:**
    - Without libshacccg, vitaGL is not started at all. The app shows a dark framebuffer of its own (`sceDisplaySetFrameBuf`).
    - Bring-up runs tick `sceKernelPowerTick(DISABLE_AUTO_SUSPEND)`. Without it, auto-standby suspended the app about 12 s after launch: the log just stopped, with no dump, which cost a long hunt.
    - A watchdog thread dumps every thread if the loop stalls.
    - `platform/vita/exit.c` wraps `abort`/`exit`/`_exit`/`raise`, so a quiet newlib exit becomes a logged core dump.
  - **Tools:** `tools/vita.ps1 crash [all]` dismisses the crash dialog, fetches the newest dump and symbolizes it (`tools/vita_core.py --elf`, addr2line in the SDK container).
  - **Next (M4):** hardware rendering through vitaGL (mkds-vita's path; libshacccg goes on the Vita via ShaRKF00D, built from source in build/ext), in-app screenshots over FTP while USB capture is away, touch calibration in the NVRAM user info, and a sound driver.

- 2026-11-23: **M2 done.** `sm64ds.self` (1.7 MB) and `sm64ds.vpk` link with `--no-undefined` (`cmake/vita.cmake`). Untested on hardware: that is M3.
  - **Platform:** mkds-vita's game-agnostic files (frame, gpu2d, gx3d, soft3d, tex, vram_map, libc, gl/, vita/, hostside/direct.c) plus SM64DS's own SDK layer in `port/sdk/`:
    - `os.c` keeps the decomp's scheduler and replaces only its context primitives. Each OSThread runs on a host thread and one runs at a time.
    - `os.c` also replaces ticks, alarms, VBlank and arenas with host-time versions.
    - Interrupts are delivered at safe points through `OS_IRQTable`.
    - `prims.c` holds the native versions of the removed asm: MI copies, MTX, BIOS calls, LZ, the ITCM soft-float helpers and the CPSR helpers.
    - `boot.c` runs the `_start` sequence.
  - **ROM data:** `romload.c` reads the ARM9 binary (backward LZ), its ITCM/DTCM autoloads and the overlays (FAT/OVT) from `ux0:data/sm64ds/rom.nds` at run time. It copies `gen_romdata.py`'s 1001 runs (842 KB), then writes 15217 pointer fixups plus 3456 fixups set on overlay load. `FS_LoadOverlay` resets an overlay's data and runs its initializers.
  - **Static constructors:** `tools/ctor_launcher.sh` renames each object's `.init_array` to `port_ctors_<module>` (from `tools/gen_modmap.py`). Main's run at boot, an overlay's run on each load, as on the DS.
  - **Symbol plumbing:**
    - `port/replaced.txt` makes decomp functions that `port/sdk` replaces weak.
    - `port/localized.txt` keeps the game's own copies of libc functions (MSL `memcpy`, `strlen`, a char*-argument `vsnprintf`, ...) private.
    - `gen_aliases.py` now resolves the manifests' aliases against the native symbol table. Trivial destructors map to `port_noop_dtor`.
    - `port/aliases.ld` holds the hand aliases. daDonketu_c's vtable slots use daOts_c's methods, as in the ROM.
  - **portify fixes:** the SDK memory-map bases (`HW_MAIN_MEM`, `HW_DTCM`, ...) go through `DS_ADDR`. TrmpLine's inline constructor and destructor become out-of-line.
  - **Also excluded (libsupc++ defines these):** mwcc's `NMWException.cpp`, `typeinfo.cpp` and `__cxa_vec_delete.cpp`.
  - **mkds platform changes:**
    - Paths are `ux0:data/sm64ds`.
    - The ROM check wants game code ASMP: the decomp is the European ROM (its arm9 matches that dump byte for byte).
    - MSAA is off, because the stock vitaGL lacks MSAA FBOs (`PORT_VGL_MSAA` once vitaGL is built from source).
  - **Open for M3:**
    - Geometry and VRAMCNT register writes still bypass gx3d and `port_io_write`.
    - The card/FS read path talks to hardware.
    - PXI/ARM7 stand-ins.
    - Sound is silent.
    - Saves are no-ops.
- 2026-11-23: **M1 done.** `libsm64ds_game.a` builds from 1431 decomp TUs (`cmake/game.cmake`, Ninja, about 2 minutes). Five TUs, mwcc's `__cxa_vec_*` runtime, are excluded in `port/exclude.txt`; libsupc++ replaces them. What it took, all in `tools/portify*.py` and `port/include/port_prefix.h`, with the decomp untouched:
  - **ABI flags:** VitaSDK GCC defaults to short enums, and mwcc uses `-enum int`, so the build passes `-fno-short-enums`. Platform code that includes game headers must use the same flag. `#pragma pack(4)` gives mwcc's 4-byte alignment for 64-bit members.
  - **Pragmas:** every mwcc `#pragma` is commented out. ARM GCC also understands `#pragma long_calls` but ignores its on/off argument, so every following function type changes.
  - **Block-scope `extern`s with conflicting types** (the decomp views one ROM symbol through several types; 7 TUs) become asm-labelled local aliases of the same symbol.
  - **mwcc's linkage rule:** the first declaration wins. Where a file redeclares something in `extern "C"`, it gets `extern "C++"` instead. The ROM's symbols agree, for example `_Z25Trmp2Spinner_UpdateMatrixPc`.
  - **asm:** whole-function `asm` is removed (107 functions). Statement `asm {}` blocks become `PORT_ASM_REMOVED()`, which traps.
  - **Smaller fixes:** a few text fixes (`tools/portify_fixes.py`). C files that start with `//cpp` compile as C++.
- 2026-11-22: Compile sweep: 1220/1436 decomp TUs compile unchanged with arm-vita-eabi-gcc 15.2. Failures: CPContext static size assert (u64 alignment, ~106 TUs), 77 TUs of mwcc `asm` functions, about 30 C++ issues.
