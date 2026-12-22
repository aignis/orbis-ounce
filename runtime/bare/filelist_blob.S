// Index of the game's files (tools/gen_filelist.py) for the Fios directory listing (P-D35)
    .section .rodata
    .globl filelist_start
    .p2align 4
filelist_start:
    .incbin "out/pd3-gen/filelist.txt"
    .globl filelist_end
filelist_end:
