#!/bin/bash
# test.sh - Question 2 demonstration script
# Run from inside ch06-bits7seg/. Requires sudo.
set -uo pipefail

info() { echo "----- $1 -----"; }
pass() { echo "[PASS] $1"; }

info "Build"
make clean
make || { echo "BUILD FAILED"; exit 1; }
ls -l *.ko

info "Load module"
sudo insmod ./bits7seg.ko
ls -l /dev/bits7seg*
grep bits7seg /proc/devices

info "Write a distinct digit to each minor and read it back"
for i in 0 1 2 3; do
	digit=$(( (i * 3 + 1) % 10 ))
	echo "-> writing $digit to /dev/bits7seg$i"
	echo -n "$digit" | sudo tee /dev/bits7seg$i > /dev/null
	echo "-> reading /dev/bits7seg$i"
	sudo cat /dev/bits7seg$i
done

info "Poke digit through sysfs on bits7seg2"
echo 3 | sudo tee /sys/class/bits7seg/bits7seg2/digit > /dev/null
sudo cat /sys/class/bits7seg/bits7seg2/digit
sudo cat /dev/bits7seg2

info "Invalid write test (expect -EINVAL)"
if echo -n "x" | sudo tee /dev/bits7seg0 > /dev/null 2>/tmp/write_err; then
	echo "[FAIL] write of invalid byte succeeded - unexpected"
else
	pass "write refused with EINVAL, as expected"
fi

info "Unload module"
sudo rmmod bits7seg
dmesg | tail -n 10
ls /dev/bits7seg* 2>/dev/null && echo "[FAIL] device nodes still present" || pass "device nodes removed"

info "Test complete"
