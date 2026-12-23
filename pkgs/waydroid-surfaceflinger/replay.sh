set -euo pipefail
ulimit -c 0
for src in original guarded; do
    cp "$src" image
    llvm-mc -triple=aarch64-linux-android -filetype=obj "$1" -o replay.o
    ld.lld -m aarch64elf -static -o simulate replay.o
    # argc minus one encodes the presence of a token and display, respectively.
    for token in 0 1; do
        args=()
        if ((token)); then args+=(token); fi
        if [[ "$src" == original ]]; then
            rc=0
            qemu-aarch64 -strace ./simulate "${args[@]}" 2>trace || rc=$?
            test "$rc" = 139
            grep -E 'SIGSEGV .*si_addr=0x0*128\}' trace
        else
            qemu-aarch64 ./simulate "${args[@]}"
        fi
        qemu-aarch64 ./simulate "${args[@]}" display present
    done
    echo "PASS $src display present/absent with and without a token"
    llvm-mc -triple=aarch64-linux-android -filetype=obj "$2" -o ids-replay.o
    ld.lld -m aarch64elf -static -o simulate-ids ids-replay.o
    rc=0
    qemu-aarch64 ./simulate-ids || rc=$?
    if [[ "$src" == original ]]; then
        test "$rc" = 42  # getId called with no receiver
        echo "PASS original reproduced missing display lookup"
    else
        test "$rc" = 0
        echo "PASS guarded inline and heap display tables, registered port, ordering and growth"
    fi
done
