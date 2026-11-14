/* Embeds the original PE file: its data sections (and code bytes that are read as data, such
 * as jump tables) are needed at their original addresses. Build with -DPE_PATH="\"file\"". */
    .section .rodata
    .balign 16
    .globl pe_blob
    .globl pe_blob_end
pe_blob:
    .incbin PE_PATH
pe_blob_end:
    .byte 0
    .section .note.GNU-stack,"",%progbits
