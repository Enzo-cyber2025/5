#!/usr/bin/env bash
# Root reconnaissance on the API 25 x86_64 emulator (userdebug build).
#
# Purpose: learn the fixed kernel build's (3.10.0+ #257) symbol addresses and
# configuration so the CVE-2019-2215 exploit can target static kernel data.
# This step uses `adb root` and is reconnaissance ONLY - it is not the
# privilege-escalation evidence. The exploit runs afterwards as untrusted_app.
# Always exits 0; findings go to evidence/recon.txt etc.
set -uo pipefail
OUT="${PWD}/evidence"
mkdir -p "$OUT"
: > "$OUT/recon.txt"
say() { echo "$@" | tee -a "$OUT/recon.txt"; }
sec() { say ""; say "===== $* ====="; }
sh_() { say "\$ adb shell $*"; adb shell "$*" 2>&1 | tee -a "$OUT/recon.txt"; say "[exit=$?]"; }

sec "adb root"
adb root 2>&1 | tee -a "$OUT/recon.txt"
adb wait-for-device
sleep 2
sh_ 'id'
sh_ 'getenforce'
sh_ 'cat /proc/sys/kernel/kptr_restrict /proc/sys/kernel/modprobe /proc/sys/kernel/randomize_va_space 2>&1'
sh_ 'ls -la /proc/config.gz /proc/kcore /proc/kallsyms /proc/slabinfo 2>&1'

sec "kernel config (/proc/config.gz)"
adb shell 'zcat /proc/config.gz' > "$OUT/kernel-config.txt" 2>/dev/null
say "kernel-config bytes=$(wc -c < "$OUT/kernel-config.txt")"
if [ -s "$OUT/kernel-config.txt" ]; then
  grep -E '^CONFIG_(MODULES|KALLSYMS|KALLSYMS_ALL|SLUB|SLAB|SLUB_DEBUG|SLOB|DEBUG_LIST|DEBUG_SPINLOCK|SMP|NR_CPUS|MAXSMP|COREDUMP|POSIX_MQUEUE|SYSVIPC|USERFAULTFD|NET_SCHED|RANDOMIZE_BASE|IKCONFIG|PROC_KCORE|STATIC_USERMODEHELPER|SECURITY_SELINUX|ANDROID_BINDER_IPC|PREEMPT)' "$OUT/kernel-config.txt" | tee -a "$OUT/recon.txt"
  grep -E 'NR_CPUS' "$OUT/kernel-config.txt" | tee -a "$OUT/recon.txt"
fi

sec "kallsyms (selected symbols)"
adb shell 'head -3 /proc/kallsyms; wc -l /proc/kallsyms' 2>&1 | tee -a "$OUT/recon.txt"
adb shell "grep -E ' (_text|_stext|selinux_enforcing|modprobe_path|init_task|init_cred|init_nsproxy|init_user_ns|init_thread_union|core_pattern|commit_creds|prepare_kernel_cred|sel_write_enforce|sel_read_enforce|call_usermodehelper|__request_module|sys_call_table|tasklist_lock|binder_init|kmalloc_caches|max_threads)\$' /proc/kallsyms" > "$OUT/kallsyms-selected.txt" 2>&1
cat "$OUT/kallsyms-selected.txt" | tee -a "$OUT/recon.txt"
say "kallsyms-selected lines=$(wc -l < "$OUT/kallsyms-selected.txt")"

sec "kallsyms data-symbol check (KALLSYMS_ALL?)"
adb shell "grep -cE ' [dDbBrR] ' /proc/kallsyms; grep -E ' (selinux_enforcing|modprobe_path|init_task)\$' /proc/kallsyms" 2>&1 | tee -a "$OUT/recon.txt"

sec "slab allocator kmalloc-256"
adb shell 'head -3 /proc/slabinfo; grep -E "^kmalloc-256 " /proc/slabinfo' 2>&1 | tee -a "$OUT/recon.txt"
adb shell 'ls /sys/kernel/slab/kmalloc-256/ 2>&1 | head -40' 2>&1 | tee -a "$OUT/recon.txt"
for f in object_size align objs_per_slab order cpu_partial sanity_checks red_zone poison store_user trace; do
  v=$(adb shell "cat /sys/kernel/slab/kmalloc-256/$f 2>/dev/null" 2>/dev/null)
  say "kmalloc-256/$f=$v"
done

sec "cpu topology"
adb shell 'nproc; cat /sys/devices/system/cpu/online /sys/devices/system/cpu/possible 2>&1; grep -E "^(processor|siblings|cpu cores|model name)" /proc/cpuinfo | head -20' 2>&1 | tee -a "$OUT/recon.txt"

sec "kcore segments and needle scan"
adb push dist/root-lab/kcore_scan_x86_64 /data/local/tmp/kcore_scan >/dev/null 2>&1
adb shell 'chmod 755 /data/local/tmp/kcore_scan'
sh_ '/data/local/tmp/kcore_scan -m | head -30'
sh_ "/data/local/tmp/kcore_scan '/sbin/modprobe' -lo ffffffff80000000 -hi ffffffffc0000000"
sh_ "/data/local/tmp/kcore_scan 'selinux' -lo ffffffff80000000 -hi ffffffffc0000000 | head -20"

sec "done"
echo "recon finished"
exit 0
