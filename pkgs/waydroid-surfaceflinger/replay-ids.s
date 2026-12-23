// Replay just the enumeration block, including the existing calls to
// getId, decStrong and vector growth. The harness owns all input objects.
// Each case is a tuple of count, token, display, expected count, first ID,
// followed by the expected first and second output slots (-1 if unused).
.text
.global _start
_start:
    sub sp, sp, #0x900
    add x29, sp, #0x40
    mov x19, #19
    mov x20, #20
    mov x21, #21
    mov x25, #25
    mov x27, xzr                    // map tag
again:
    adr x28, cases
run:
    ldp x9, x10, [x28]
    ldp x11, x12, [x28, #16]
    ldr x13, [x28, #32]
    str x11, [sp]                   // sp<DisplayDevice>
    str xzr, [sp, #0x38]           // getId / decStrong count
    add x22, sp, #0x100
    str w27, [x22, #0x7b8]
    add x14, x22, #0x788
    cbnz x27, heap
    str x9, [x22, #0x780]
    b entries
heap:
    add x14, sp, #0xa0
    add x15, x14, x9, lsl #4
    add x16, x22, #0x780
    stp x14, x15, [x16]
entries:
    stp x13, x10, [x14]
    mov x15, #22
    stp x15, x10, [x14, #16]
    add x23, sp, #0x60
    mov x8, #-1
    stp x8, x8, [x23]
    str x8, [x23, #16]
    cmp x9, #0
    csel x23, xzr, x23, eq
    stp x23, x23, [sp, #0x18]
    add x8, x23, x9, lsl #3
    str x8, [sp, #0x28]
    str x27, [sp, #0x80]
    mov x27, x8
    b block
bad:
    mov x0, #1
    mov x8, #93
    svc #0
.p2align 3
cases:
    .quad 0, 0, 22, 1,  0, 22, -1   // live, unregistered
    .quad 1, 1, 22, 1, 22, 22, -1   // one live
    .quad 1, 1, 22, 2, 11, 22, 11   // grow by one
    .quad 2, 1, 22, 2, 11, 22, 11   // default first
missing:
    .quad 0, 0,  0, 0,  0, -1, -1
    .quad 1, 1,  0, 1,  0,  0, -1
    .quad 1, 0,  0, 0,  0, -1, -1
    .quad 1, 1,  0, 0, 11, -1, -1
    .quad 2, 1,  0, 0,  0, -1, -1
end_cases:

// Provide distinct leaf stubs at the original relative call targets.
grow:
    add x8, sp, #0x18
    cmp x0, x8
    b.ne bad
    ldr x9, [x1]
    ldp x10, x11, [x0, #8]
    cmp x10, x11
    b.ne bad
    cbnz x10, store
    add x10, sp, #0x60
    str x10, [x0]
store:
    str x9, [x10], #8
    stp x10, x10, [x0, #8]
    ret
    .org grow + (0x11b6dc - 0x106d4c)
get_id:
    cbz x0, unexpected_get
    ldr x8, [sp, #0x38]
    cbnz x8, bad
    mov x8, #1
    str x8, [sp, #0x38]
    ret
unexpected_get:
    mov x0, #42
    mov x8, #93
    svc #0
    .org grow + (0x1ba50c - 0x106d4c)
block:
    .incbin "image", 0x1ba50c, (0x1ba5dc - 0x1ba50c)
    // Original mutex unlock boundary
    cmp x19, #19
    b.ne bad
    cmp x20, #20
    b.ne bad
    cmp x21, #21
    b.ne bad
    cmp x25, #25
    b.ne bad
    ldp x8, x9, [sp, #0x18]
    sub x9, x9, x8
    ldp x10, x11, [x28, #16]
    cmp x9, x11, lsl #3
    b.ne bad
    cmp x10, #0
    cset x10, ne
    ldr x8, [sp, #0x38]
    cmp x8, x10, lsl #1
    b.ne bad
    ldp x8, x9, [sp, #0x60]
    ldp x10, x11, [x28, #40]
    cmp x8, x10
    b.ne bad
    cmp x9, x11
    b.ne bad
    ldr x8, [sp, #0x70]
    cmn x8, #1
    b.ne bad
    ldr x27, [sp, #0x80]
    add x28, x28, #56
    adr x8, end_cases
    cmp x28, x8
    b.ne run
    add x27, x27, #1
    cmp x27, #2
    b.ne again
    mov x0, #0
    mov x8, #93
    svc #0

    .org grow + (0x5b2430 - 0x106d4c)
release:
    sub x8, x29, #0x10
    cmp x1, x8
    b.ne wrong
    ldr x8, [sp, #0x38]
    cmp x8, #1
    b.ne wrong
    ldr x8, [x1]
    cmp x0, x8
    b.ne wrong
    ldr x8, [x28, #16]
    cmp x0, x8
    b.ne wrong
    mov x8, #2
    str x8, [sp, #0x38]
    ret
wrong:
    b bad
