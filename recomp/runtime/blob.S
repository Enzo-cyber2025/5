/* Embeds the original PE file: its data sections (and code bytes that are read as data, such
 * as jump tables) are needed at their original addresses. Build with -DPE_PATH="\"file\"". */
    .section .rodata
    .balign 16
#ifndef PE_SYM            /* a recompiled library: -DPE_SYM=pe_blob_NAME -DPE_SYM_END=pe_blob_NAME_end */
#define PE_SYM pe_blob
#define PE_SYM_END pe_blob_end
#endif
    .globl PE_SYM
    .globl PE_SYM_END
PE_SYM:
    .incbin PE_PATH
PE_SYM_END:
    .byte 0
    .section .note.GNU-stack,"",%progbits
