    .section .rodata
    .global expected_blob
    .global expected_blob_end
expected_blob:
    .incbin EXPECTED_PATH
expected_blob_end:
    .byte 0
#if defined(__linux__) && defined(__ELF__)
    .section .note.GNU-stack,"",%progbits
#endif
