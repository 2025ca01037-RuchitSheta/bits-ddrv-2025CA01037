// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "bitsmem: " fmt

#include <linux/module.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/list.h>
#include <linux/mutex.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/ktime.h>
#include <linux/version.h>
#include <linux/string.h>
#include <linux/kstrtox.h>

#define BITSMEM_NAME       "bitsmem"
#define REC_SIZE           64
#define BENCH_ITERATIONS   100
#define BENCH_SMALL_SZ     (64 * 1024)
#define BENCH_LARGE_SZ     (1 * 1024 * 1024)

struct bits_rec {
	struct list_head node;
	char payload[REC_SIZE - sizeof(struct list_head)];
};

struct bench_result {
	s64 kmalloc_small_ns;
	s64 vmalloc_small_ns;
	s64 kmalloc_large_ns;
	s64 vmalloc_large_ns;
	bool valid;
};

/* ---------------- global state, protected by bitsmem_lock ---------------- */

static struct kmem_cache *bits_cache;
static LIST_HEAD(rec_list);
static u64 outstanding;
static u64 high_water_mark;
static struct bench_result last_bench;
static DEFINE_MUTEX(bitsmem_lock);

/* ---------------- allocation helpers (must hold bitsmem_lock) ---------------- */

static int bitsmem_alloc_locked(u32 n)
{
	struct bits_rec *r;
	u32 i;

	for (i = 0; i < n; i++) {
		r = kmem_cache_alloc(bits_cache, GFP_KERNEL);
		if (!r) {
			pr_warn("alloc failed at record %u/%u, rolling back batch\n",
				i, n);
			/* free anything this batch already allocated */
			while (i-- > 0) {
				r = list_first_entry(&rec_list, struct bits_rec, node);
				list_del(&r->node);
				kmem_cache_free(bits_cache, r);
				outstanding--;
			}
			return -ENOMEM;
		}
		list_add_tail(&r->node, &rec_list);
		outstanding++;
		if (outstanding > high_water_mark)
			high_water_mark = outstanding;
	}
	return 0;
}

static int bitsmem_free_locked(u32 n)
{
	struct bits_rec *r;
	u32 i;

	if (n > outstanding)
		n = (u32)outstanding;

	for (i = 0; i < n; i++) {
		r = list_first_entry(&rec_list, struct bits_rec, node);
		list_del(&r->node);
		kmem_cache_free(bits_cache, r);
		outstanding--;
	}
	return 0;
}

/* ---------------- benchmark: kmalloc vs vmalloc ---------------- */

static s64 bench_kmalloc(size_t sz)
{
	ktime_t start, end;
	void *p;
	int i;
	s64 total = 0;

	for (i = 0; i < BENCH_ITERATIONS; i++) {
		start = ktime_get();
		p = kmalloc(sz, GFP_KERNEL);
		end = ktime_get();
		if (p) {
			total += ktime_to_ns(ktime_sub(end, start));
			kfree(p);
		} else {
			pr_warn_ratelimited("bench: kmalloc(%zu) failed at iter %d\n",
					    sz, i);
		}
	}
	return total / BENCH_ITERATIONS;
}

static s64 bench_vmalloc(size_t sz)
{
	ktime_t start, end;
	void *p;
	int i;
	s64 total = 0;

	for (i = 0; i < BENCH_ITERATIONS; i++) {
		start = ktime_get();
		p = vmalloc(sz);
		end = ktime_get();
		if (p) {
			total += ktime_to_ns(ktime_sub(end, start));
			vfree(p);
		} else {
			pr_warn_ratelimited("bench: vmalloc(%zu) failed at iter %d\n",
					    sz, i);
		}
	}
	return total / BENCH_ITERATIONS;
}

static void bitsmem_run_bench_locked(void)
{
	/*
	 * Run the timed allocator calls WITHOUT holding bitsmem_lock across
	 * kmalloc/vmalloc themselves would be ideal, but since bench is
	 * single-threaded from this driver's perspective and each call is
	 * short, we time outside the record-list critical section instead:
	 * we drop the lock, benchmark, then reacquire to store results.
	 */
	s64 ks, vs, kl, vl;

	ks = bench_kmalloc(BENCH_SMALL_SZ);
	vs = bench_vmalloc(BENCH_SMALL_SZ);
	kl = bench_kmalloc(BENCH_LARGE_SZ);
	vl = bench_vmalloc(BENCH_LARGE_SZ);

	last_bench.kmalloc_small_ns = ks;
	last_bench.vmalloc_small_ns = vs;
	last_bench.kmalloc_large_ns = kl;
	last_bench.vmalloc_large_ns = vl;
	last_bench.valid = true;

	pr_info("bench: kmalloc64K=%lldns vmalloc64K=%lldns kmalloc1M=%lldns vmalloc1M=%lldns\n",
		ks, vs, kl, vl);
}

/* ---------------- char device: /dev/bitsmem ---------------- */

static dev_t bitsmem_devt;
static struct cdev bitsmem_cdev;
static struct class *bitsmem_class;
static struct device *bitsmem_device;

static ssize_t bitsmem_write(struct file *filp, const char __user *ubuf,
			      size_t count, loff_t *f_pos)
{
	char kbuf[64];
	char *cmd, *arg;
	size_t len;
	unsigned long n;
	int ret;

	if (count == 0 || count >= sizeof(kbuf))
		return -EINVAL;

	if (copy_from_user(kbuf, ubuf, count))
		return -EFAULT;
	kbuf[count] = '\0';

	/* strip trailing newline, if any */
	len = strlen(kbuf);
	if (len > 0 && kbuf[len - 1] == '\n')
		kbuf[len - 1] = '\0';

	cmd = strim(kbuf);
	arg = strchr(cmd, ' ');
	if (arg) {
		*arg = '\0';
		arg++;
		arg = strim(arg);
	}

	mutex_lock(&bitsmem_lock);

	if (strcmp(cmd, "alloc") == 0) {
		if (!arg || kstrtoul(arg, 10, &n) || n == 0) {
			ret = -EINVAL;
			goto out;
		}
		ret = bitsmem_alloc_locked((u32)n);
		if (ret == 0)
			ret = count;
	} else if (strcmp(cmd, "free") == 0) {
		if (!arg || kstrtoul(arg, 10, &n) || n == 0) {
			ret = -EINVAL;
			goto out;
		}
		bitsmem_free_locked((u32)n);
		ret = count;
	} else if (strcmp(cmd, "bench") == 0) {
		bitsmem_run_bench_locked();
		ret = count;
	} else {
		ret = -EINVAL;
	}

out:
	mutex_unlock(&bitsmem_lock);
	return ret;
}

static ssize_t bitsmem_read(struct file *filp, char __user *ubuf,
			     size_t count, loff_t *f_pos)
{
	char kbuf[320];
	int len;

	mutex_lock(&bitsmem_lock);
	if (last_bench.valid) {
		len = scnprintf(kbuf, sizeof(kbuf),
			"outstanding=%llu hwm=%llu obj_size=%u\n"
			"bench_kmalloc_64K_ns=%lld bench_vmalloc_64K_ns=%lld\n"
			"bench_kmalloc_1M_ns=%lld bench_vmalloc_1M_ns=%lld\n",
			outstanding, high_water_mark,
			(unsigned int)kmem_cache_size(bits_cache),
			last_bench.kmalloc_small_ns, last_bench.vmalloc_small_ns,
			last_bench.kmalloc_large_ns, last_bench.vmalloc_large_ns);
	} else {
		len = scnprintf(kbuf, sizeof(kbuf),
			"outstanding=%llu hwm=%llu obj_size=%u\n"
			"bench: no results yet (write \"bench\" to run it)\n",
			outstanding, high_water_mark,
			(unsigned int)kmem_cache_size(bits_cache));
	}
	mutex_unlock(&bitsmem_lock);

	if (*f_pos >= len)
		return 0;

	if (count > (size_t)(len - *f_pos))
		count = len - *f_pos;

	if (copy_to_user(ubuf, kbuf + *f_pos, count))
		return -EFAULT;

	*f_pos += count;
	return count;
}

static const struct file_operations bitsmem_fops = {
	.owner = THIS_MODULE,
	.read  = bitsmem_read,
	.write = bitsmem_write,
};

/* ---------------- init / exit ---------------- */

static int __init bitsmem_init(void)
{
	int ret;

	bits_cache = kmem_cache_create("bits_rec", sizeof(struct bits_rec),
					0, SLAB_HWCACHE_ALIGN, NULL);
	if (!bits_cache)
		return -ENOMEM;

	ret = alloc_chrdev_region(&bitsmem_devt, 0, 1, BITSMEM_NAME);
	if (ret)
		goto err_cache;

	cdev_init(&bitsmem_cdev, &bitsmem_fops);
	bitsmem_cdev.owner = THIS_MODULE;

	ret = cdev_add(&bitsmem_cdev, bitsmem_devt, 1);
	if (ret)
		goto err_unregister;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
	bitsmem_class = class_create(BITSMEM_NAME);
#else
	bitsmem_class = class_create(THIS_MODULE, BITSMEM_NAME);
#endif
	if (IS_ERR(bitsmem_class)) {
		ret = PTR_ERR(bitsmem_class);
		goto err_cdev;
	}

	bitsmem_device = device_create(bitsmem_class, NULL, bitsmem_devt, NULL,
					BITSMEM_NAME);
	if (IS_ERR(bitsmem_device)) {
		ret = PTR_ERR(bitsmem_device);
		goto err_class;
	}

	pr_info("loaded: major=%d record_size=%zu (cache obj size=%u)\n",
		MAJOR(bitsmem_devt), sizeof(struct bits_rec),
		(unsigned int)kmem_cache_size(bits_cache));
	return 0;

err_class:
	class_destroy(bitsmem_class);
err_cdev:
	cdev_del(&bitsmem_cdev);
err_unregister:
	unregister_chrdev_region(bitsmem_devt, 1);
err_cache:
	kmem_cache_destroy(bits_cache);
	return ret;
}

static void __exit bitsmem_exit(void)
{
	struct bits_rec *r, *tmp;

	mutex_lock(&bitsmem_lock);
	list_for_each_entry_safe(r, tmp, &rec_list, node) {
		list_del(&r->node);
		kmem_cache_free(bits_cache, r);
		outstanding--;
	}
	mutex_unlock(&bitsmem_lock);

	device_destroy(bitsmem_class, bitsmem_devt);
	class_destroy(bitsmem_class);
	cdev_del(&bitsmem_cdev);
	unregister_chrdev_region(bitsmem_devt, 1);

	/* All objects must be freed before destroying the cache. */
	kmem_cache_destroy(bits_cache);

	pr_info("unloaded\n");
}

module_init(bitsmem_init);
module_exit(bitsmem_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Ruchit Sheta <2025CA01037>");
MODULE_DESCRIPTION("bitsmem: private slab cache playground and kmalloc/vmalloc benchmark");
