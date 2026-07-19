// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "bits7seg: " fmt

#include <linux/module.h>
#include <linux/init.h>
#include <linux/version.h>
#include <linux/fs.h>
#include <linux/cdev.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/bitops.h>
#include <linux/kstrtox.h>
#include <linux/string.h>

#define BITS7SEG_NDEV    4
#define BITS7SEG_NAME    "bits7seg"

/* Emulated register block, allocated per-device with kzalloc() */
#define REG_CTRL_EN       BIT(0)
#define REG_CTRL_BLANK    BIT(1)
#define REG_STATUS_READY  BIT(0)

struct seg_regs {
	u8 digit;   /* REG_DIGIT: 0-9 */
	u8 ctrl;    /* REG_CTRL:  EN | BLANK */
	u8 status;  /* REG_STATUS: READY */
};

struct seg_dev {
	struct cdev cdev;
	struct device *dev;
	struct seg_regs *regs;
	struct mutex lock;
	int minor;
};

static dev_t bits7seg_devt;
static struct class *bits7seg_class;
static struct seg_dev *bits7seg_devices;

/* ---------------- sysfs: /sys/class/bits7seg/bits7segN/digit ---------------- */

static ssize_t digit_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct seg_dev *sdev = dev_get_drvdata(dev);
	u8 val;

	mutex_lock(&sdev->lock);
	val = sdev->regs->digit;
	mutex_unlock(&sdev->lock);

	return sysfs_emit(buf, "%u\n", val);
}

static ssize_t digit_store(struct device *dev, struct device_attribute *attr,
			    const char *buf, size_t count)
{
	struct seg_dev *sdev = dev_get_drvdata(dev);
	u8 val;
	int ret;

	ret = kstrtou8(buf, 10, &val);
	if (ret)
		return ret;

	if (val > 9)
		return -EINVAL;

	mutex_lock(&sdev->lock);
	sdev->regs->digit = val;
	sdev->regs->ctrl |= REG_CTRL_EN;
	sdev->regs->ctrl &= ~REG_CTRL_BLANK;
	mutex_unlock(&sdev->lock);

	return count;
}

static DEVICE_ATTR_RW(digit);

/* ---------------- file_operations ---------------- */

static int bits7seg_open(struct inode *inode, struct file *filp)
{
	struct seg_dev *sdev = container_of(inode->i_cdev, struct seg_dev, cdev);

	filp->private_data = sdev;
	return 0;
}

static int bits7seg_release(struct inode *inode, struct file *filp)
{
	filp->private_data = NULL;
	return 0;
}

static ssize_t bits7seg_read(struct file *filp, char __user *ubuf,
			      size_t count, loff_t *f_pos)
{
	struct seg_dev *sdev = filp->private_data;
	char kbuf[64];
	int len;
	u8 digit, en, blank;

	mutex_lock(&sdev->lock);
	digit = sdev->regs->digit;
	en = !!(sdev->regs->ctrl & REG_CTRL_EN);
	blank = !!(sdev->regs->ctrl & REG_CTRL_BLANK);
	mutex_unlock(&sdev->lock);

	len = scnprintf(kbuf, sizeof(kbuf), "digit=%u en=%u blank=%u\n",
			 digit, en, blank);

	if (*f_pos >= len)
		return 0; /* EOF */

	if (count > (size_t)(len - *f_pos))
		count = len - *f_pos;

	if (copy_to_user(ubuf, kbuf + *f_pos, count))
		return -EFAULT;

	*f_pos += count;
	return count;
}

static ssize_t bits7seg_write(struct file *filp, const char __user *ubuf,
			       size_t count, loff_t *f_pos)
{
	struct seg_dev *sdev = filp->private_data;
	char c;

	if (count == 0)
		return 0;

	if (copy_from_user(&c, ubuf, 1))
		return -EFAULT;

	if (c < '0' || c > '9')
		return -EINVAL;

	mutex_lock(&sdev->lock);
	sdev->regs->digit = c - '0';
	sdev->regs->ctrl |= REG_CTRL_EN;
	sdev->regs->ctrl &= ~REG_CTRL_BLANK;
	mutex_unlock(&sdev->lock);

	*f_pos += 1;
	return 1;
}

static const struct file_operations bits7seg_fops = {
	.owner   = THIS_MODULE,
	.open    = bits7seg_open,
	.release = bits7seg_release,
	.read    = bits7seg_read,
	.write   = bits7seg_write,
};

/* ---------------- init / teardown ---------------- */

static void bits7seg_teardown_one(struct seg_dev *sdev)
{
	if (sdev->dev) {
		device_remove_file(sdev->dev, &dev_attr_digit);
		device_destroy(bits7seg_class,
				MKDEV(MAJOR(bits7seg_devt), sdev->minor));
	}
	cdev_del(&sdev->cdev);
	kfree(sdev->regs);
	mutex_destroy(&sdev->lock);
}

static int __init bits7seg_init(void)
{
	int ret, i;

	ret = alloc_chrdev_region(&bits7seg_devt, 0, BITS7SEG_NDEV, BITS7SEG_NAME);
	if (ret) {
		pr_err("alloc_chrdev_region failed: %d\n", ret);
		return ret;
	}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 4, 0)
	bits7seg_class = class_create(BITS7SEG_NAME);
#else
	bits7seg_class = class_create(THIS_MODULE, BITS7SEG_NAME);
#endif
	if (IS_ERR(bits7seg_class)) {
		ret = PTR_ERR(bits7seg_class);
		goto err_unregister;
	}

	bits7seg_devices = kcalloc(BITS7SEG_NDEV, sizeof(*bits7seg_devices),
				    GFP_KERNEL);
	if (!bits7seg_devices) {
		ret = -ENOMEM;
		goto err_class;
	}

	for (i = 0; i < BITS7SEG_NDEV; i++) {
		struct seg_dev *sdev = &bits7seg_devices[i];
		dev_t devno = MKDEV(MAJOR(bits7seg_devt), i);

		sdev->minor = i;
		mutex_init(&sdev->lock);

		sdev->regs = kzalloc(sizeof(*sdev->regs), GFP_KERNEL);
		if (!sdev->regs) {
			mutex_destroy(&sdev->lock);
			ret = -ENOMEM;
			goto unwind;
		}
		sdev->regs->status |= REG_STATUS_READY;

		cdev_init(&sdev->cdev, &bits7seg_fops);
		sdev->cdev.owner = THIS_MODULE;

		ret = cdev_add(&sdev->cdev, devno, 1);
		if (ret) {
			kfree(sdev->regs);
			mutex_destroy(&sdev->lock);
			goto unwind;
		}

		sdev->dev = device_create(bits7seg_class, NULL, devno, sdev,
					   "%s%d", BITS7SEG_NAME, i);
		if (IS_ERR(sdev->dev)) {
			ret = PTR_ERR(sdev->dev);
			sdev->dev = NULL;
			cdev_del(&sdev->cdev);
			kfree(sdev->regs);
			mutex_destroy(&sdev->lock);
			goto unwind;
		}

		ret = device_create_file(sdev->dev, &dev_attr_digit);
		if (ret) {
			device_destroy(bits7seg_class, devno);
			sdev->dev = NULL;
			cdev_del(&sdev->cdev);
			kfree(sdev->regs);
			mutex_destroy(&sdev->lock);
			goto unwind;
		}
	}

	pr_info("loaded: major=%d minors=%d\n", MAJOR(bits7seg_devt), BITS7SEG_NDEV);
	return 0;

unwind:
	while (--i >= 0)
		bits7seg_teardown_one(&bits7seg_devices[i]);
	kfree(bits7seg_devices);
err_class:
	class_destroy(bits7seg_class);
err_unregister:
	unregister_chrdev_region(bits7seg_devt, BITS7SEG_NDEV);
	return ret;
}

static void __exit bits7seg_exit(void)
{
	int i;

	for (i = BITS7SEG_NDEV - 1; i >= 0; i--)
		bits7seg_teardown_one(&bits7seg_devices[i]);

	kfree(bits7seg_devices);
	class_destroy(bits7seg_class);
	unregister_chrdev_region(bits7seg_devt, BITS7SEG_NDEV);

	pr_info("unloaded\n");
}

module_init(bits7seg_init);
module_exit(bits7seg_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Ruchit Sheta <2025CA01037>");
MODULE_DESCRIPTION("bits7seg: emulated multi-minor seven-segment display char driver");
