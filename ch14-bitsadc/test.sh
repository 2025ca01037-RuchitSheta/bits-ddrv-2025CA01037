#!/bin/bash
# test.sh - Question 2 (bitsadc) demonstration script
set -uo pipefail

info() { echo "----- $1 -----"; }
pass() { echo "[PASS] $1"; }

info "Build"
make clean
make || { echo "BUILD FAILED"; exit 1; }
ls -l *.ko

info "Ensure the IIO core module is loaded (CONFIG_IIO=m on stock Ubuntu kernels)"
sudo modprobe industrialio
lsmod | grep industrialio || { echo "[FAIL] industrialio module not present"; exit 1; }

info "Load module with threshold=3000"
sudo insmod ./bitsadc.ko threshold=3000
sleep 1

info "IIO device present"
ls /sys/bus/iio/devices/

IIODEV=$(ls /sys/bus/iio/devices/ | grep "^iio:device" | head -n1)
if [ -z "$IIODEV" ]; then
	echo "[FAIL] no iio:deviceN found"
	sudo rmmod bitsadc
	exit 1
fi
echo "Using $IIODEV"

info "Channel 0 raw value changes across reads"
for i in 1 2 3; do
	cat /sys/bus/iio/devices/$IIODEV/in_voltage0_raw
	sleep 0.3
done

info "Channel 1 raw value is fixed"
cat /sys/bus/iio/devices/$IIODEV/in_voltage1_raw
cat /sys/bus/iio/devices/$IIODEV/in_voltage1_raw

info "Scale attribute"
cat /sys/bus/iio/devices/$IIODEV/in_voltage0_scale

info "LED brightness toggles with threshold crossing (10s sample)"
for i in $(seq 1 20); do
	echo -n "sample=$(cat /sys/bus/iio/devices/$IIODEV/in_voltage0_raw) "
	echo "brightness=$(cat /sys/class/leds/bits:status:adc/brightness)"
	sleep 0.5
done

info "Unload"
sudo rmmod bitsadc
sudo dmesg | tail -n 10
ls /sys/bus/iio/devices/ | grep "^iio:device" && echo "[FAIL] iio device still present" || pass "iio device removed"

info "Test complete"
