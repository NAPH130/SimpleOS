    .section .rodata
    .global ipc_user_begin, ipc_user_end
ipc_user_begin:
    .incbin "ipc_user.bin"
ipc_user_end:

    .section .note.GNU-stack,"",@progbits
