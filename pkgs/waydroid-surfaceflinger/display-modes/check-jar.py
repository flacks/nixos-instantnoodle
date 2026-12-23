"""Execute the policy prologue in both actual DEX files with synthetic registers."""
from struct import unpack_from
import sys
from zipfile import ZipFile


def policy(dex, base, settings, matching):
    # PC 0x147..0x15a. Stop at range comparison, retry, or normal continuation.
    regs = {11: {0x65FD: {0x6407: base}}, 12: -1, 15: settings}
    pc = 0x147
    calls = 0
    for _ in range(20):
        if pc in (0x15B, 0x18B, 0x192):
            return pc, calls
        op, arg, word = unpack_from("<BBH", dex, 0x4FFA20 + 2 * pc)
        a, b = arg & 15, arg >> 4
        if op in (0x52, 0x54):  # iget, iget-object
            if regs[b] is None:
                if word == 0x110E and pc == 0x14D:
                    return "null defaultMode", calls
                raise AssertionError(pc)
            regs[a] = regs[b][word]
        elif op == 0x38:  # if-eqz
            if regs[arg] is None:
                pc += word
                continue
        elif op in (0x32, 0x33):  # if-eq, if-ne
            if (regs[a] == regs[b]) == (op == 0x32):
                pc += word
                continue
        elif op == 0x70:  # invoke-direct
            assert (arg, word, dex[0x4FFA20 + 2 * pc + 4:0x4FFA20 + 2 * pc + 6]) == (
                0x20, 0xC10F, b"\x6b\x00")
            assert regs[6] == 0
            calls += 1
            pc += 3
            continue
        elif op == 0x0A:  # move-result
            assert calls == 1
            regs[arg] = matching
            pc += 1
            continue
        else:
            raise AssertionError((pc, op))
        pc += 2
    raise AssertionError("No policy decision")


if not __debug__:
    raise RuntimeError("Checks require assertions")
with ZipFile(sys.argv[1]) as old, ZipFile(sys.argv[2]) as new:
    assert old.namelist() == new.namelist()
    for name in old.namelist()[1:]:
        assert old.read(name) == new.read(name)
    original, trial = old.read("classes.dex"), new.read("classes.dex")
assert len(original) == len(trial)
for start, end in [(0, 8), (32, 0x4FFCAE), (0x4FFCD2, 0x66D1C2), (0x66D1C6, len(trial))]:
    assert original[start:end] == trial[start:end]
for base in (-1, 100, 101):
    for matching in (-1, 100, 101):
        for settings in (None, {0x110E: 0}):
            if base == -1:
                expected = (0x192, 0)
            elif settings is None:
                expected = (0x18B, 0)
            else:
                expected = (0x15B if base == matching else 0x18B, 1)
            assert policy(trial, base, settings, matching) == expected
            if settings is None and base != -1:
                expected = ("null defaultMode", 0)
            assert policy(original, base, settings, matching) == expected
print("PASS original null read, trial retry, normal lookup and initial mode (18 pairs)")
