#!/bin/sh
set -eu

scenario=${1:-boot}
build_dir=${2:-build}

case "$scenario" in
    boot)
        image=$build_dir/simpleos-fs.img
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
    sched-coop)
        image=$build_dir/tests/sched-coop.img
        log=$build_dir/tests/sched-coop.log
        ;;
    sched-preempt)
        image=$build_dir/tests/sched-preempt.img
        log=$build_dir/tests/sched-preempt.log
        ;;
    sync)
        image=$build_dir/tests/sync.img
        log=$build_dir/tests/sync-test.log
        ;;
    ipc-sync)
        image=$build_dir/tests/ipc-sync.img
        log=$build_dir/tests/ipc-sync.log
        ;;
    fs)
        image=$build_dir/tests/fs-elf.img
        log=$build_dir/tests/fs-elf.log
        ;;
    fat32)
        image=$build_dir/tests/fat32-demo.img
        log=$build_dir/tests/fat32-demo.log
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
if [ "$scenario" = boot ]; then
    # boot 自检会向 FAT32 写入并删除 /TMP/POST.TXT，使用独立副本避免与并发 fs 只读测试冲突。
    cp "$build_dir/tests/fat32.img" "$build_dir/tests/fat32-boot.img"
    timeout 8s qemu-system-x86_64 \
        -drive file="$image",format=raw,if=ide,index=0,file.locking=off \
        -drive file="$build_dir/tests/fat32-boot.img",format=raw,if=ide,index=1 \
        -boot c -m 128M -display none -serial file:"$log" -monitor none -no-reboot \
        || status=$?
elif [ "$scenario" = fs ]; then
    timeout 8s qemu-system-x86_64 \
        -drive file="$image",format=raw,if=ide,index=0,file.locking=off \
        -drive file="$build_dir/tests/fat32.img",format=raw,if=ide,index=1,file.locking=off \
        -boot c -m 128M -display none -serial file:"$log" -monitor none -no-reboot \
        || status=$?
elif [ "$scenario" = fat32 ]; then
    cp "$build_dir/tests/fat32.img" "$build_dir/tests/fat32-demo-disk.img"
    status_file="${log}.status"
    rm -f "$status_file"
    {
        s=0
        timeout 3s qemu-system-x86_64 \
            -drive file="$image",format=raw,if=ide,index=0,file.locking=off \
            -drive file="$build_dir/tests/fat32-demo-disk.img",format=raw,if=ide,index=1 \
            -boot c -m 128M -display none -serial stdio -monitor none -no-reboot \
            < /dev/null || s=$?
        printf '%s\n' "$s" > "$status_file"
    } | stdbuf -o0 tee "$log"
    status=$(cat "$status_file")
    rm -f "$status_file"
else
    timeout 5s qemu-system-x86_64 \
        -drive file="$image",format=raw,if=ide,index=0,file.locking=off \
        -boot c -m 128M -display none -serial file:"$log" -monitor none -no-reboot \
        || status=$?
fi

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
    sched-coop)
        ud_rip=$(sed -n 's/.*#UD Invalid opcode (vector 6), error=0x0, RIP=\(0x[0-9a-f][0-9a-f]*\).*/\1/p' "$log")
        gp_rip=$(sed -n 's/.*#GP General protection fault (vector 13), error=0x0, RIP=\(0x[0-9a-f][0-9a-f]*\).*/\1/p' "$log")
        expected_logs=$(printf 'A1\r\nB1\r\nC_UD\r\n[\033[31mERROR\033[0m] User fault #UD Invalid opcode (vector 6), error=0x0, RIP=%s. Terminating process.\r\nD_GP\r\n[\033[31mERROR\033[0m] User fault #GP General protection fault (vector 13), error=0x0, RIP=%s. Terminating process.\r\nA2\r\nB2\r\nA3\r\nB3\r\n[\033[32mINFO\033[0m] Cooperative scheduling and user fault isolation passed.\r\n' \
            "$ud_rip" "$gp_rip")
        if [ -z "$ud_rip" ] || [ -z "$gp_rip" ] || [ "$(cat "$log")" != "$expected_logs" ]; then
            echo "Unexpected cooperative scheduler output:" >&2
            cat "$log" >&2
            exit 1
        fi
        cat "$log"
        echo "Cooperative scheduler test passed."
        exit 0
        ;;
    sched-preempt)
        expected_logs=$(printf '[\033[32mINFO\033[0m] Preemptive Round-Robin scheduling passed.\r\n[\033[32mINFO\033[0m] MLFQ demotion and priority boost passed.\r\n[\033[32mINFO\033[0m] Multi-task physical frame reclamation passed.\r\n')
        if [ "$(cat "$log")" != "$expected_logs" ]; then
            echo "Unexpected preemptive scheduler output:" >&2
            cat "$log" >&2
            exit 1
        fi
        cat "$log"
        echo "Preemptive RR & MLFQ scheduler test passed."
        exit 0
        ;;
    sync)
        expected_logs=$(printf '[\033[32mINFO\033[0m] SpinLock atomic and interrupt-save self-test passed.\r\n[\033[32mINFO\033[0m] Bank race condition reproduced without lock.\r\n[\033[32mINFO\033[0m] Bank P/V semaphore synchronization passed (balance=1500).\r\n[\033[32mINFO\033[0m] Mutex ownership and bank transfer invariant passed.\r\n[\033[32mINFO\033[0m] Counting semaphore producer-consumer passed.\r\n[\033[32mINFO\033[0m] Synchronization self-test frame reclamation passed.\r\n')
        if [ "$(cat "$log")" != "$expected_logs" ]; then
            echo "Unexpected synchronization output:" >&2
            cat "$log" >&2
            exit 1
        fi
        cat "$log"
        echo "Kernel synchronization self-test passed."
        exit 0
        ;;
    ipc-sync)
        for pattern in \
            "\[IPC SYNC\] final ops=80 balance=800" \
            "Ring 3 cross-process IPC semaphore and shared memory sync passed."; do
            if ! grep -q "$pattern" "$log"; then
                echo "Unexpected IPC synchronization output ($pattern):" >&2
                cat "$log" >&2
                exit 1
            fi
        done
        if grep -q 'ERROR' "$log"; then
            echo "Unexpected ERROR in IPC synchronization test:" >&2
            cat "$log" >&2
            exit 1
        fi
        cat "$log"
        echo "Ring 3 cross-process IPC sync test passed."
        exit 0
        ;;
    fs)
        for pattern in \
            "FAT32 Volume 'SIMPLEOS':" \
            "FAT32 Directory Tree (/):" \
            "DOCS/ (dir," \
            "BIN/ (dir," \
            "FAT cluster chain (" \
            "ELF64 /BIN/HELLO.ELF:" \
            "ELF64 /BIN/WORKER.ELF:" \
            "PT_LOAD\[0\]:" \
            "PT_LOAD\[1\]:" \
            "ELF hello from FAT32" \
            "ELF worker from FAT32" \
            "FAT32 and ELF64 loader self-test passed."; do
            if ! grep -q "$pattern" "$log"; then
                echo "Missing expected FAT32/ELF64 output ($pattern):" >&2
                cat "$log" >&2
                exit 1
            fi
        done
        if grep -q 'ERROR' "$log"; then
            echo "Unexpected ERROR log in FAT32/ELF64 test:" >&2
            cat "$log" >&2
            exit 1
        fi
        cat "$log"
        echo "FAT32 and ELF64 loader test passed."
        exit 0
        ;;
    fat32)
        for pattern in \
            "/DEMO/HELLO.TXT" \
            "/DEMO/DOCS/GUIDE.TXT" \
            "/DEMO/LOGS/BOOT.LOG" \
            "/PROJECT/DATA.BIN" \
            "FAT32 directory and cluster-chain demo passed."; do
            if ! grep -q "$pattern" "$log"; then
                echo "Missing expected FAT32 demo output ($pattern):" >&2
                cat "$log" >&2
                exit 1
            fi
        done
        if grep -q 'ERROR' "$log"; then
            echo "Unexpected ERROR log in FAT32 demo:" >&2
            cat "$log" >&2
            exit 1
        fi
        echo "FAT32 directory and cluster-chain demo test passed."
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
    "\[OK\] MLFQ preemptive scheduler passed" \
    "\[OK\] Synchronization (SpinLock, Semaphore, Mutex) passed" \
    "ELF hello from FAT32" \
    "\[OK\] ATA disk & FAT32 'SIMPLEOS' mounted, VFS R/W and ELF64 /BIN/HELLO.ELF passed." \
    "\[OK\] Zero physical frame leak verified" \
    "Kernel + Interrupt + Memory + Scheduler + Sync + FS ready. Halting CPU."; do
    if ! grep -q "$pattern" "$log"; then
        echo "Missing expected kernel+fs output ($pattern):" >&2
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
echo "Kernel + Interrupt + Memory + Scheduler + Sync + FS boot test passed."
