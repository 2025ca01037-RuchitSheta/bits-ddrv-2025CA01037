#!/bin/bash
# test.sh - Question 1 demonstration script
# Run from inside ch04-stack/. Requires sudo.
set -uo pipefail

pass() { echo "[PASS] $1"; }
info() { echo "----- $1 -----"; }

info "Build"
make clean
make || { echo "BUILD FAILED"; exit 1; }
ls -l *.ko

info "Negative test: insmod bitsfeed before bitscore (expect failure)"
if sudo insmod ./bitsfeed.ko 2>/tmp/bitsfeed_err; then
	echo "[FAIL] bitsfeed loaded without bitscore - unexpected"
	sudo rmmod bitsfeed
else
	cat /tmp/bitsfeed_err
	pass "bitsfeed refused to load (unresolved symbols), as expected"
fi

info "Load bitscore, then bitsfeed"
sudo insmod ./bitscore.ko
sudo insmod ./bitsfeed.ko nsamples=8

info "dmesg tail"
dmesg | tail -n 15

info "lsmod dependency check"
lsmod | grep bits

info "Attempt rmmod bitscore while bitsfeed is loaded (expect failure)"
if sudo rmmod bitscore 2>/tmp/rmmod_err; then
	echo "[FAIL] bitscore was removed while in use - unexpected"
else
	cat /tmp/rmmod_err
	pass "rmmod bitscore refused while in use, as expected"
fi

info "Cleanup before install test"
sudo rmmod bitsfeed
sudo rmmod bitscore

info "make install + depmod"
sudo make install
sudo depmod -a

info "modprobe auto-dependency test"
sudo modprobe bitsfeed
lsmod | grep bits
sudo modprobe -r bitsfeed
lsmod | grep bits || pass "both bitscore and bitsfeed auto-removed"

info "Test complete"
