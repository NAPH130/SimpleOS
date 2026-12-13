#!/bin/sh
set -eu

scenario=${1:-boot}
build_dir=${2:-build}

case "$scenario" in
    boot)
        image=$build_dir/simpleos-mm.img
        log=$build_dir/boot-test.log
        ;;
    frames)
        image=$build_dir/tests/frames.img
        log=$build_dir/tests/frames-test.log
        ;;
    verify)
        image=$build_dir/tests/memory-verify.img
        log=$build_dir/tests/memory-verify.log
        ;;
    mm)
        image=$build_dir/tests/mm.img
        log=$build_dir/tests/mm-test.log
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

# 内核完成测试后停机等待，timeout 退出码 124 表示按预期停机而非异常退出/重启。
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

case "$scenario" in
    ud|pf|df)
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
        ;;
    frames)
        expected=$(printf '[\033[32mINFO\033[0m] Kernel heap self-test passed.\r\n[\033[32mINFO\033[0m] Physical frame allocator self-test passed.\r\n')
        if [ "$(cat "$log")" != "$expected" ]; then
            echo "Unexpected frames test output:" >&2
            cat "$log" >&2
            exit 1
        fi
        cat "$log"
        echo "Physical frame allocator & heap test passed."
        exit 0
        ;;
    verify)
        for pattern in \
            "SimpleOS TASK3 Memory Module Comprehensive Verification" \
            "\[PASS\] Test 1:" \
            "\[PASS\] Test 2:" \
            "\[PASS\] Test 3:" \
            "\[PASS\] Test 4:" \
            "\[PASS\] Test 5:" \
            "\[PASS\] Test 6:" \
            "ALL 6 MEMORY VERIFICATION SUITES PASSED!"; do
            if ! grep -q "$pattern" "$log"; then
                echo "Missing expected memory verification output ($pattern):" >&2
                cat "$log" >&2
                exit 1
            fi
        done
        if grep -q '\[FAIL\]' "$log" || grep -q 'ERROR' "$log"; then
            echo "Unexpected FAIL/ERROR in memory verification:" >&2
            cat "$log" >&2
            exit 1
        fi
        cat "$log"
        echo "Memory module comprehensive verification passed."
        exit 0
        ;;
    mm)
        if ! grep -q "Space A read=111, Space B read=222" "$log" \
            || ! grep -q "Memory demo passed:" "$log" \
            || grep -q 'ERROR' "$log"; then
            echo "Unexpected memory demo test output:" >&2
            cat "$log" >&2
            exit 1
        fi
        cat "$log"
        echo "Memory demo test passed."
        exit 0
        ;;
esac

banner_top=$(printf ' ____  _                 _       ___  ____\r')
if [ "$(head -n 1 "$log")" != "$banner_top" ]; then
    echo "Expected SimpleOS banner at top of boot log:" >&2
    cat "$log" >&2
    exit 1
fi

for pattern in \
    "COM1 serial console initialized (38400 8N1)." \
    "SimpleOS bootloader handoff accepted (version=1)." \
    "\[OK\] GDT/TSS/IDT loaded and #BP (int3) self-test passed." \
    "\[OK\] PIC/PIT (100 Hz) hardware IRQ 0 self-test passed" \
    "\[OK\] Physical memory initialized:" \
    "\[OK\] Physical frame allocator & HHDM check passed" \
    "\[OK\] Kernel heap (kmalloc/kfree, merge, multi-page) passed." \
    "\[OK\] Dynamic 4-level paging & AddressSpace isolation passed" \
    "\[OK\] Zero physical frame leak verified" \
    "Kernel + Memory module ready. Halting CPU."; do
    if ! grep -q "$pattern" "$log"; then
        echo "Missing expected kernel+memory output ($pattern):" >&2
        cat "$log" >&2
        exit 1
    fi
done

if grep -q 'ERROR' "$log"; then
    echo "Unexpected ERROR log during boot:" >&2
    cat "$log" >&2
    exit 1
fi

cat "$log"
echo "Kernel + Interrupt + Memory boot test passed."
