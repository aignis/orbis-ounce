/* Guest arena for the lifted corpus: x28 = arena base, guest address = offset from x28.
 * Layout constants mirror runtime/bare/pd3_entry.c (not edited, used as reference). */
#ifndef LIFT_GUEST_ARENA_H
#define LIFT_GUEST_ARENA_H
#include <stdint.h>
#include <stddef.h>

#define LIFT_GUEST_SIZE  (3584ull * 1024ull * 1024ull) /* = GUEST_SIZE in libc_shims.c / pd3_entry.c */
#ifdef LIFT_PROFILE_ME2
#define LIFT_GUEST_IMAGE_PATH "sdmc:/me2/guest_image.bin"
#define LIFT_GUEST_ELF_PATH "/app0/ME2/LTCG-BioGame.elf"
#else
#define LIFT_GUEST_IMAGE_PATH "sdmc:/me1/guest_image.bin"
#define LIFT_GUEST_ELF_PATH "/app0/ME1/LTCG-BioGame.elf"
#endif
#define LIFT_ARGS_OFF    0x02F00000u
#define LIFT_STACK_OFF   0x02FB0000u
#define LIFT_TLS_OFF     0x02FEF000u

extern uint8_t *guest;              /* defined in lift_hle_platform.c; == x28 */

/* Maps LIFT_GUEST_SIZE bytes (host: mmap NORESERVE; Switch: carved from the svcSetHeapSize
 * override, see lift_guest_arena.c). Sets `guest`. Returns 0 on success, else -errno-ish. */
int lift_arena_map(void);
/* Copies a flat guest image (offsets from 0) into the arena. Returns bytes copied or <0. */
long lift_arena_load_image(const char *path);
/* argc/argv block, self-referential TLS/TCB ([tcb] and [tcb+0x70] = TLS_OFF), stack-guard cell. */
void lift_arena_init_state(void);
#endif
