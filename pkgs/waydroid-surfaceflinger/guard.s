// Version-specific equivalent of skip-detached-vsync.patch in the 20260927 image.
// No new section, symbol, stack slot or dependency. Offsets from the start of
// the function's reference release block, virtual address 0x1a1e08.
.text
guard:
    ldr x0, [sp, #0x20]       // sp<DisplayDevice>
    cbz x0, token
    add x8, x0, #0x128
    stlr x21, [x8]
    add x1, sp, #0x20
    bl guard + (0x5b2430 - 0x1a1e08) // decStrong(display)
token:
    // x28 is saved in the prologue, unused here, and restored on all exits.
    // Only its zero/nonzero value is used after dropping the reference.
    ldp x28, x8, [sp, #0x20]
    cbz x8, done
    ldr x9, [x8]
    add x1, sp, #0x28
    ldur x9, [x9, #-0x18]
    add x0, x8, x9
    bl guard + (0x5b2430 - 0x1a1e08) // decStrong(token)
done:
    cbz x28, guard + (0x1a1f64 - 0x1a1e08) // unlock and return
