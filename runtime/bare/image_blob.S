// Embeds Codex's verified guest image (P-C1) into the test ELF.
// The runtime copies it into its own guest buffer so `x28` can point at any host base.

    .section .rodata
    .globl me1_image_start
    .globl me1_image_end
    .p2align 12
me1_image_start:
    .incbin "out/codex-guest/verified/image.bin"
me1_image_end:
