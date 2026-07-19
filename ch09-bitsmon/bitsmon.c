// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "bitsmon: " fmt

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kthread.h>
#include <linux/delay.h>
#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/workqueue.h>
#include <linux/ktime.h>
#include <linux/jiffies.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/kstrtox.h>

#define BITSMON_NAME       "bitsmon"
#define BITSMON_STATS_PERIOD_MS  5000
#define INTERVAL_MIN_MS    100
#define INTERVAL_MAX_MS    5000

/* ---------------- sample record & protected list ---------------- */

struct bitsmon_sample {
	struct list_head node;
	u64 seq;
	unsigned long jiffies_at;
	s64 ktime_ns;
};

static LIST_HEAD(sample_list);         /* protected by sample_lock */
static DEFINE_SPINLOCK(sample_lock);
static u64 sample_seq;

/* ---------------- stats snapshot, protected by stats_lock (mutex) --------- */

struct bitsmon_stats {
	u64 n;
	s64 min_gap_ms;
	s64 max_gap_ms;
	s64 avg_gap_ms;
	u64 updates;
};

static struct bitsmon_stats stats;
static DEFINE_MUTEX(stats_lock);

/* ---------------- configurable sampling interval ---------------- */

static atomic_t interval_ms = ATOMIC_INIT(1000);

/* ---------------- kernel thread producer ---------------- */

static struct task_struct *bitsmon_thread;

static int bitsmon_thread_fn(void *data)
{
	while (!kthread_should_stop()) {
		struct bitsmon_sample *s;
		unsigned long flags;
		int this_interval;

		s = kmalloc(sizeof(*s), GFP_KERNEL);
		if (s) {
			s->seq = sample_seq++;
			s->jiffies_at = jiffies;
			s->ktime_ns = ktime_get_ns();

			spin_lock_irqsave(&sample_lock, flags);
			list_add_tail(&s->node, &sample_list);
			spin_unlock_irqrestore(&sample_lock, flags);
		} else {
			pr_warn_ratelimited("sample allocation failed\n");
		}

		this_interval = atomic_read(&interval_ms);

		/*
		 * kthread_should_stop() is re-checked on the next loop
		 * iteration; msleep_interruptible() returns early if the
		 * thread receives a signal (e.g. from kthread_stop()'s
		 * wake_up_process()), so shutdown remains prompt even for
		 * long intervals.
		 */
		msleep_interruptible(this_interval);
	}

	return 0;
}

/* ---------------- deferred statistics via delayed workqueue ---------------- */

static void bitsmon_work_fn(struct work_struct *work);
static DECLARE_DELAYED_WORK(bitsmon_work, bitsmon_work_fn);

static void bitsmon_work_fn(struct work_struct *work)
{
	LIST_HEAD(priv_list);
	struct bitsmon_sample *s, *tmp;
	unsigned long flags;
	s64 min_gap = S64_MAX, max_gap = 0, sum_gap = 0;
	s64 prev_ns = 0;
	u64 n = 0, gaps = 0;

	/*
	 * Move every pending record off the shared list onto a private
	 * local list while holding the spinlock only for the pointer
	 * splice itself. The spinlock protects list *linkage*, not the
	 * processing of the data; walking/freeing/averaging can sleep
	 * (kfree under heavy load, printk, etc.) and must never run with
	 * a spinlock held. This keeps the locked critical section O(1)
	 * regardless of how many samples have queued up.
	 */
	spin_lock_irqsave(&sample_lock, flags);
	list_splice_init(&sample_list, &priv_list);
	spin_unlock_irqrestore(&sample_lock, flags);

	list_for_each_entry(s, &priv_list, node) {
		if (n > 0) {
			s64 gap_ns = s->ktime_ns - prev_ns;
			s64 gap_ms = gap_ns / NSEC_PER_MSEC;

			if (gap_ms < min_gap)
				min_gap = gap_ms;
			if (gap_ms > max_gap)
				max_gap = gap_ms;
			sum_gap += gap_ms;
			gaps++;
		}
		prev_ns = s->ktime_ns;
		n++;
	}

	mutex_lock(&stats_lock);
	stats.n = n;
	stats.min_gap_ms = (gaps > 0) ? min_gap : 0;
	stats.max_gap_ms = (gaps > 0) ? max_gap : 0;
	stats.avg_gap_ms = (gaps > 0) ? (sum_gap / (s64)gaps) : 0;
	stats.updates++;
	mutex_unlock(&stats_lock);

	pr_info("stats: n=%llu min=%lldms max=%lldms avg=%lldms (update #%llu)\n",
		stats.n, stats.min_gap_ms, stats.max_gap_ms, stats.avg_gap_ms,
		stats.updates);

	list_for_each_entry_safe(s, tmp, &priv_list, node) {
		list_del(&s->node);
		kfree(s);
	}

	queue_delayed_work(system_wq, &bitsmon_work,
			    msecs_to_jiffies(BITSMON_STATS_PERIOD_MS));
}

/* ---------------- sysfs: interval_ms ---------------- */

static ssize_t interval_ms_show(struct device *dev,
				 struct device_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", atomic_read(&interval_ms));
}

static ssize_t interval_ms_store(struct device *dev,
				  struct device_attribute *attr,
				  const char *buf, size_t count)
{
	unsigned int val;
	int ret;

	ret = kstrtouint(buf, 10, &val);
	if (ret)
		return ret;

	if (val < INTERVAL_MIN_MS || val > INTERVAL_MAX_MS)
		return -EINVAL;

	atomic_set(&interval_ms, val);
	return count;
}

static DEVICE_ATTR_RW(interval_ms);

/* ---------------- char device: /dev/bitsmon ---------------- */

static dev_t bitsmon_devt;
static struct cdev bitsmon_cdev;
static struct class *bitsmon_class;
static struct device *bitsmon_device;

static ssize_t bitsmon_read(struct file *filp, char __user *ubuf,
			     size_t count, loff_t *f_pos)
{
	char kbuf[160];
	int len;
	struct bitsmon_stats snap;

	mutex_lock(&stats_lock);
	snap = stats;
	mutex_unlock(&stats_lock);

	len = scnprintf(kbuf, sizeof(kbuf),
			 "n=%llu min_ms=%lld max_ms=%lld avg_ms=%lld updates=%llu interval_ms=%d\n",
			 snap.n, snap.min_gap_ms, snap.max_gap_ms, snap.avg_gap_ms,
			 snap.updates, atomic_read(&interval_ms));

	if (*f_pos >= len)
		return 0;

	if (count > (size_t)(len - *f_pos))
		count = len - *f_pos;

	if (copy_to_user(ubuf, kbuf + *f_pos, count))
		return -EFAULT;

	*f_pos += count;
	return count;
}

static const struct file_operations bitsmon_fops = {
	.owner = THIS_MODULE,
	.read  = bitsmon_read,
};

/* ---------------- init / exit ---------------- */

static int __init bitsmon_init(void)
{
	int ret;

	ret = alloc_chrdev_region(&bitsmon_devt, 0, 1, BITSMON_NAME);
	if (ret)
		return ret;

	cdev_init(&bitsmon_cdev, &bitsmon_fops);
	bitsmon_cdev.owner = THIS_MODULE;

	ret = cdev_add(&bitsmon_cdev, bitsmon_devt, 1);
	if (ret)
		goto err_unregister;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
	bitsmon_class = class_create(BITSMON_NAME);
#else
	bitsmon_class = class_create(THIS_MODULE, BITSMON_NAME);
#endif
	if (IS_ERR(bitsmon_class)) {
		ret = PTR_ERR(bitsmon_class);
		goto err_cdev;
	}

	bitsmon_device = device_create(bitsmon_class, NULL, bitsmon_devt, NULL,
					BITSMON_NAME);
	if (IS_ERR(bitsmon_device)) {
		ret = PTR_ERR(bitsmon_device);
		goto err_class;
	}

	ret = device_create_file(bitsmon_device, &dev_attr_interval_ms);
	if (ret)
		goto err_device;

	bitsmon_thread = kthread_run(bitsmon_thread_fn, NULL, "bitsmon-worker");
	if (IS_ERR(bitsmon_thread)) {
		ret = PTR_ERR(bitsmon_thread);
		goto err_attr;
	}

	queue_delayed_work(system_wq, &bitsmon_work,
			    msecs_to_jiffies(BITSMON_STATS_PERIOD_MS));

	pr_info("loaded: major=%d interval_ms=%d\n",
		MAJOR(bitsmon_devt), atomic_read(&interval_ms));
	return 0;

err_attr:
	device_remove_file(bitsmon_device, &dev_attr_interval_ms);
err_device:
	device_destroy(bitsmon_class, bitsmon_devt);
err_class:
	class_destroy(bitsmon_class);
err_cdev:
	cdev_del(&bitsmon_cdev);
err_unregister:
	unregister_chrdev_region(bitsmon_devt, 1);
	return ret;
}

static void __exit bitsmon_exit(void)
{
	struct bitsmon_sample *s, *tmp;
	unsigned long flags;

	/* Stop the producer first: no new samples after this point. */
	kthread_stop(bitsmon_thread);

	/* Cancel the deferred work and wait for any in-flight run. */
	cancel_delayed_work_sync(&bitsmon_work);

	/* Free every remaining record so we do not leak. */
	spin_lock_irqsave(&sample_lock, flags);
	list_for_each_entry_safe(s, tmp, &sample_list, node) {
		list_del(&s->node);
		kfree(s);
	}
	spin_unlock_irqrestore(&sample_lock, flags);

	device_remove_file(bitsmon_device, &dev_attr_interval_ms);
	device_destroy(bitsmon_class, bitsmon_devt);
	class_destroy(bitsmon_class);
	cdev_del(&bitsmon_cdev);
	unregister_chrdev_region(bitsmon_devt, 1);

	pr_info("unloaded\n");
}

module_init(bitsmon_init);
module_exit(bitsmon_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Ruchit Sheta <2025CA01037>");
MODULE_DESCRIPTION("bitsmon: kthread sampler with deferred workqueue statistics");
