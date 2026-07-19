#!/bin/bash
# test.sh - Question 2 (bitsmem) demonstration script
set -uo pipefail

info() { echo "----- $1 -----"; }
pass() { echo "[PASS] $1"; }

info "Build"
make clean
make || { echo "BUILD FAILED"; exit 1; }
ls -l *.ko

info "Load module"
sudo insmod ./bitsmem.ko

info "Confirm slab cache is visible"
grep bits_rec /proc/slabinfo

info "alloc 1000"
echo "alloc 1000" | sudo tee /dev/bitsmem
sudo cat /dev/bitsmem

info "free 400"
echo "free 400" | sudo tee /dev/bitsmem
sudo cat /dev/bitsmem

info "bench"
echo "bench" | sudo tee /dev/bitsmem
sudo cat /dev/bitsmem

info "Malformed command (expect -EINVAL)"
if echo "alloc oops" | sudo tee /dev/bitsmem > /dev/null 2>/tmp/bitsmem_err; then
	echo "[FAIL] malformed command accepted - unexpected"
else
	pass "malformed command refused with EINVAL, as expected"
fi

info "Unload with 600 records still outstanding"
sudo rmmod bitsmem
sudo dmesg | tail -n 10

info "kmemleak scan (requires CONFIG_DEBUG_KMEMLEAK=y in kernel)"
if [ -e /sys/kernel/debug/kmemleak ]; then
	echo scan | sudo tee /sys/kernel/debug/kmemleak
	sleep 2
	sudo cat /sys/kernel/debug/kmemleak
else
	echo "kmemleak debugfs not available on this kernel/build - skip (note in README)"
fi

info "Test complete"
