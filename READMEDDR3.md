# DDA3 — Ruchit Sheta (2025CA01037)

sudo apt update
sudo apt install -y e2fsprogs

Question 2 needs the IIO and LED subsystems built into 
your kernel. Check:
zgrep -E "CONFIG_IIO=|CONFIG_LEDS_CLASS=" /boot/config-$(uname -r)


## 1. checkpatch

cd ~/2025CA01037_DDA3
~/linux-scripts/scripts/checkpatch.pl --no-tree --file ch13-bitsblk/bitsblk.c
~/linux-scripts/scripts/checkpatch.pl --no-tree --file ch14-bitsadc/bitsadc.c


## 2. Question 1 — bitsblk

cd ch13-bitsblk
chmod +x test.sh
make
sudo insmod ./bitsblk.ko size_mb=16

### 2.1 Disk visible
lsblk | grep bitsblk

### 2.2 Filesystem round trip

dd if=/dev/urandom of=/tmp/big.bin bs=1M count=2 status=none
sha256sum /tmp/big.bin
sudo mkfs.ext4 -F /dev/bitsblk0
sudo mkdir -p /mnt/bitsblk_test
sudo mount /dev/bitsblk0 /mnt/bitsblk_test
sudo cp /tmp/big.bin /mnt/bitsblk_test/
sync
sha256sum /tmp/big.bin
sudo sha256sum /mnt/bitsblk_test/big.bin

### 2.3 Remount and re-verify
sudo umount /mnt/bitsblk_test
sudo mount /dev/bitsblk0 /mnt/bitsblk_test
sudo sha256sum /mnt/bitsblk_test/big.bin

### 2.4 Clean teardown
sudo umount /mnt/bitsblk_test
sudo rmmod bitsblk
sudo dmesg | tail
lsblk | grep bitsblk   # should print nothing

### 2.5 Or run it all at once
sudo ./test.sh 2>&1 | tee evidence_q1.txt

### 2.6 vzalloc justification (also see inline comment in bitsblk.c)

`kzalloc()` requests must come from the slab allocator, which in turn
needs the buddy allocator to hand it a single **physically contiguous**
block of pages. In practice `kmalloc`/`kzalloc` only reliably succeeds up
to a few MB even on a lightly loaded system, and under real-world memory
fragmentation, finding one contiguous 16-64 MB physical region can fail
outright even when that much free memory exists in total, just scattered
across many smaller free blocks.

`vzalloc()` instead asks the buddy allocator for individual, possibly
scattered, physical pages one at a time, then builds a kernel virtual
mapping (via page tables) that makes them appear as one contiguous,
zeroed virtual range. This is exactly what `bitsblk` needs: `queue_rq()`
only ever does `memcpy()` against a kernel virtual pointer into this
region — nothing in this driver hands the backing store's address to a
DMA engine, so physical contiguity brings no benefit here, only extra
allocation risk at these sizes. `vzalloc` is therefore both more likely to
succeed at 4-64 MB and is the semantically correct choice: this is
CPU-only backing storage for a software ramdisk, not a DMA buffer.


## 3. Question 2 — bitsadc

cd ../ch14-bitsadc
chmod +x test.sh
make
sudo insmod ./bitsadc.ko threshold=3000

### 3.1 IIO device present
ls /sys/bus/iio/devices/

### 3.2 Channel 0 changes across reads
cat /sys/bus/iio/devices/iio:device0/in_voltage0_raw
sleep 1
cat /sys/bus/iio/devices/iio:device0/in_voltage0_raw


### 3.3 Channel 1 fixed, scale attribute
cat /sys/bus/iio/devices/iio:device0/in_voltage1_raw
cat /sys/bus/iio/devices/iio:device0/in_voltage1_raw
cat /sys/bus/iio/devices/iio:device0/in_voltage0_scale

### 3.4 LED threshold toggling
watch -n 0.2 cat /sys/class/leds/bits:status:adc/brightness

### 3.5 Clean unload
sudo rmmod bitsadc
sudo dmesg | tail
ls /sys/bus/iio/devices/ | grep iio:device   # should not show the removed device

### 3.6 Or run it all at once
sudo ./test.sh 2>&1 | tee evidence_q2.txt

### 3.7 Atomic-context note (also see inline comment in bitsadc.c)

`hrtimer_start()` arms a callback that fires directly from the timer
interrupt/softirq path, not from a schedulable kernel thread. This means
`bitsadc_timer_fn()` runs in atomic (non-preemptible, effectively
interrupt) context: it cannot call anything that might sleep — no mutex
lock, no `GFP_KERNEL` allocation, no blocking I/O — because there is no
process context here to be put to sleep and rescheduled; blocking here
would stall whatever CPU-local interrupt/softirq handling depends on this
callback returning promptly, and on kernels with lock debugging enabled,
sleeping in atomic context is flagged as a `BUG: scheduling while atomic`.

No mutex or spinlock is needed around `st->sample` specifically because
there is exactly **one writer** (the hrtimer callback, always running on
behalf of the same timer, never re-entrant with itself) and any number of
**readers** (`read_raw()`, called from process context via sysfs). A
single properly-aligned `int` write/read is already atomic at the
hardware level on the target architectures; `WRITE_ONCE()`/`READ_ONCE()`
add nothing about mutual exclusion — they exist purely to stop the
compiler from doing something that would break this single-writer
assumption at the *source* level: caching the value in a register across
loop iterations, tearing a wider access into multiple instructions, or
reordering the store relative to surrounding code. Since there's no
read-modify-write and no second writer to race against, a full lock would
only add unnecessary overhead (and, for a spinlock taken from process
context in `read_raw()`, would risk a much longer wait than necessary
against an interrupt-context writer that could preempt it).


## 5. Git

cd ~/bits-ddrv-2025CA01037
cp -r ~/Downloads/2025CA01037_DDA3/ch13-bitsblk .
cp -r ~/Downloads/2025CA01037_DDA3/ch14-bitsadc .

git add ch13-bitsblk/
git commit -s -m "bitsblk: add RAM-backed blk-mq block driver"

git add ch14-bitsadc/
git commit -s -m "bitsadc: add emulated IIO ADC with hrtimer waveform and LED indicator"

git add README.md
git commit -s -m "docs: add DDA3 README with vzalloc and atomic-context analysis"

git log --oneline
git push

