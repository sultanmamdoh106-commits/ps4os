/*
 * boot.S - ps4os
 *
 * Stage 1: Multiboot 1 header (flat binary, a.out kludge) + 32-bit entry.
 *          The code builds a 1 GiB identity map with 2 MiB pages, switches
 *          to long mode (x86_64) and calls the Rust kernel entry `kmain`.
 * Stage 2: ISR stubs (exceptions 0..31, IRQs 32..47) that call isr_handler.
 */

.set MB_MAGIC,    0x1BADB002
.set MB_FLAGS,    0x00010003          /* PAGE_ALIGN | MEMORY_INFO | AOUT_KLUDGE */
.set MB_CHECKSUM, -(MB_MAGIC + MB_FLAGS)
.set MB_BASE,     0x100000

.section .boot, "awx"
.align 4
mb_header:
    .long MB_MAGIC
    .long MB_FLAGS
    .long MB_CHECKSUM
    .long MB_BASE                     /* header_addr   */
    .long MB_BASE                     /* load_addr    */
    .long _load_end                   /* load_end_addr */
    .long _bss_end                    /* bss_end_addr  */
    .long _start32                    /* entry_addr    */

.section .text.boot, "ax"
.code32
.global _start32
_start32:
    cli
    movl %ebx, mb_info_phys           /* save Multiboot info pointer */

    /* Clear the boot page tables (pml4, pdpt, pd) */
    movl $boot_pml4, %edi
    xorl %eax, %eax
    movl $(4096 / 4), %ecx
    rep stosl
    movl $boot_pdpt, %edi
    movl $(4096 / 4), %ecx
    rep stosl
    movl $boot_pd, %edi
    movl $(4096 / 4), %ecx
    rep stosl

    /* PML4[0] -> PDPT, PDPT[0] -> PD */
    movl $boot_pdpt, %eax
    orl $0x3, %eax                    /* present | writable */
    movl %eax, boot_pml4
    movl $boot_pd, %eax
    orl $0x3, %eax
    movl %eax, boot_pdpt

    /* Identity map 0 .. 1 GiB with 512 x 2 MiB pages */
    xorl %ecx, %ecx
    movl $boot_pd, %edi
1:
    movl %ecx, %eax
    shll $21, %eax
    orl $0x83, %eax                   /* present | writable | PS (2 MiB) */
    movl %eax, (%edi)
    addl $8, %edi
    incl %ecx
    cmpl $512, %ecx
    jb 1b

    /* CR4.PAE = 1 */
    movl %cr4, %eax
    orl $(1 << 5), %eax
    movl %eax, %cr4

    /* CR3 = PML4 */
    movl $boot_pml4, %eax
    movl %eax, %cr3

    /* EFER.LME = 1 */
    movl $0xC0000080, %ecx
    rdmsr
    orl $(1 << 8), %eax
    wrmsr

    /* CR0.PG = 1 and CR0.PE = 1 */
    movl %cr0, %eax
    orl $0x80000001, %eax
    movl %eax, %cr0

    lgdt gdt64_desc
    ljmp $0x08, $_start64

.code64
_start64:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss

    movabsq $_stack_top, %rsp
    xorq %rbp, %rbp
    xorq %rdi, %rdi
    movl mb_info_phys(%rip), %edi     /* arg0 = multiboot info pointer */
    call kmain

2:
    cli
    hlt
    jmp 2b

/* ------------------------------------------------------------------ */
/* ISR stubs                                                          */
/* ------------------------------------------------------------------ */
.section .text
.macro ISR_NOERR num
.global isr_\num
isr_\num:
    pushq $0
    pushq $\num
    jmp isr_common
.endm

.macro ISR_ERR num
.global isr_\num
isr_\num:
    pushq $\num
    jmp isr_common
.endm

ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

ISR_NOERR 32
ISR_NOERR 33
ISR_NOERR 34
ISR_NOERR 35
ISR_NOERR 36
ISR_NOERR 37
ISR_NOERR 38
ISR_NOERR 39
ISR_NOERR 40
ISR_NOERR 41
ISR_NOERR 42
ISR_NOERR 43
ISR_NOERR 44
ISR_NOERR 45
ISR_NOERR 46
ISR_NOERR 47

isr_common:
    pushq %rax
    pushq %rbx
    pushq %rcx
    pushq %rdx
    pushq %rsi
    pushq %rdi
    pushq %rbp
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15

    movq %rsp, %rdi                   /* arg0 = TrapFrame* */
    call isr_handler                  /* returns new RSP in RAX */
    movq %rax, %rsp

    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rbp
    popq %rdi
    popq %rsi
    popq %rdx
    popq %rcx
    popq %rbx
    popq %rax
    addq $16, %rsp                    /* drop vector + error code */
    iretq

/* ------------------------------------------------------------------ */
/* Read-only data                                                     */
/* ------------------------------------------------------------------ */
.section .rodata
.align 8
gdt64:
    .quad 0x0000000000000000          /* 0x00: null */
    .quad 0x00AF9A000000FFFF          /* 0x08: 64-bit kernel code */
    .quad 0x00AF92000000FFFF          /* 0x10: kernel data */
gdt64_end:
gdt64_desc:
    .word gdt64_end - gdt64 - 1
    .quad gdt64

.align 8
.global isr_stub_table
isr_stub_table:
    .quad isr_0
    .quad isr_1
    .quad isr_2
    .quad isr_3
    .quad isr_4
    .quad isr_5
    .quad isr_6
    .quad isr_7
    .quad isr_8
    .quad isr_9
    .quad isr_10
    .quad isr_11
    .quad isr_12
    .quad isr_13
    .quad isr_14
    .quad isr_15
    .quad isr_16
    .quad isr_17
    .quad isr_18
    .quad isr_19
    .quad isr_20
    .quad isr_21
    .quad isr_22
    .quad isr_23
    .quad isr_24
    .quad isr_25
    .quad isr_26
    .quad isr_27
    .quad isr_28
    .quad isr_29
    .quad isr_30
    .quad isr_31
    .quad isr_32
    .quad isr_33
    .quad isr_34
    .quad isr_35
    .quad isr_36
    .quad isr_37
    .quad isr_38
    .quad isr_39
    .quad isr_40
    .quad isr_41
    .quad isr_42
    .quad isr_43
    .quad isr_44
    .quad isr_45
    .quad isr_46
    .quad isr_47

/* ------------------------------------------------------------------ */
/* Boot page tables and saved Multiboot pointer                       */
/* ------------------------------------------------------------------ */
.section .bss
.align 4096
.global boot_pml4
boot_pml4:
    .space 4096
.global boot_pdpt
boot_pdpt:
    .space 4096
.global boot_pd
boot_pd:
    .space 4096

.align 4
.global mb_info_phys
mb_info_phys:
    .space 4
