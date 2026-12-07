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

if [ "$scenario" = frames ]; then
    expected=$(printf '[\033[32mINFO\033[0m] Kernel heap self-test passed.\r\n[\033[32mINFO\033[0m] Physical frame allocator self-test passed.\r\n')
    if [ "$(cat "$log")" != "$expected" ]; then
        echo "Unexpected frames test output:" >&2
        cat "$log" >&2
        exit 1
    fi
    cat "$log"
    echo "Physical frame allocator & heap test passed."
    exit 0
fi

if [ "$scenario" = verify ]; then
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
fi

banner_top=$(printf ' ____  _                 _       ___  ____\r')
if [ "$(head -n 1 "$log")" != "$banner_top" ]; then
    echo "Expected SimpleOS banner at top of boot log:" >&2
    cat "$log" >&2
    exit 1
fi

for pattern in \
    "COM1 serial console initialized (38400 8N1)." \
    "SimpleOS bootloader handoff accepted (version=1)." \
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
echo "Kernel + Memory boot test passed."
