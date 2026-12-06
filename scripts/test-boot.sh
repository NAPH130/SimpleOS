#!/bin/sh
set -eu

# 内核会一直停机等待。QEMU 提前退出意味着自检未走到预期的停机路径。
scenario=${1:-boot}
build_dir=${2:-build}
case "$scenario" in
    boot)
        image=$build_dir/simpleos.img
        log=$build_dir/boot-test.log
        ;;
    ud|gp|pf|de|ss|df|ring3|syscall)
        image=$build_dir/tests/trap-$scenario.img
        log=$build_dir/tests/trap-$scenario.log
        ;;
    frames)
        image=$build_dir/tests/frames.img
        log=$build_dir/tests/frames-test.log
        ;;
    timer)
        image=$build_dir/tests/sched-timer.img
        log=$build_dir/tests/sched-timer.log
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
    fs)
        image=$build_dir/tests/fs-elf.img
        log=$build_dir/tests/fs-elf.log
        ;;
    gui)
        image=$build_dir/tests/gui-shell.img
        log=$build_dir/tests/gui-shell.log
        ;;
    *)
        echo "Unknown boot test: $scenario" >&2
        exit 2
        ;;
esac

status=0
if [ "$scenario" = gui ]; then
    # GUI 自检会向 FAT32 写入/创建/删除文件，使用独立副本避免污染并行只读自检镜像。
    cp "$build_dir/tests/fat32.img" "$build_dir/tests/fat32-gui.img"
    timeout 15s qemu-system-x86_64 \
        -drive file="$image",format=raw,if=ide,index=0,file.locking=off \
        -drive file="$build_dir/tests/fat32-gui.img",format=raw,if=ide,index=1 \
        -boot c -m 128M -display none -serial file:"$log" -monitor none -no-reboot \
        || status=$?
elif [ "$scenario" = fs ] || [ "$scenario" = boot ]; then
    timeout 15s qemu-system-x86_64 \
        -drive file="$image",format=raw,if=ide,index=0,file.locking=off \
        -drive file="$build_dir/tests/fat32.img",format=raw,if=ide,index=1,file.locking=off \
        -boot c -m 128M -display none -serial file:"$log" -monitor none -no-reboot \
        || status=$?
else
    timeout 15s qemu-system-x86_64 \
        -drive file="$image",format=raw,if=ide,index=0,file.locking=off \
        -boot c -m 128M -display none -serial file:"$log" -monitor none -no-reboot \
        || status=$?
fi
if [ "$status" -ne 124 ]; then
    echo "QEMU exited before the timeout (exit $status):" >&2
    if [ -f "$log" ]; then cat "$log" >&2; fi
    exit 1
fi

if [ "$scenario" != boot ]; then
    # 异常用例从演示日志提取链接后的指令地址。与完整日志比较也会捕获意外输出。
    rip=unknown
    case "$scenario" in
        ud)
            exception='#UD'
            rip=$(sed -n '1s/.*before ud2 at \(0x[0-9a-f][0-9a-f]*\).*/\1/p' "$log")
            expected_logs=$(printf '[\033[34mDEBUG\033[0m] before ud2 at %s\r\n[\033[31mERROR\033[0m] #UD Invalid opcode (vector 6), RIP=%s. Halting CPU.\r\n' \
                "$rip" "$rip")
            ;;
        gp)
            exception='#GP'
            fields=$(sed -n '1s/.*before mov ss at \(0x[0-9a-f][0-9a-f]*\), expected error=\(0x[1-9a-f][0-9a-f]*\).*/\1 \2/p' "$log")
            rip=${fields%% *}
            error=${fields#* }
            expected_logs=$(printf '[\033[34mDEBUG\033[0m] before mov ss at %s, expected error=%s\r\n[\033[31mERROR\033[0m] #GP General protection fault (vector 13), error=%s, RIP=%s. Halting CPU.\r\n' \
                "$rip" "$error" "$error" "$rip")
            ;;
        pf)
            exception='#PF'
            rip=$(sed -n '1s/.*before unmapped read at \(0x[0-9a-f][0-9a-f]*\), address=0x1000.*/\1/p' "$log")
            expected_logs=$(printf '[\033[34mDEBUG\033[0m] before unmapped read at %s, address=0x1000\r\n[\033[31mERROR\033[0m] #PF Page fault (vector 14), error=0x0, RIP=%s, CR2=0x1000. Halting CPU.\r\n' \
                "$rip" "$rip")
            ;;
        de)
            exception='#DE'
            rip=$(sed -n '2s/.*RIP=\(0x[0-9a-f][0-9a-f]*\).*/\1/p' "$log")
            expected_logs=$(printf '[\033[34mDEBUG\033[0m] before integer divide by zero\r\n[\033[31mERROR\033[0m] #DE Divide error (vector 0), error=0x0, RIP=%s. Halting CPU.\r\n' \
                "$rip")
            ;;
        ss)
            exception='#SS'
            error=$(sed -n '1s/.*expected error=\(0x[1-9a-f][0-9a-f]*\).*/\1/p' "$log")
            rip=$(sed -n '2s/.*RIP=\(0x[0-9a-f][0-9a-f]*\).*/\1/p' "$log")
            expected_logs=$(printf '[\033[34mDEBUG\033[0m] before absent stack segment, expected error=%s\r\n[\033[31mERROR\033[0m] #SS Stack segment fault (vector 12), error=%s, RIP=%s. Halting CPU.\r\n' \
                "$error" "$error" "$rip")
            ;;
        df)
            exception='#DF'
            expected_logs=$(printf '[\033[34mDEBUG\033[0m] before general protection fault with absent gate\r\n[\033[31mERROR\033[0m] #DF Double fault (vector 8), error=0x0, IST=yes. Halting CPU.\r\n')
            ;;
        ring3)
            exception='Ring 3 #UD'
            fields=$(sed -n '1s/.*before entering Ring 3, expected RIP=\(0x[0-9a-f][0-9a-f]*\), RSP=\(0x[0-9a-f][0-9a-f]*\).*/\1 \2/p' "$log")
            rip=${fields%% *}
            rsp=${fields#* }
            expected_logs=$(printf '[\033[%sm%s\033[0m] %s\r\n' \
                34 DEBUG "before entering Ring 3, expected RIP=$rip, RSP=$rsp" \
                34 DEBUG "Ring 3 trap: CS=0x2b, SS=0x33, RSP=$rsp, on RSP0 stack=yes." \
                31 ERROR "#UD Invalid opcode (vector 6), RIP=$rip. Halting CPU.")
            ;;
        syscall)
            exception='System call'
            expected_logs=$(printf '[\033[34mDEBUG\033[0m] before Ring 3 syscall test\r\nRing 3 wrote 100%%\r\nRing 3 resumed after sys_write\r\nUser memory allocated, released and reused\r\n[\033[32mINFO\033[0m] kernel resumed after sys_exit, status=42\r\nProcess B read its own stack data\r\n[\033[31mERROR\033[0m] User page fault at 0x1000. Terminating process.\r\n[\033[32mINFO\033[0m] Isolated user address spaces reclaimed after exit and fault.\r\n[\033[32mINFO\033[0m] Virtual address ranges allocated and reused.\r\n[\033[32mINFO\033[0m] User mapping rollback verified.\r\n')
            ;;
        frames)
            exception='Physical frame allocator'
            expected_logs=$(printf '[\033[32mINFO\033[0m] Kernel heap self-test passed.\r\n[\033[32mINFO\033[0m] Physical frame allocator self-test passed.\r\n')
            ;;
        timer)
            exception='PIT timer'
            expected_logs=$(printf '[\033[32mINFO\033[0m] PIT periodic timer self-test passed.\r\n')
            ;;
        sched-coop)
            exception='Cooperative scheduler'
            ud_rip=$(sed -n 's/.*#UD Invalid opcode (vector 6), error=0x0, RIP=\(0x[0-9a-f][0-9a-f]*\).*/\1/p' "$log")
            gp_rip=$(sed -n 's/.*#GP General protection fault (vector 13), error=0x0, RIP=\(0x[0-9a-f][0-9a-f]*\).*/\1/p' "$log")
            rip=$ud_rip
            expected_logs=$(printf 'A1\r\nB1\r\nC_UD\r\n[\033[31mERROR\033[0m] User fault #UD Invalid opcode (vector 6), error=0x0, RIP=%s. Terminating process.\r\nD_GP\r\n[\033[31mERROR\033[0m] User fault #GP General protection fault (vector 13), error=0x0, RIP=%s. Terminating process.\r\nA2\r\nB2\r\nA3\r\nB3\r\n[\033[32mINFO\033[0m] Cooperative scheduling and user fault isolation passed.\r\n' \
                "$ud_rip" "$gp_rip")
            ;;
        sched-preempt)
            exception='Preemptive RR and MLFQ scheduler'
            expected_logs=$(printf '[\033[32mINFO\033[0m] Preemptive Round-Robin scheduling passed.\r\n[\033[32mINFO\033[0m] MLFQ demotion and priority boost passed.\r\n[\033[32mINFO\033[0m] Multi-task physical frame reclamation passed.\r\n')
            ;;
        sync)
            exception='Synchronization primitives and bank simulation'
            expected_logs=$(printf '[\033[32mINFO\033[0m] SpinLock atomic and interrupt-save self-test passed.\r\n[\033[32mINFO\033[0m] Bank race condition reproduced without lock.\r\n[\033[32mINFO\033[0m] Bank P/V semaphore synchronization passed (balance=1500).\r\n[\033[32mINFO\033[0m] Mutex ownership and bank transfer invariant passed.\r\n[\033[32mINFO\033[0m] Counting semaphore producer-consumer passed.\r\n[\033[32mINFO\033[0m] Synchronization self-test frame reclamation passed.\r\n')
            ;;
        fs)
            exception='FAT32 and ELF64 loader'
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
            if grep -q '\[ERROR\]' "$log"; then
                echo "Unexpected ERROR log in FAT32/ELF64 test:" >&2
                cat "$log" >&2
                exit 1
            fi
            cat "$log"
            echo "$exception test passed."
            exit 0
            ;;
        gui)
            exception='GUI desktop and standard shell'
            for pattern in \
                "SimpleOS simpleos 0.7.0 x86_64" \
                "Mem (KiB):" \
                "FAT32 Volume 'SIMPLEOS':" \
                "\[DIR \]  BIN/" \
                "written by shell" \
                "/DOCS" \
                "Nested tree file inside /DOCS/NOTE.TXT." \
                "FAT cluster chain (" \
                "ELF64 /BIN/HELLO.ELF:" \
                "ELF hello from FAT32" \
                "\[process exited with status 77\]" \
                "PASS: 6 pages R/W ok" \
                "\[exec: launching 2 process(es) under MLFQ\]" \
                "\[sched summary: policy=MLFQ" \
                "ops=80 balance=800" \
                "F(10) = 55" \
                "F(93) = 12200160415121876738" \
                "Scheduler policy :" \
                "GUI file manager create, edit, open, and delete passed." \
                "PS/2 mouse cursor and GUI click interactions passed." \
                "GUI desktop and standard shell self-test passed."; do
                if ! grep -q "$pattern" "$log"; then
                    echo "Missing expected GUI/shell output ($pattern):" >&2
                    cat "$log" >&2
                    exit 1
                fi
            done
            if grep -q '\[ERROR\]' "$log" || grep -q '\[DEBUG\]' "$log"; then
                echo "Unexpected ERROR or DEBUG log leaked to serial in GUI shell test:" >&2
                cat "$log" >&2
                exit 1
            fi
            cat "$log"
            echo "$exception test passed."
            exit 0
            ;;
    esac
    if [ -z "$rip" ] || [ "$(cat "$log")" != "$expected_logs" ]; then
        echo "Expected $exception diagnostics matching the test input followed by a halt:" >&2
        cat "$log" >&2
        exit 1
    fi
    cat "$log"
    echo "$exception test passed."
    exit 0
fi

banner_top=$(printf ' ____  _                 _       ___  ____\r')
if [ "$(head -n 1 "$log")" != "$banner_top" ]; then
    echo 'Expected the SimpleOS banner at top of boot log:' >&2
    cat "$log" >&2
    exit 1
fi
for pattern in \
    "Starting SimpleOS boot self-test..." \
    "\[OK\] SimpleOS bootloader accepted" \
    "\[OK\] GDT/TSS/IDT and trap self-test passed." \
    "\[OK\] Physical memory (" \
    "\[OK\] PIC, PIT (100 Hz), PS/2 keyboard/mouse and MLFQ scheduler ready." \
    "\[OK\] ATA disk and FAT32 volume 'SIMPLEOS' mounted." \
    "Boot self-test complete. Type 'help' for standard commands." \
    "simpleos:/\$ "; do
    if ! grep -q "$pattern" "$log"; then
        echo "Missing expected boot POST output ($pattern):" >&2
        cat "$log" >&2
        exit 1
    fi
done
if grep -q 'DEBUG' "$log" || grep -q 'ERROR' "$log"; then
    echo 'Unexpected DEBUG or ERROR log during boot self-test:' >&2
    cat "$log" >&2
    exit 1
fi
cat "$log"
echo 'Boot test passed.'
