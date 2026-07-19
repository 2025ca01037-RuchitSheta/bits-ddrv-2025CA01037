#!/bin/bash
# test.sh - Question 1 (bitsmon) demonstration script
set -uo pipefail

info() { echo "----- $1 -----"; }
pass() { echo "[PASS] $1"; }

info "Build"
make clean
make || { echo "BUILD FAILED"; exit 1; }
ls -l *.ko

info "Load module"
sudo insmod ./bitsmon.ko
sleep 1

info "kthread visible in process list"
ps -eLo comm | grep bitsmon

info "Wait for one 5s stats cycle, then check dmesg"
sleep 6
sudo dmesg | tail -n 10

info "Read /dev/bitsmon snapshot"
sudo cat /dev/bitsmon

info "Reconfigure interval_ms via sysfs to 250"
echo 250 | sudo tee /sys/class/bitsmon/bitsmon/interval_ms
sleep 6

info "Read /dev/bitsmon again - avg gap should trend toward ~250ms"
sudo cat /dev/bitsmon

info "Invalid interval_ms (out of 100-5000 range, expect -EINVAL)"
if echo 99999 | sudo tee /sys/class/bitsmon/bitsmon/interval_ms > /dev/null 2>/tmp/interval_err; then
	echo "[FAIL] out-of-range interval accepted - unexpected"
else
	pass "out-of-range interval refused, as expected"
fi

info "Unload"
sudo rmmod bitsmon
sudo dmesg | tail -n 5
ps -eLo comm | grep bitsmon && echo "[FAIL] thread still present" || pass "kthread gone"

info "kmemleak scan (requires CONFIG_DEBUG_KMEMLEAK=y in kernel)"
if [ -e /sys/kernel/debug/kmemleak ]; then
	echo scan | sudo tee /sys/kernel/debug/kmemleak
	sleep 2
	sudo cat /sys/kernel/debug/kmemleak
else
	echo "kmemleak debugfs not available on this kernel/build - skip (note in README)"
fi

info "Test complete"
