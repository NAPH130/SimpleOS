#!/bin/sh
set -eu

build_dir=${1:-build}
image=$build_dir/simpleos-minimal.img
log=$build_dir/boot-test.log

# 最小内核完成输出后停机等待，timeout 退出码 124 表示按预期停机而非异常重启/退出。
status=0
timeout 5s qemu-system-x86_64 \
    -drive file="$image",format=raw,if=ide,index=0,file.locking=off \
    -boot c -m 128M -display none -serial file:"$log" -monitor none -no-reboot \
    || status=$?

if [ "$status" -ne 124 ]; then
    echo "QEMU exited before timeout (exit $status):" >&2
    if [ -f "$log" ]; then cat "$log" >&2; fi
    exit 1
fi

banner_top=$(printf ' ____  _                 _       ___  ____\r')
if [ "$(head -n 1 "$log")" != "$banner_top" ]; then
    echo "Expected SimpleOS banner at top of minimal boot log:" >&2
    cat "$log" >&2
    exit 1
fi

for pattern in \
    "COM1 serial console initialized (38400 8N1)." \
    "SimpleOS bootloader handoff accepted (version=1)." \
    "Kernel sections:" \
    "\.text   \[0xffffffff80000000," \
    "\.rodata \[0xffffffff8000" \
    "\.data   \[0xffffffff8000" \
    "\.bss    \[0xffffffff8000" \
    "Boot environment:" \
    "PML4 phys   = 0x100000" \
    "HHDM offset = 0xffff800000000000" \
    "Stack top   = 0xffff800000200000" \
    "E820 usable =" \
    "kprintf check: str=ok, dec=-42, hex=0x2026, pct=100%" \
    "Minimal kernel ready. Halting CPU."; do
    if ! grep -q "$pattern" "$log"; then
        echo "Missing expected minimal kernel output ($pattern):" >&2
        cat "$log" >&2
        exit 1
    fi
done

if grep -q 'ERROR' "$log"; then
    echo "Unexpected ERROR log during minimal kernel boot:" >&2
    cat "$log" >&2
    exit 1
fi

cat "$log"
echo "Minimal kernel boot test passed."
