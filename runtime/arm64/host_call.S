// A call of a host function (System V AMD64) for AArch64 code (arm64.cpp, ADR-013): arguments
// already converted from AAPCS64 into a HostCall, results written back into it.
//
//   void aa_arm64_host_call(HostCall* c)   (System V: c in %rdi)
//
// HostCall: 0 fn, 8 gpr[6] (%rdi %rsi %rdx %rcx %r8 %r9), 64 xmm[8] (16 bytes each), 192 stack
// (pointer to the 8-byte stack arguments), 200 count, 208 rax, 216 rdx, 224 xmm0, 240 xmm1; 56
// where this call's frame is, for aa_arm64_host_leave (0 before the call and after it); 256 the byte that says
// signals wait for the thread. While the frame is there, signals are delivered where the thread is, like those of
// any host code; those that came just before are, here.
// %al = 8: a variadic callee may read every vector register.
        .text
        .globl  aa_arm64_host_call
        .p2align 4
aa_arm64_host_call:
        push    %rbp
        mov     %rsp, %rbp
        push    %rbx                    // all that the callee preserves, for aa_arm64_host_leave
        push    %r12
        push    %r13
        push    %r14
        push    %r15
        sub     $8, %rsp                // %rsp is 16-byte aligned again
        mov     %rdi, %rbx
        mov     200(%rbx), %rcx
        lea     15(,%rcx,8), %rax
        and     $-16, %rax
        sub     %rax, %rsp
        mov     192(%rbx), %rsi
        xor     %edx, %edx
1:      cmp     %rcx, %rdx
        jae     2f
        mov     (%rsi,%rdx,8), %rax
        mov     %rax, (%rsp,%rdx,8)
        inc     %rdx
        jmp     1b
2:      mov     %rbp, 56(%rbx)
        mov     256(%rbx), %rax
        cmpb    $0, (%rax)
        jne     5f
4:      movdqu  64(%rbx), %xmm0
        movdqu  80(%rbx), %xmm1
        movdqu  96(%rbx), %xmm2
        movdqu  112(%rbx), %xmm3
        movdqu  128(%rbx), %xmm4
        movdqu  144(%rbx), %xmm5
        movdqu  160(%rbx), %xmm6
        movdqu  176(%rbx), %xmm7
        mov     8(%rbx), %rdi
        mov     16(%rbx), %rsi
        mov     24(%rbx), %rdx
        mov     32(%rbx), %rcx
        mov     40(%rbx), %r8
        mov     48(%rbx), %r9
        mov     $8, %eax
        call    *(%rbx)
        movq    $0, 56(%rbx)            // over: aa_arm64_host_leave has nothing to leave any more
        mov     %rax, 208(%rbx)
        mov     %rdx, 216(%rbx)
        movdqu  %xmm0, 224(%rbx)
        movdqu  %xmm1, 240(%rbx)
3:      lea     -40(%rbp), %rsp
        pop     %r15
        pop     %r14
        pop     %r13
        pop     %r12
        pop     %rbx
        pop     %rbp
        ret
5:      call    aa_arm64_deliver_signals
        jmp     4b

//   void aa_arm64_host_leave(HostCall* c)   (System V)
//
// aa_arm64_host_call(c), running further up this stack, returns now, without results; whatever was called
// since is left where it was, as longjmp leaves it. Does not return.
        .globl  aa_arm64_host_leave
        .p2align 4
aa_arm64_host_leave:
        mov     56(%rdi), %rbp
        movq    $0, 56(%rdi)
        jmp     3b

// A host function calling an AArch64 function (arm64.cpp, on_guest_call): entered as that
// function would be, System V arguments in place, the guest function in %r11. The registers go
// into a HostCall on this stack (the caller's stack arguments after the return address), the
// translator runs it (aa_arm64_guest_call), and the results come back in %rax, %rdx, %xmm0, %xmm1.
        .globl  aa_arm64_guest_entry
        .p2align 4
aa_arm64_guest_entry:
        push    %rbp
        mov     %rsp, %rbp
        sub     $272, %rsp              // a HostCall, 16-byte aligned
        mov     %r11, 0(%rsp)
        mov     %rdi, 8(%rsp)
        mov     %rsi, 16(%rsp)
        mov     %rdx, 24(%rsp)
        mov     %rcx, 32(%rsp)
        mov     %r8, 40(%rsp)
        mov     %r9, 48(%rsp)
        movdqu  %xmm0, 64(%rsp)
        movdqu  %xmm1, 80(%rsp)
        movdqu  %xmm2, 96(%rsp)
        movdqu  %xmm3, 112(%rsp)
        movdqu  %xmm4, 128(%rsp)
        movdqu  %xmm5, 144(%rsp)
        movdqu  %xmm6, 160(%rsp)
        movdqu  %xmm7, 176(%rsp)
        lea     16(%rbp), %rax          // the caller's stack arguments
        mov     %rax, 192(%rsp)
        mov     %rsp, %rdi
        call    aa_arm64_guest_call
        mov     208(%rsp), %rax
        mov     216(%rsp), %rdx
        movdqu  224(%rsp), %xmm0
        movdqu  240(%rsp), %xmm1
        leave
        ret
