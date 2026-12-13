#!/bin/sh
set -eu

scenario=${1:-boot}
build_dir=${2:-build}

case "$scenario" in
    boot)
        image=$build_dir/simpleos-minimal.img
        log=$build_dir/boot-test.log
        ;;
    hello)
        image=$build_dir/tests/hello.img
        log=$build_dir/tests/hello-test.log
        ;;
    ud|pf|df)
        image=$build_dir/tests/trap-$scenario.img
        log=$build_dir/tests/trap-$scenario.log
        ;;
    *)
        echo "Unknown test scenario: $scenario" >&2
        exit 2
        ;;
esac

# 内核完成自检后停机等待，timeout 退出码 124 表示按预期停机而非异常重启/退出。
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

if [ "$scenario" = hello ]; then
    if ! grep -q "Hello World" "$log" || grep -q 'ERROR' "$log"; then
        echo "Unexpected Hello World test output:" >&2
        cat "$log" >&2
        exit 1
    fi
    cat "$log"
    echo "Hello World test passed."
    exit 0
fi

if [ "$scenario" != boot ]; then
    rip=unknown
    case "$scenario" in
        ud)
            exception='#UD'
            rip=$(sed -n '1s/.*before ud2 at \(0x[0-9a-f][0-9a-f]*\).*/\1/p' "$log")
            expected_logs=$(printf '[\033[34mDEBUG\033[0m] before ud2 at %s\r\n[\033[31mERROR\033[0m] #UD Invalid opcode (vector 6), RIP=%s. Halting CPU.\r\n' \
                "$rip" "$rip")
            ;;
        pf)
            exception='#PF'
            rip=$(sed -n '1s/.*before unmapped read at \(0x[0-9a-f][0-9a-f]*\), address=0x1000.*/\1/p' "$log")
            expected_logs=$(printf '[\033[34mDEBUG\033[0m] before unmapped read at %s, address=0x1000\r\n[\033[31mERROR\033[0m] #PF Page fault (vector 14), error=0x0, RIP=%s, CR2=0x1000. Halting CPU.\r\n' \
                "$rip" "$rip")
            ;;
        df)
            exception='#DF'
            expected_logs=$(printf '[\033[34mDEBUG\033[0m] before general protection fault with absent gate\r\n[\033[31mERROR\033[0m] #DF Double fault (vector 8), error=0x0, IST=yes. Halting CPU.\r\n')
            ;;
    esac
    if [ -z "$rip" ] || [ "$(cat "$log")" != "$expected_logs" ]; then
        echo "Expected $exception diagnostics matching test input:" >&2
        cat "$log" >&2
        exit 1
    fi
    cat "$log"
    echo "$exception exception test passed."
    exit 0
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
    "\[OK\] GDT/TSS/IDT loaded and #BP (int3) self-test passed." \
    "\[OK\] PIC/PIT (100 Hz) hardware IRQ 0 self-test passed" \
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
echo "Minimal kernel + interrupt boot test passed."
