// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "bitsblk: " fmt

#include <linux/module.h>
#include <linux/init.h>
#include <linux/vmalloc.h>
#include <linux/blkdev.h>
#include <linux/blk-mq.h>
#include <linux/moduleparam.h>
#include <linux/version.h>

#define BITSBLK_NAME       "bitsblk"
#define BITSBLK_MINORS     1
#define SECTOR_SIZE_BYTES  512
#define SIZE_MB_MIN        4
#define SIZE_MB_MAX        64

static int size_mb = 8;
module_param(size_mb, int, 0444);
MODULE_PARM_DESC(size_mb, "backing store size in MB (4-64, default 8)");

struct bitsblk_dev {
	sector_t capacity_sectors;
	u8 *data;                  /* vzalloc'd backing store */
	size_t data_size;
	struct gendisk *disk;
	struct blk_mq_tag_set tag_set;
	struct request_queue *queue;
};

static struct bitsblk_dev bdev;

/* ---------------- blk-mq queue_rq ---------------- */

static blk_status_t bitsblk_queue_rq(struct blk_mq_hw_ctx *hctx,
				      const struct blk_mq_queue_data *bd)
{
	struct request *rq = bd->rq;
	struct bio_vec bv;
	struct req_iterator iter;
	loff_t pos = blk_rq_pos(rq) * SECTOR_SIZE_BYTES;
	blk_status_t status = BLK_STS_OK;

	blk_mq_start_request(rq);

	rq_for_each_segment(bv, rq, iter) {
		void *buf = page_address(bv.bv_page) + bv.bv_offset;
		size_t len = bv.bv_len;

		if (pos + len > bdev.data_size) {
			status = BLK_STS_IOERR;
			break;
		}

		if (rq_data_dir(rq) == WRITE)
			memcpy(bdev.data + pos, buf, len);
		else
			memcpy(buf, bdev.data + pos, len);

		pos += len;
	}

	blk_mq_end_request(rq, status);
	return BLK_STS_OK;
}

static const struct blk_mq_ops bitsblk_mq_ops = {
	.queue_rq = bitsblk_queue_rq,
};

/* ---------------- block_device_operations ---------------- */

static const struct block_device_operations bitsblk_fops = {
	.owner = THIS_MODULE,
};

/* ---------------- init / exit ---------------- */

static int bitsblk_major;

static int __init bitsblk_init(void)
{
	int ret;

	if (size_mb < SIZE_MB_MIN || size_mb > SIZE_MB_MAX) {
		pr_warn_ratelimited("size_mb=%d out of range, clamping to [%d,%d]\n",
				    size_mb, SIZE_MB_MIN, SIZE_MB_MAX);
		size_mb = clamp(size_mb, SIZE_MB_MIN, SIZE_MB_MAX);
	}

	bdev.data_size = (size_t)size_mb * 1024 * 1024;
	bdev.capacity_sectors = bdev.data_size / SECTOR_SIZE_BYTES;

	/*
	 * vzalloc() rather than kzalloc(): see README for the full
	 * justification. In short, at 4-64 MB this request is far larger
	 * than kmalloc's largest practical size class (which tops out
	 * around a few MB and requires physically contiguous pages).
	 * vzalloc() maps individually-obtained, non-contiguous physical
	 * pages into one virtually-contiguous, zeroed range, which is all
	 * this software-only backing store needs since nothing here does
	 * DMA against it directly.
	 */
	bdev.data = vzalloc(bdev.data_size);
	if (!bdev.data)
		return -ENOMEM;

	bitsblk_major = register_blkdev(0, BITSBLK_NAME);
	if (bitsblk_major < 0) {
		ret = bitsblk_major;
		goto err_vfree;
	}

	memset(&bdev.tag_set, 0, sizeof(bdev.tag_set));
	bdev.tag_set.ops = &bitsblk_mq_ops;
	bdev.tag_set.nr_hw_queues = 1;
	bdev.tag_set.queue_depth = 64;
	bdev.tag_set.numa_node = NUMA_NO_NODE;
	bdev.tag_set.flags = BLK_MQ_F_SHOULD_MERGE;
	bdev.tag_set.cmd_size = 0;

	ret = blk_mq_alloc_tag_set(&bdev.tag_set);
	if (ret)
		goto err_unregister;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 14, 0)
	bdev.disk = blk_mq_alloc_disk(&bdev.tag_set, &bdev);
	if (IS_ERR(bdev.disk)) {
		ret = PTR_ERR(bdev.disk);
		goto err_free_tagset;
	}
	bdev.queue = bdev.disk->queue;
#else
	bdev.disk = alloc_disk(BITSBLK_MINORS);
	if (!bdev.disk) {
		ret = -ENOMEM;
		goto err_free_tagset;
	}
	bdev.queue = blk_mq_init_queue(&bdev.tag_set);
	if (IS_ERR(bdev.queue)) {
		ret = PTR_ERR(bdev.queue);
		put_disk(bdev.disk);
		goto err_free_tagset;
	}
	bdev.disk->queue = bdev.queue;
#endif

	bdev.disk->major = bitsblk_major;
	bdev.disk->first_minor = 0;
	bdev.disk->minors = BITSBLK_MINORS;
	bdev.disk->fops = &bitsblk_fops;
	bdev.disk->private_data = &bdev;
	snprintf(bdev.disk->disk_name, DISK_NAME_LEN, "%s0", BITSBLK_NAME);
	set_capacity(bdev.disk, bdev.capacity_sectors);

	ret = add_disk(bdev.disk);
	if (ret)
		goto err_cleanup_disk;

	pr_info("loaded: /dev/%s0, size=%dMB, capacity=%llu sectors\n",
		BITSBLK_NAME, size_mb,
		(unsigned long long)bdev.capacity_sectors);
	return 0;

err_cleanup_disk:
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 14, 0)
	put_disk(bdev.disk);
#else
	blk_cleanup_queue(bdev.queue);
	put_disk(bdev.disk);
#endif
err_free_tagset:
	blk_mq_free_tag_set(&bdev.tag_set);
err_unregister:
	unregister_blkdev(bitsblk_major, BITSBLK_NAME);
err_vfree:
	vfree(bdev.data);
	return ret;
}

static void __exit bitsblk_exit(void)
{
	del_gendisk(bdev.disk);
#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 14, 0)
	put_disk(bdev.disk);
#else
	blk_cleanup_queue(bdev.queue);
	put_disk(bdev.disk);
#endif
	blk_mq_free_tag_set(&bdev.tag_set);
	unregister_blkdev(bitsblk_major, BITSBLK_NAME);
	vfree(bdev.data);

	pr_info("unloaded\n");
}

module_init(bitsblk_init);
module_exit(bitsblk_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Ruchit Sheta <2025CA01037>");
MODULE_DESCRIPTION("bitsblk: RAM-backed blk-mq block driver");
