@ SPDX-License-Identifier: GPL-3.0-or-later
@ Start-up, exception handlers and macros for the remap programs. Every program includes
@ this file and is assembled twice: with ARM9 defined, then with ARM7 defined.
@
@ Registers the macros own, on both CPUs:
@   r9   the flags both CPUs share (FLAGS)
@   r10  where a prefetch abort returns to (set by `call`)
@   r11  the report port: a store there goes to the log, which the replay compares
@   r12  scratch
@ Both CPUs end by writing a done mark to the report port. A failed `expect` writes the
@ value found and the value wanted to the port at 0x200.

    .arm

#define FLAGS        0x023F0000      /* +0 ARM9 step, +4 ARM7 step, +8 ARM9 data aborts */
#define VICTIM       0x02100000      /* data the programs remap over */
#define ROUTINES     0x02140000      /* code the programs write, protect and call */
#define DTCM_HOME    0x027E0000

#define MOV_R0       0xE3A00000      /* mov r0, #imm8 */
#define BX_LR        0xE12FFF1E
#define THUMB_MOV_R0 0x2000          /* movs r0, #imm8 */
#define THUMB_BX_LR  0x4770

#define DTCM(r)      mcr p15, 0, r, c9, c1, 0
#define ITCM(r)      mcr p15, 0, r, c9, c1, 1
#define CONTROL(r)   mcr p15, 0, r, c1, c0, 0
#define REGION(n, r) mcr p15, 0, r, c6, c##n, 0
#define DATA_PERM(r) mcr p15, 0, r, c5, c0, 2
#define CODE_PERM(r) mcr p15, 0, r, c5, c0, 3
#define DATA_CACHE(r) mcr p15, 0, r, c2, c0, 0
#define CODE_CACHE(r) mcr p15, 0, r, c2, c0, 1
#define WRITE_BUF(r) mcr p15, 0, r, c3, c0, 0

#define CTRL_BASE    0x00050078      /* DTCM and ITCM on, low vectors, unit off */
#define CTRL_PU      0x00000001
#define CTRL_DCACHE  0x00000004
#define CTRL_ICACHE  0x00001000
#define CTRL_DTCM    0x00010000
#define CTRL_ITCM    0x00040000

    .macro tell reg
    str \reg, [r11]
    .endm

    .macro peek addr
    ldr r12, =\addr
    ldr r12, [r12]
    str r12, [r11]
    .endm

    .macro poke addr, value
    ldr r12, =\addr
    ldr r0, =\value
    str r0, [r12]
    .endm

    @ changes the flags
    .macro expect reg, value
    ldr r12, =\value
    cmp \reg, r12
    strne \reg, [r11, #0x200]
    strne r12, [r11, #0x200]
    .endm

    @ the word at addr must be value
    .macro holds addr, value
    ldr r12, =\addr
    ldr r0, [r12]
    tell r0
    expect r0, \value
    .endm

    @ data aborts taken so far
    .macro aborts n
    ldr r0, [r9, #8]
    expect r0, \n
    .endm

    @ calls the routine at the address in reg; a prefetch abort on the way returns here too
    .macro call reg
    adr r10, 9001f
    mov lr, pc                  @ the ARM7 has no blx
    bx \reg
9001:
    .endm

    @ calls the routine at addr, reports r0 and checks it
    .macro run addr, result
    ldr r1, =\addr
    mov r0, #0
    call r1
    tell r0
    expect r0, \result
    .endm

    @ writes `mov r0, #k; bx lr` at addr
    .macro routine addr, k
    ldr r0, =\addr
    ldr r1, =MOV_R0 + \k
    ldr r2, =BX_LR
    stmia r0, {r1, r2}
    .endm

    @ a literal pool in the middle of code
    .macro pool
    b 9004f
    .ltorg
9004:
    .endm

    .global _start
    .text

#ifdef ARM9
_start:
    msr cpsr_c, #0xD3
    ldr sp, =0x02300000         @ supervisor
    msr cpsr_c, #0xD7
    ldr sp, =0x022FF000         @ abort
    msr cpsr_c, #0xDB
    ldr sp, =0x022FE000         @ undefined
    msr cpsr_c, #0xD2
    ldr sp, =0x022FD000         @ IRQ
    msr cpsr_c, #0xDF
    ldr sp, =0x022F0000         @ system
    ldr r0, =vectors
    mov r1, #0                  @ ITCM
    ldmia r0!, {r2-r8, r10}
    stmia r1!, {r2-r8, r10}
    ldmia r0!, {r2-r8, r10}
    stmia r1!, {r2-r8, r10}
    ldr r0, =DTCM_HOME + 0x0A   @ DTCM 16 KB
    DTCM(r0)
    mov r0, #0x20               @ ITCM 32 MB
    ITCM(r0)
    ldr r0, =CTRL_BASE
    CONTROL(r0)
    mov r0, #0x3F               @ region 0: all 4 GB, the rest off
    REGION(0, r0)
    mov r0, #0
    REGION(1, r0)
    REGION(2, r0)
    REGION(3, r0)
    REGION(4, r0)
    REGION(5, r0)
    REGION(6, r0)
    REGION(7, r0)
    DATA_CACHE(r0)
    CODE_CACHE(r0)
    WRITE_BUF(r0)
    ldr r0, =0x33333333         @ every region: read, write, execute
    DATA_PERM(r0)
    CODE_PERM(r0)
    ldr r9, =FLAGS
    ldr r11, =0x05000000        @ palette
    b main9

vectors:
    ldr pc, [pc, #24]
    ldr pc, [pc, #24]
    ldr pc, [pc, #24]
    ldr pc, [pc, #24]
    ldr pc, [pc, #24]
    ldr pc, [pc, #24]
    ldr pc, [pc, #24]
    ldr pc, [pc, #24]
    .word _start, on_undefined, on_swi, on_prefetch_abort
    .word on_data_abort, _start, _start, _start

    @ Reports the faulting instruction and the mode it ran in, then skips it. A load that
    @ may abort is an LDM: the reference writes an unspecified value to the destination of
    @ an aborted LDR or SWP (cases/abort_load.S), which every later comparison would see.
on_data_abort:
    push {r0, r1}
    ldr r0, [r9, #8]
    add r0, r0, #1
    str r0, [r9, #8]
    sub r0, lr, #8
    tell r0
    mrs r1, spsr
    tell r1
    tst r1, #0x20
    pop {r0, r1}
    subseq pc, lr, #4
    subsne pc, lr, #6

on_prefetch_abort:
    tell lr
    movs pc, r10

on_undefined:
    tell lr
    movs pc, lr

    @ returns to the caller in system mode
on_swi:
    push {r0}
    mrs r0, spsr
    orr r0, r0, #0x1F
    msr spsr_cxsf, r0
    pop {r0}
    movs pc, lr
    .ltorg

    .macro done
    ldr r12, =0x600D0009
    str r12, [r11, #0x3FC]
    mcr p15, 0, r12, c7, c0, 4  @ halt: no interrupt is enabled
9002:
    b 9002b
    .ltorg
    .endm

    .macro signal n
    mov r12, #\n
    str r12, [r9]
    .endm

    @ waits for the ARM7 to reach step n; changes the flags
    .macro await n
9003:
    ldr r12, [r9, #4]
    cmp r12, #\n
    blt 9003b
    .endm
#endif

#ifdef ARM7
_start:
    msr cpsr_c, #0xD3
    ldr sp, =0x0380FF80
    msr cpsr_c, #0xD2
    ldr sp, =0x0380FF00
    msr cpsr_c, #0xDF
    ldr sp, =0x0380FE00
    ldr r9, =FLAGS
    ldr r11, =0x06000000        @ no VRAM is mapped to the ARM7: only the log sees it
    b main7
    .ltorg

    .macro done
    ldr r12, =0x600D0007
    str r12, [r11, #0x3FC]
    ldr r0, =0x04000301
    mov r12, #0x80              @ halt
    strb r12, [r0]
9002:
    b 9002b
    .ltorg
    .endm

    .macro signal n
    mov r12, #\n
    str r12, [r9, #4]
    .endm

    @ waits for the ARM9 to reach step n; changes the flags
    .macro await n
9003:
    ldr r12, [r9]
    cmp r12, #\n
    blt 9003b
    .endm
#endif
