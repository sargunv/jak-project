@ asm_funcs_armv7.S
@ The PS Vita's kernel primitives (ARMv7-A, AAPCS with VFP arguments). On the Vita every GOAL
@ function is native code built ahead of time and called with ordinary C calls, so instead of
@ asm_funcs_arm64.s's call trampolines this has what the GOAL kernel's asm functions need from C:
@ saving and restoring a context (thread switches, catch and throw) and running code on another
@ stack. game/vita/vita_kernel.cpp builds the kernel's functions on these.
@
@ vk_ctx (104 bytes): r4-r11, sp, lr, d8-d15, AAPCS's callee-saved registers.

    .syntax unified
    .arch armv7-a
    .fpu neon
    .arm
    .text

@ int vk_save(vk_ctx* ctx)
@ Saves the context and returns 0, like setjmp. A vk_jump to it returns from here again, with a
@ value that isn't 0.
    .global vk_save
    .type vk_save, %function
    .align 2
vk_save:
    stmia r0!, {r4-r11}
    str sp, [r0], #4
    str lr, [r0], #4
    vstmia r0, {d8-d15}
    mov r0, #0
    bx lr
    .size vk_save, . - vk_save

@ void vk_jump(const vk_ctx* ctx, int value)
@ Returns from the vk_save that saved ctx, with value (1 if value is 0). Never returns.
    .global vk_jump
    .type vk_jump, %function
    .align 2
vk_jump:
    ldmia r0!, {r4-r11}
    ldr sp, [r0], #4
    ldr lr, [r0], #4
    vldmia r0, {d8-d15}
    movs r0, r1
    moveq r0, #1
    bx lr
    .size vk_jump, . - vk_jump

@ uint64_t vk_call_on_stack(void* sp, void* fn, uint64_t a0, uint64_t a1, uint64_t a2)
@ Calls fn(a0, a1, a2) on the stack that ends at sp (a host address, rounded down to 8) and
@ returns its result, back on the caller's stack. The two stacks must not overlap.
    .global vk_call_on_stack
    .type vk_call_on_stack, %function
    .align 2
vk_call_on_stack:
    push {r4, r5, r6, lr}
    mov r4, sp                  @ the caller's stack: a1 at [r4, #16], a2 at [r4, #24]
    ldr r5, [r4, #16]
    ldr r6, [r4, #20]
    bic r0, r0, #7
    ldr r12, [r4, #24]
    str r12, [r0, #-8]!         @ a2 goes on the new stack
    ldr r12, [r4, #28]
    str r12, [r0, #4]
    mov sp, r0
    mov r12, r1
    mov r0, r2                  @ a0
    mov r1, r3
    mov r2, r5                  @ a1
    mov r3, r6
    blx r12
    mov sp, r4
    pop {r4, r5, r6, pc}
    .size vk_call_on_stack, . - vk_call_on_stack

@ void vk_run_on_stack(void* sp, void* fn, void* then, const uint64_t args[8])
@ Moves to the stack that ends at sp (a host address, rounded down to 8), calls
@ fn(args[0], ..., args[7]) there, then calls then() with fn's 64-bit result as its first
@ argument. then must not return (it jumps to a saved context), and neither does this. The old
@ stack isn't touched after the move, so sp can be the top of the stack this runs on: enter-state
@ starts the new state's code at the top of the stack it's running on.
    .global vk_run_on_stack
    .type vk_run_on_stack, %function
    .align 2
vk_run_on_stack:
    bic r0, r0, #7
    sub r0, r0, #48             @ args[2..7] go on the new stack
    add r12, r3, #16
    ldmia r12!, {r4-r11}        @ args[2..5]
    stmia r0, {r4-r11}
    ldmia r12, {r4-r7}          @ args[6..7]
    add r12, r0, #32
    stmia r12, {r4-r7}
    mov sp, r0
    mov r4, r2                  @ then, kept across the call
    mov r12, r1
    ldmia r3, {r0-r3}           @ args[0] in r0:r1, args[1] in r2:r3
    blx r12
    blx r4                      @ then(result)
    udf #0
    .size vk_run_on_stack, . - vk_run_on_stack

    .section .note.GNU-stack,"",%progbits
