    .section .rodata
    .global sched_user_begin, sched_user_end
sched_user_begin:
    .incbin "sched_user.bin"
sched_user_end:

    .section .note.GNU-stack,"",@progbits
