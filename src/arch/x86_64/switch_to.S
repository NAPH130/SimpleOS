    .text
    .global switch_to
    .type switch_to, @function
switch_to:
    # rdi 指向当前任务的 TaskContext，rsi 指向目标任务的 TaskContext。
    # 依据 System V AMD64 调用约定，只需在栈上保存被调用者保存寄存器；
    # 返回地址已由 call 指令压在栈顶，切栈后的 ret 会恢复目标任务的执行点。
    pushq %rbx
    pushq %rbp
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)

    movq (%rsi), %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbp
    popq %rbx
    ret
    .size switch_to, .-switch_to

    .section .note.GNU-stack,"",@progbits
