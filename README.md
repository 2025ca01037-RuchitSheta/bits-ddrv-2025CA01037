# DDA2 — Ruchit Sheta (2025CA01037)

Solutions for Question 1 (`ch09-bitsmon/`) and Question 2 (`ch11-bitsmem/`).
Both run entirely on the VM, no hardware needed. Follow this guide step by
step and take the noted screenshots.

## 0. Pre-req check (skip if already done for DDA1)
uname -r
ls /lib/modules/$(uname -r)/build
gcc-12 --version   # or whatever compiler version matches your kernel build


## 1. checkpatch
cd ~/2025CA01037_DDA2
~/linux-scripts/scripts/checkpatch.pl --no-tree --file ch09-bitsmon/bitsmon.c
~/linux-scripts/scripts/checkpatch.pl --no-tree --file ch11-bitsmem/bitsmem.c


## 2. Question 1 — bitsmon
cd ch09-bitsmon
chmod +x test.sh
make
sudo insmod ./bitsmon.ko

### 2.1 Kthread visible
ps -eLo comm | grep bitsmon


### 2.2 Live stats summaries
sudo dmesg -wH


### 2.3 Read the snapshot
sudo cat /dev/bitsmon


### 2.4 Reconfigure interval_ms via sysfs
echo 250 | sudo tee /sys/class/bitsmon/bitsmon/interval_ms
sleep 6
sudo cat /dev/bitsmon

### 2.5 Unload cleanly
sudo rmmod bitsmon
ps -eLo comm | grep bitsmon    # should print nothing
sudo dmesg | tail

### 2.6 kmemleak (if available — see section 0)
echo scan | sudo tee /sys/kernel/debug/kmemleak
cat /sys/kernel/debug/kmemleak

### 2.7 Or run it all at once
sudo ./test.sh 2>&1 | tee evidence_q1.txt


## 3. Question 2 — bitsmem
cd ../ch11-bitsmem
chmod +x test.sh
make
sudo insmod ./bitsmem.ko


### 3.1 Confirm the cache
grep bits_rec /proc/slabinfo


### 3.2 alloc / read
echo "alloc 1000" | sudo tee /dev/bitsmem
sudo cat /dev/bitsmem


### 3.3 free / read
echo "free 400" | sudo tee /dev/bitsmem
sudo cat /dev/bitsmem

### 3.4 bench
echo "bench" | sudo tee /dev/bitsmem
sudo cat /dev/bitsmem

### 3.5 Malformed command
echo "alloc oops" | sudo tee /dev/bitsmem


### 3.6 Unload with records outstanding
sudo rmmod bitsmem
sudo dmesg | tail


### 3.7 kmemleak (if available)
echo scan | sudo tee /sys/kernel/debug/kmemleak
cat /sys/kernel/debug/kmemleak


### 3.8 Or run it all at once
sudo ./test.sh 2>&1 | tee evidence_q2.txt



### 4.1 Question 1 — why the drain moves entries to a private list first

The spinlock (`sample_lock`) protects only the **linkage** of `sample_list`
— i.e. it guarantees that concurrent `list_add_tail()` calls from the
kthread and `list_splice_init()` calls from the workqueue never race on the
same `next`/`prev` pointers. It says nothing about how long you may hold it.

Spinlocks in Linux busy-wait on other CPUs and, when taken with
`spin_lock_irqsave()`, also disable local interrupts for the duration.
Anything that can block — `kfree()` under memory pressure reclaiming pages,
division/print formatting, `pr_info()` doing console I/O — must never run
while a spinlock is held, because:
- On a single CPU, disabling interrupts while doing slow work delays timer
  ticks, scheduling, and any interrupt-driven work indefinitely.
- On SMP, any other CPU spinning on the same lock burns cycles the whole
  time, and a sleep while holding a spinlock is a kernel bug the scheduler
  will flag (`BUG: scheduling while atomic`) the moment something under
  that "fast" path actually sleeps (e.g. certain GFP_KERNEL allocations).

So the pattern here is: take the spinlock only long enough to detach the
*entire* list from the shared head onto a local, unshared `struct
list_head priv_list` via `list_splice_init()` — an O(1) pointer swap — then
release the lock immediately. All the actual work (walking every sample,
computing min/max/average, printing, freeing) happens against `priv_list`,
which by construction no other context can see or touch, so it needs no
locking at all. This is the standard "batch drain" idiom for
producer/consumer lists in the kernel: keep the lock scope proportional to
"detach the list," not "process the list."

### 4.2 Question 2 — allocator analysis

`kmalloc()` allocates from the slab/slub allocator, which itself carves
memory out of the buddy allocator's physically contiguous pages. For sizes
up to a few pages, the buddy allocator can usually satisfy the request with
one contiguous physical block, and slab caches are built on top of that —
so a `kmalloc()` allocation is guaranteed to be physically contiguous *and*
virtually contiguous, with a simple linear offset between virtual and
physical address. `vmalloc()`, in contrast, deliberately allocates
individual physical pages wherever the buddy allocator has any free page —
not necessarily adjacent — and then builds a mapping in the kernel's
virtual address space (using page tables) that makes them appear
*virtually* contiguous. Physically, they can be scattered anywhere in RAM.

**What that implies for DMA.** Most DMA-capable devices talk to physical
addresses (or bus addresses derived from them), not kernel virtual
addresses, and a single DMA transfer descriptor typically describes one
contiguous physical range. Memory obtained from `vmalloc()` cannot be
handed directly to a single-descriptor DMA transfer, because the physical
pages backing it are not contiguous — the device would read/write into the
wrong physical locations past the first page. DMA buffers must come from
`kmalloc()` (or `dma_alloc_coherent()`/`get_free_pages()`, which guarantee
physical contiguity), or the driver must use a scatter-gather DMA
descriptor that lists each individual physical page separately.

**When `kvmalloc()` is the right call.** `kvmalloc()` tries `kmalloc()`
first, and if that fails (typically because the request is too large for
the slab allocator to find a contiguous chunk — a few hundred KB or more
under fragmented memory), it transparently falls back to `vmalloc()`. This
is the right choice whenever a driver needs a moderately large buffer
purely for CPU-side use (parsing, holding a scatter-gather-safe structure,
temporary staging) and does **not** need physical contiguity — i.e. it will
never be handed straight to a single-descriptor DMA engine. It lets the
allocation succeed under memory pressure where a pure `kmalloc()` of the
same size might fail, at the small extra cost of a TLB-mapped access when
it does fall back to `vmalloc()`.

**A scenario where `GFP_ATOMIC` is required instead of `GFP_KERNEL`.**
Inside `bitsmon`'s interrupt-context work (or any interrupt handler / code
holding a spinlock with interrupts disabled, such as the section between
`spin_lock_irqsave()` and `spin_unlock_irqrestore()` around `sample_lock`
in `bitsmon`), the allocator must not sleep — but `GFP_KERNEL` allows the
allocator to sleep and reclaim memory if none is immediately free.
`GFP_ATOMIC` tells the allocator "give me memory right now from reserves,
or fail immediately, but never block the caller." Any allocation that has
to happen while interrupts are disabled, inside an actual hardware
interrupt handler (`irq_handler_t`), or while holding a spinlock, must use
`GFP_ATOMIC` for exactly this reason. (Note: in this assignment's own
`bitsmon.c`, the sample allocation happens in **thread** context, outside
the spinlock, so `GFP_KERNEL` is correctly used there — this analysis
answers the general "when" question the README asks for, not a claim that
`bitsmon` itself needs `GFP_ATOMIC`.)

## 5. Packaging
cd ..
zip -r 2025CA01037_DDA2.zip 2025CA01037_DDA2/ -x "*.ko" -x "*.o" -x "*.mod*" -x "*.cmd" -x "Module.symvers" -x "modules.order"

## 6. Git
cd ~/bits-ddrv-2025CA01037   # or wherever your local clone lives
cp -r ~/Downloads/2025CA01037_DDA2/ch09-bitsmon .
cp -r ~/Downloads/2025CA01037_DDA2/ch11-bitsmem .

git add ch09-bitsmon/
git commit -s -m "bitsmon: add kthread sampler with deferred workqueue stats"

git add ch11-bitsmem/
git commit -s -m "bitsmem: add slab-cache playground and allocator benchmark"

git add README.md   # if you're merging DDA2 README content into the repo README
git commit -s -m "docs: add DDA2 README with locking and allocator analysis"

git log --oneline
git push
