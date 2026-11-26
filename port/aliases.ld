/* Hand-written linker aliases, linked after the generated gen/aliases.ld. */

/* daDonketu_c declares CleanupResources and Render, so GCC's vtable names them, but the ROM's
   vtable holds daOts_c's (include/daOts_c.h, slots 3 and 9). The PC port forwards them too. */
PROVIDE(_ZN11daDonketu_c16CleanupResourcesEv = _ZN7daOts_c16CleanupResourcesEv);
PROVIDE(_ZN11daDonketu_c6RenderEv = _ZN7daOts_c6RenderEv);
