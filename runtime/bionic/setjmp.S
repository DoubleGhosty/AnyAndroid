// setjmp, _setjmp, sigsetjmp, longjmp, _longjmp, siglongjmp for the x86_64 code of the
// libraries (System V), in bionic's 32-word jmp_buf: rbx, rbp, r12-r15, the stack pointer after
// the return and the return address in words 0-7; sigsetjmp's savemask in word 8 and the signal
// mask in word 9 (signals.cpp saves and restores it).
        .text

        .globl  aa_bionic_setjmp
        .p2align 4
aa_bionic_setjmp:                       // setjmp(env): the signal mask saved too, as bionic's
        mov     $1, %esi
        jmp     aa_bionic_sigsetjmp

        .globl  aa_bionic__setjmp
        .p2align 4
aa_bionic__setjmp:                      // _setjmp(env): without the signal mask
        xor     %esi, %esi
        // fall through

        .globl  aa_bionic_sigsetjmp
        .p2align 4
aa_bionic_sigsetjmp:                    // sigsetjmp(env, savemask)
        mov     %rsi, 64(%rdi)
        test    %esi, %esi
        jz      1f
        push    %rdi
        call    aa_bionic_save_mask     // System V: env in %rdi, callee-saved registers kept
        pop     %rdi
1:      mov     %rbx, 0(%rdi)
        mov     %rbp, 8(%rdi)
        mov     %r12, 16(%rdi)
        mov     %r13, 24(%rdi)
        mov     %r14, 32(%rdi)
        mov     %r15, 40(%rdi)
        lea     8(%rsp), %rax           // the caller's stack pointer once setjmp has returned
        mov     %rax, 48(%rdi)
        mov     (%rsp), %rax            // the return address
        mov     %rax, 56(%rdi)
        xor     %eax, %eax
        ret

        .globl  aa_bionic_longjmp
        .p2align 4
aa_bionic_longjmp:                      // longjmp(env, value), siglongjmp, _longjmp
        push    %rdi
        push    %rsi
        sub     $8, %rsp
        call    aa_bionic_restore_mask  // the mask back when sigsetjmp saved it
        add     $8, %rsp
        pop     %rsi
        pop     %rdi
        mov     0(%rdi), %rbx
        mov     8(%rdi), %rbp
        mov     16(%rdi), %r12
        mov     24(%rdi), %r13
        mov     32(%rdi), %r14
        mov     40(%rdi), %r15
        mov     48(%rdi), %rsp
        mov     %esi, %eax
        test    %eax, %eax
        jnz     2f
        mov     $1, %eax                // longjmp(env, 0) returns 1
2:      jmp     *56(%rdi)
