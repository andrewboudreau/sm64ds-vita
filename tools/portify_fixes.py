"""Hand fixes portify.py applies to its copy of the decomp, for things mwcc accepts and GCC does not.

TEXT_FIXES: path -> [(old, new)]. Each `old` must occur exactly once, or portify stops: a fix that no
longer applies is noticed instead of silently skipped.

CXX_LINKAGE: path -> names. The file declares these with C++ linkage first and then again inside an
`extern "C"` block. mwcc keeps the first linkage (the ROM's symbols are the mangled C++ names, e.g.
_Z25Trmp2Spinner_UpdateMatrixPc), while GCC rejects the redeclaration. portify gives every
declaration of the name inside an `extern "C"` block an explicit `extern "C++"`.
"""

TEXT_FIXES = {
    # The SDK's memory-map bases: code builds addresses from them with arithmetic
    # (HW_MAIN_MEM + 0x007ffc00, HW_DTCM + 0x3fc0), which the cast rewrite cannot see. On the Vita
    # each DS area is a platform block (g_ds_off). DTCM's raw-addressed top (stacks, interrupt check
    # word) lives in the main-RAM block at its DS address; its named data is native (gen_romdata).
    "include/nitro/hw/mmap_global.h": [
        ("#define HW_PLTT        0x05000000", "#define HW_PLTT        DS_ADDR(0x05000000)"),
        ("#define HW_BG_PLTT     0x05000000", "#define HW_BG_PLTT     DS_ADDR(0x05000000)"),
        ("#define HW_OBJ_PLTT    0x05000200", "#define HW_OBJ_PLTT    DS_ADDR(0x05000200)"),
        ("#define HW_DB_BG_PLTT  0x05000400", "#define HW_DB_BG_PLTT  DS_ADDR(0x05000400)"),
        ("#define HW_DB_OBJ_PLTT 0x05000600", "#define HW_DB_OBJ_PLTT DS_ADDR(0x05000600)"),
        ("#define HW_OAM    0x07000000", "#define HW_OAM    DS_ADDR(0x07000000)"),
        ("#define HW_DB_OAM 0x07000400", "#define HW_DB_OAM DS_ADDR(0x07000400)"),
        ("#define HW_MAIN_MEM  0x02000000", "#define HW_MAIN_MEM  DS_ADDR(0x02000000)"),
        ("#define HW_REG_BASE  0x04000000", "#define HW_REG_BASE  DS_ADDR(0x04000000)"),
        ("#define HW_DTCM      ((u32)SDK_AUTOLOAD_DTCM_START)", "#define HW_DTCM      ((u32)DS_ADDR(0x023c0000))"),
    ],
    # The VRAM bases the BG and OBJ pointer getters add offsets to (G2_GetBG0CharPtr: HW_BG_VRAM + the char base).
    "include/nitro/gx/gx_bgcnt.h": [
        ("#define HW_BG_VRAM     0x06000000", "#define HW_BG_VRAM     DS_ADDR(0x06000000)"),
        ("#define HW_DB_BG_VRAM  0x06200000", "#define HW_DB_BG_VRAM  DS_ADDR(0x06200000)"),
        ("#define HW_OBJ_VRAM    0x06400000", "#define HW_OBJ_VRAM    DS_ADDR(0x06400000)"),
        ("#define HW_DB_OBJ_VRAM 0x06600000", "#define HW_DB_OBJ_VRAM DS_ADDR(0x06600000)"),
    ],
    # Register addresses the code casts itself, `*(volatile u64 *)REG_DIV_NUMER_ADDR`, which the cast rewrite
    # cannot see. The divider and square-root results are computed when read (port/sdk/hw.c), as on the DS
    # they are ready by the time the game reads them.
    "include/nitro/hw/registers.h": [
        ("((u32)0x040000e0 + ((channel) << 2))", "((u32)DS_ADDR(0x040000e0 + ((channel) << 2)))"),
        ("#define REG_EDGE_COLOR_ADDR 0x04000330", "#define REG_EDGE_COLOR_ADDR DS_ADDR(0x04000330)"),
        ("#define REG_FOG_TABLE_ADDR  0x04000360", "#define REG_FOG_TABLE_ADDR  DS_ADDR(0x04000360)"),
        ("#define REG_TOON_TABLE_ADDR 0x04000380", "#define REG_TOON_TABLE_ADDR DS_ADDR(0x04000380)"),
        ("#define REG_DIV_NUMER_ADDR     0x04000290", "#define REG_DIV_NUMER_ADDR     DS_ADDR(0x04000290)"),
        ("#define REG_DIV_DENOM_ADDR     0x04000298", "#define REG_DIV_DENOM_ADDR     DS_ADDR(0x04000298)"),
        ("#define REG_DIV_RESULT_ADDR    0x040002a0", "#define REG_DIV_RESULT_ADDR    ((unsigned long) port_cp_div())"),
        ("#define REG_DIVREM_RESULT_ADDR 0x040002a8", "#define REG_DIVREM_RESULT_ADDR ((unsigned long) port_cp_div() + 8)"),
        ("#define REG_SQRT_RESULT        (*(volatile u32 *)0x040002b4)", "#define REG_SQRT_RESULT        (*(volatile u32 *)port_cp_sqrt())"),
        ("#define REG_SQRT_PARAM_ADDR    0x040002b8", "#define REG_SQRT_PARAM_ADDR    DS_ADDR(0x040002b8)"),
    ],
    # mwcc does not pack the chars after a bitfield into its int unit: state is 8 bytes, error at +5.
    "include/file_struc.h": [
        ("    unsigned int free_buffer : 1;\n    unsigned char eof;",
         "    unsigned int free_buffer : 1;\n    unsigned int : 0; /* PORT: mwcc layout */\n    unsigned char eof;"),
    ],
    # C++ rejects a typedef name that equals its own tag with a cv-qualifier added.
    "include/nitro/os/spinLock.h": [
        ("typedef volatile struct OSLockWord {", "typedef struct OSLockWord { /* PORT: volatile dropped for C++ */"),
    ],
    # Classes keep Vector3 members in anonymous unions. C++11 deletes the default ctor/dtor of a union
    # whose member has a user-provided one. Both were empty, so defaulting them keeps the behaviour.
    "include/types.h": [
        ("    ~Vector3() {}\n", "    ~Vector3() = default; /* PORT: trivial, so unions may hold it */\n"),
        ("    Vector3() {}\n", "    Vector3() = default; /* PORT */\n"),
    ],
    # A goto jumps past two initialised locals to the function's tail; mwcc allows it.
    "src/game/actors/d_a_bombking.cpp": [
        ("    daPly_c *other = this->mTalkingPlayer;\n    if (other == 0) goto done;\n    if ((unsigned short)(other->mStateFlags & 0x800) != 0) goto done;",
         "    { /* PORT: scope the locals the gotos jump past */\n    daPly_c *other = this->mTalkingPlayer;\n    if (other == 0) goto done;\n    if ((unsigned short)(other->mStateFlags & 0x800) != 0) goto done;"),
        ("    KingBobOmb_SetState(&data_ov078_0212705c);\ndone:\n    return 1;",
         "    KingBobOmb_SetState(&data_ov078_0212705c);\n    }\ndone:\n    return 1;"),
    ],
    "src/game/player/d_a_ply_methods.cpp": [
        # ret0 only returns 0; the first goto jumps past initialised locals.
        ("    } else if (c != 0x22) {\n        goto ret0;\n    }\n\n    int val = mSurfaceType;",
         "    } else if (c != 0x22) {\n        return 0; /* PORT: was goto ret0 */\n    }\n\n    int val = mSurfaceType;"),
        # The TU's static initializer is a plain function the file registers itself, with a pointer in mwcc's pinit
        # section (the DS .ctor table). portify comments the #pragma out, so the pointer goes in .init_array, which
        # tools/ctor_launcher.sh turns into ov002's constructor list. Without it the player's file handles (the stage
        # wipe models among them) keep file id 0, which is overlay 0's code.
        # The ROM spells `new Vector3[50]` as __cxa_vec_new with an 8-byte cookie, which its delete[] honours. Here
        # that call reaches libsupc++ (the host heap: only operator new/delete are renamed to the game heap) and
        # types.h's Vector3 is trivial, so CleanupResources' `delete[] mTrailPos` freed a host pointer into the DS
        # heap when the intro ended. The structors are empty: one plain game-heap array, no cookie.
        ("    mTrailPos = (Vector3 *)__cxa_vec_new(0x32, 0xc, 8, (void (*)(void *))func_0203d384,\n"
         "                                         (void (*)(void *))_ZN7Vector3D1Ev);",
         "    mTrailPos = (Vector3 *)::operator new[](0x32 * 0xc); /* PORT: was __cxa_vec_new with a cookie */"),
        ("static void (*p__sinit_ov002_021019d0)(void) = __sinit_ov002_021019d0;",
         "__attribute__((section(\".init_array\"), used)) /* PORT: mwcc pinit */\n"
         "static void (*p__sinit_ov002_021019d0)(void) = __sinit_ov002_021019d0;"),
    ],
    # mwcc emits a used inline body out of line, where the trampoline scenes' TUs link to it. GCC
    # emits an inline body only where it is not inlined everywhere, so make these two ordinary.
    "src/minigames/unit020cd744.cpp": [
        ("inline TrmpLine::~TrmpLine() {}", "TrmpLine::~TrmpLine() {} /* PORT: was inline */"),
        ("inline TrmpLine::TrmpLine() {", "TrmpLine::TrmpLine() { /* PORT: was inline */"),
    ],
    "src/unnamed/arm9/0206/func_02064fe8.c": [
        ("    return q + 1 - dst;", "    return q + 1 - (char *)dst;"),
    ],
    # Stage code loads palettes with a bare hardware address, LoadFileAt(0x980b, 0x5000000): the address is an int
    # argument, which the cast rewrite cannot see. A DS address (below 0x10000000; host ones are higher) is
    # translated where every caller passes it.
    "src/LoadFileAt.c": [
        ("    return func_02018270(handle, dest, -1);",
         "    if ((unsigned)dest < 0x10000000u) dest = (int)DS_ADDR(dest); /* PORT */\n"
         "    return func_02018270(handle, dest, -1);"),
    ],
    # Widescreen: the actor view test (dActor_c::BeforeBehavior asks the clipper per actor) covers the side columns
    # too, or actors there are not drawn and pop in at the 4:3 edge. g_port_aspect is the display's (platform/frame.c);
    # the 4:3 picture is narrowed into it, so the frustum widens by display / 4:3.
    "src/engine/collision/d_clipper.cpp": [
        ("    fx32 halfWidth = FX_MUL(mAspectRatio, halfHeight);",
         "    fx32 halfWidth = FX_MUL(mAspectRatio, halfHeight);\n"
         "    { extern int g_port_aspect; /* PORT: widescreen */\n"
         "      if (g_port_aspect > 0x1555) halfWidth = (fx32)((long long)halfWidth * g_port_aspect / 0x1555); }"),
    ],
    # pPwork is `((MB_CommPWork *)mbc)`: mwcc allows assigning through the cast.
    "src/engine/mb/MB_Parent.c": [
        ("        pPwork = NULL;", "        mbc = NULL; /* PORT: was pPwork = NULL */"),
    ],
    # GoBehindPlayer hands func_0200c66c an uninitialized view slot (as the ROM does), which it reads as a view
    # object when the floor names no camera area. On the DS the stack garbage is readable memory; here it faulted
    # (entering the Bob-omb Battlefield painting room, view = 0xffcf143b). Its other caller starts the slot at zero.
    "src/engine/view/d_camera.cpp": [
        ("    slot4 = (int)mMode;\n    slotc = 0;\n",
         "    slot4 = (int)mMode;\n    slotc = 0;\n    slot8 = 0; /* PORT: uninitialized in the ROM */\n"),
    ],
}

CXX_LINKAGE = {
    "src/Vec3_VertAngle.cpp": ["Vec3_VertAngle"],
    "src/minigames/d_s_mg_m_carlo.cpp": ["MgCoins_Draw", "MgCoins_Update", "MgCoins_Reset", "MgCoins_StartPayout"],
    "src/minigames/d_mg3d_esp_anim_set.cpp": ["Mg_SetNextBanner"],
    "src/minigames/d_s_mg_hanachan_methods.cpp": ["Hana_LoadBackground"],
    "src/minigames/d_s_mg_trampoline2.cpp": [
        "Trmp2Spinner_UpdateMatrix", "Jump2Popup_UpdateAll", "Trmp2Spinner_LoadAll", "Trmp2Spinner_InitAll",
        "Trmp2Spinner_HideAll", "Trmp2Spinner_UpdateAll", "Trmp2Spinner_UpdateMatricesAll"],
    "src/minigames/unit020b2c84.cpp": [
        "sMgBannerSprites", "sBannerSetupTable", "sBannerUpdateTable", "sBannerDrawTable", "sMgBannerFiles"],
    "src/game/stages/d_s_entry_entry.cpp": ["EntryMeshHandlers"],
    "src/game/player/d_a_ply_methods.cpp": ["data_ov002_0211073c", "data_ov002_0211075c"],
    "src/game/actors/d_a_demo.cpp": ["data_ov002_02110f34", "data_ov002_02110e4c", "data_ov002_02110ebc"],
}
