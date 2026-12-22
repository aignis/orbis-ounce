/* Export an alias from the pinned lift_threads.c translation unit. */
__asm__(".global lift_tramp_sync_slot\n"
        ".hidden lift_tramp_sync_slot\n"
        ".set lift_tramp_sync_slot, g_current_idx");
