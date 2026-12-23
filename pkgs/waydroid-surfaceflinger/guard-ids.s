// getPhysicalDisplayIds, 20260927 arm64 guest. The original code has
// locked mStateLock, reserved space for the token count, and returned
// the default sp at [sp]. Rejoin the original unlock and vector cleanup.
.text
ids:
    ldr x0, [sp]
    ldr w8, [x22, #0x7b8]       // same SmallMap tag checked during reserve
    add x9, x22, #0x780
    ldp x23, x22, [x9]          // heap begin, end
    cbnz w8, range_ready
    add x9, x9, #8              // inline entries follow count
    add x22, x9, x23, lsl #4
    mov x23, x9
range_ready:
    cbnz x0, live
    sub x8, x22, x23
    cmp x8, #16                 // exactly one registered display
    b.ne unlock
    ldp x8, x9, [x23]
    cbnz x8, unlock             // port zero only
    cbz x9, unlock              // non-null binder token
    ldr x9, [sp, #0x18]         // one slot already reserved
    cbz x9, unlock              // never write without storage
    str xzr, [x9], #8
    str x9, [sp, #0x20]
    b unlock
live:
    stur x0, [x29, #-0x10]
    bl ids + (0x11b6dc - 0x1ba50c) // getId
    bic x26, x0, x0, asr #63
    ldur x0, [x29, #-0x10]
    sub x1, x29, #0x10
    bl ids + (0x5b2430 - 0x1ba50c) // decStrong
    mov x8, x26
    b append
next:
    cmp x23, x22
    b.eq unlock
    ldr x8, [x23], #16
    cmp x8, x26
    b.eq next
append:
    ldp x9, x10, [sp, #0x20]    // vector end, capacity
    cmp x9, x10
    b.eq grow
    str x8, [x9], #8
    str x9, [sp, #0x20]
    b next
grow:
    str x8, [sp]                // same temporary ID slot as stock
    add x0, sp, #0x18
    mov x1, sp
    bl ids + (0x106d4c - 0x1ba50c) // vector push_back slow path
    b next
    .org ids + (0x1ba5dc - 0x1ba50c)
unlock:
