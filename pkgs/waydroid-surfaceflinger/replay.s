// Isolated AArch64 ABI regression test. Point the callback at test objects,
// execute the image's release block verbatim and check both outgoing edges.
// The program never loads any Android library or contacts a running service.
.text
.global _start
_start:
    sub sp, sp, #0x200
    mov x19, sp
    mov x21, #12345
    mov x22, #71
    mov x23, #138
    mov x24, #79
    mov x25, #99
    mov x26, #109
    mov x27, #41
    mov x28, #-1
    mov x20, #0                    // bits 0 and 1 record releases
    ldr x9, [sp, #0x200]           // argc = 1 + (token | display << 1)
    sub x29, x9, #1
    add x9, sp, #0x90
    tst x29, #2
    csel x9, x9, xzr, ne
    str x9, [sp, #0x20]
    str xzr, [sp, #(0x90+0x128)]   // timestamp
    add x9, sp, #0x68
    add x10, sp, #0x88
    str x10, [x9]                  // dummy token vtable
    mov x10, #8
    str x10, [sp, #0x70]           // base-class offset
    tst x29, #1
    csel x9, x9, xzr, ne
    str x9, [sp, #0x28]
    b release
bad:
    mov x0, #1
    mov x8, #93
    svc #0
release:
    .incbin "image", 0x1a1e08, (0x1a1e40-0x1a1e08)
    // Fallthrough must continue a live sample.
    tbz x29, #1, bad
    ldr x9, [sp, #(0x90+0x128)]
    cmp x9, x21
    b.ne bad
    b check
    .org release + (0x1a1f64-0x1a1e08)
    // The unlock path must only run for a discarded sample.
    tbnz x29, #1, bad
    ldr x9, [sp, #(0x90+0x128)]
    cbnz x9, bad
check:
    cmp x20, x29
    b.ne bad
    cmp sp, x19
    b.ne bad
    mov x9, #12345
    cmp x21, x9
    b.ne bad
    cmp x22, #71
    b.ne bad
    cmp x23, #138
    b.ne bad
    cmp x24, #79
    b.ne bad
    cmp x25, #99
    b.ne bad
    cmp x26, #109
    b.ne bad
    cmp x27, #41
    b.ne bad
    mov x0, #0
    mov x8, #93
    svc #0

    .org release + (0x5b2430-0x1a1e08)
    // RefBase::decStrong stub. Check the receiver and matching owner
    // pointer, timestamp ordering, and exactly one release per reference.
    add x9, sp, #0x20
    cmp x1, x9
    b.ne token
    add x9, sp, #0x90
    cmp x0, x9
    b.ne badref
    cbnz x20, badref
    ldr x9, [sp, #(0x90+0x128)]
    cmp x9, x21
    b.ne badref
    orr x20, x20, #2
    b finish
token:
    add x9, sp, #0x28
    cmp x1, x9
    b.ne badref
    add x9, sp, #0x70
    cmp x0, x9
    b.ne badref
    tbnz x20, #0, badref
    orr x20, x20, #1
finish:
    mov x0, xzr
    mov x8, xzr
    ret
badref:
    b bad
