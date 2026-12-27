// Accesses to the guest's memory that may fault (arm64.cpp): one processor access each, whose fault does not end
// the process. An exception between aa_arm64_memory and aa_arm64_memory_end makes the function return at once with
// what it says (on_exception): aa_arm64_memory_fault, or its form for the exchange of 16 bytes.
//
//   Access aa_arm64_loadN(uint64_t at, void* to)
//   Access aa_arm64_storeN(uint64_t at, const void* from)
//   Access aa_arm64_exchangeN(uint64_t at, void* expected, const void* value)
//
// System V: at in %rdi, %rsi, %rdx; Access in %rax (0: done) and %rdx (exchange: 1 when it was written). An
// exchange leaves in `expected` what the memory held.
        .text
        .globl  aa_arm64_memory
        .p2align 4
aa_arm64_memory:

        .globl  aa_arm64_load1
aa_arm64_load1:
        movzbl  (%rdi), %eax
        mov     %al, (%rsi)
        xor     %eax, %eax
        ret
        .globl  aa_arm64_load2
aa_arm64_load2:
        movzwl  (%rdi), %eax
        mov     %ax, (%rsi)
        xor     %eax, %eax
        ret
        .globl  aa_arm64_load4
aa_arm64_load4:
        mov     (%rdi), %eax
        mov     %eax, (%rsi)
        xor     %eax, %eax
        ret
        .globl  aa_arm64_load8
aa_arm64_load8:
        mov     (%rdi), %rax
        mov     %rax, (%rsi)
        xor     %eax, %eax
        ret
        .globl  aa_arm64_load16
aa_arm64_load16:
        movdqu  (%rdi), %xmm0
        movdqu  %xmm0, (%rsi)
        xor     %eax, %eax
        ret

        .globl  aa_arm64_store1
aa_arm64_store1:
        mov     (%rsi), %al
        mov     %al, (%rdi)
        xor     %eax, %eax
        ret
        .globl  aa_arm64_store2
aa_arm64_store2:
        mov     (%rsi), %ax
        mov     %ax, (%rdi)
        xor     %eax, %eax
        ret
        .globl  aa_arm64_store4
aa_arm64_store4:
        mov     (%rsi), %eax
        mov     %eax, (%rdi)
        xor     %eax, %eax
        ret
        .globl  aa_arm64_store8
aa_arm64_store8:
        mov     (%rsi), %rax
        mov     %rax, (%rdi)
        xor     %eax, %eax
        ret
        .globl  aa_arm64_store16
aa_arm64_store16:
        movdqu  (%rsi), %xmm0
        movdqu  %xmm0, (%rdi)
        xor     %eax, %eax
        ret

        .globl  aa_arm64_exchange1
aa_arm64_exchange1:
        mov     (%rsi), %al
        mov     (%rdx), %cl
        lock cmpxchg %cl, (%rdi)
        mov     %al, (%rsi)
        jmp     1f
        .globl  aa_arm64_exchange2
aa_arm64_exchange2:
        mov     (%rsi), %ax
        mov     (%rdx), %cx
        lock cmpxchg %cx, (%rdi)
        mov     %ax, (%rsi)
        jmp     1f
        .globl  aa_arm64_exchange4
aa_arm64_exchange4:
        mov     (%rsi), %eax
        mov     (%rdx), %ecx
        lock cmpxchg %ecx, (%rdi)
        mov     %eax, (%rsi)
        jmp     1f
        .globl  aa_arm64_exchange8
aa_arm64_exchange8:
        mov     (%rsi), %rax
        mov     (%rdx), %rcx
        lock cmpxchg %rcx, (%rdi)
        mov     %rax, (%rsi)
1:      setz    %dl
        movzbl  %dl, %edx
        mov     $0, %eax
        ret

        .globl  aa_arm64_exchange16
aa_arm64_exchange16:
        mov     %rbx, %r8               // kept by the callee, for both ends
        mov     (%rdx), %rbx
        mov     8(%rdx), %rcx
        mov     (%rsi), %rax
        mov     8(%rsi), %rdx
        lock cmpxchg16b (%rdi)
        mov     %rax, (%rsi)
        mov     %rdx, 8(%rsi)
        mov     %r8, %rbx
        jmp     1b

        .globl  aa_arm64_memory_end
aa_arm64_memory_end:

        .globl  aa_arm64_exchange16_fault
aa_arm64_exchange16_fault:
        mov     %r8, %rbx
        .globl  aa_arm64_memory_fault
aa_arm64_memory_fault:
        ret
