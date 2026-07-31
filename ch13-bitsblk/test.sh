#!/bin/bash
# test.sh - Question 1 (bitsblk) demonstration script
# Requires e2fsprogs (mkfs.ext4) installed: sudo apt install e2fsprogs
set -uo pipefail

info() { echo "----- $1 -----"; }
pass() { echo "[PASS] $1"; }
fail() { echo "[FAIL] $1"; }

MNT=/mnt/bitsblk_test
TESTFILE=/tmp/big.bin

info "Build"
make clean
make || { echo "BUILD FAILED"; exit 1; }
ls -l *.ko

info "Load module with size_mb=16"
sudo insmod ./bitsblk.ko size_mb=16
sleep 1

info "Confirm disk visible"
lsblk | grep bitsblk

info "Create test file (2 MB) with known content"
dd if=/dev/urandom of=$TESTFILE bs=1M count=2 status=none
sha256sum $TESTFILE

info "mkfs.ext4 on /dev/bitsblk0"
sudo mkfs.ext4 -F /dev/bitsblk0

info "Mount, copy file"
sudo mkdir -p $MNT
sudo mount /dev/bitsblk0 $MNT
sudo cp $TESTFILE $MNT/big.bin
sync

info "Verify checksum matches immediately after copy"
sha256sum $TESTFILE
sudo sha256sum $MNT/big.bin

info "Unmount and remount to prove persistence across mount cycle"
sudo umount $MNT
sudo mount /dev/bitsblk0 $MNT

info "Verify checksum after remount"
sudo sha256sum $MNT/big.bin

SUM1=$(sha256sum $TESTFILE | awk '{print $1}')
SUM2=$(sudo sha256sum $MNT/big.bin | awk '{print $1}')
if [ "$SUM1" == "$SUM2" ]; then
	pass "checksums match after remount - data integrity verified"
else
	fail "checksum mismatch!"
fi

info "Cleanup"
sudo umount $MNT
sudo rmdir $MNT

info "Unload module"
sudo rmmod bitsblk
sudo dmesg | tail -n 10
lsblk | grep bitsblk && fail "device still present" || pass "device removed cleanly"

info "Test complete"
