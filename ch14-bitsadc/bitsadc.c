// SPDX-License-Identifier: GPL-2.0
#define pr_fmt(fmt) "bitsadc: " fmt

#include <linux/module.h>
#include <linux/init.h>
#include <linux/version.h>
#include <linux/moduleparam.h>
#include <linux/platform_device.h>
#include <linux/hrtimer.h>
#include <linux/ktime.h>
#include <linux/iio/iio.h>
#include <linux/leds.h>
#include <linux/err.h>

#define BITSADC_NAME        "bitsadc"
#define BITSADC_PERIOD_NS   (100 * NSEC_PER_MSEC)
#define WAVE_MAX             4095   /* 12-bit range: 0-4095 */
#define WAVE_STEP            64     /* per-tick step size for the triangle wave */
#define CHAN1_FIXED_VALUE    (WAVE_MAX / 2)
#define FIXED_SCALE_MILLI    805    /* arbitrary fixed IIO_VAL_INT_PLUS_MICRO-ish scale placeholder in milli-units */

static int threshold = 2048;
module_param(threshold, int, 0444);
MODULE_PARM_DESC(threshold, "channel-0 threshold for LED indicator (0-4095, default 2048)");

struct bitsadc_state {
	struct hrtimer timer;
	int sample;          /* channel 0, written with WRITE_ONCE from hrtimer context */
	int direction;        /* +1 or -1, hrtimer-context only, no concurrent access */
	struct led_classdev led;
};

/* ---------------- IIO channels ---------------- */

static const struct iio_chan_spec bitsadc_channels[] = {
	{
		.type = IIO_VOLTAGE,
		.indexed = 1,
		.channel = 0,
		.info_mask_separate = BIT(IIO_CHAN_INFO_RAW) |
				       BIT(IIO_CHAN_INFO_SCALE),
	},
	{
		.type = IIO_VOLTAGE,
		.indexed = 1,
		.channel = 1,
		.info_mask_separate = BIT(IIO_CHAN_INFO_RAW) |
				       BIT(IIO_CHAN_INFO_SCALE),
	},
};

static int bitsadc_read_raw(struct iio_dev *indio_dev,
			     struct iio_chan_spec const *chan,
			     int *val, int *val2, long mask)
{
	struct bitsadc_state *st = iio_priv(indio_dev);

	switch (mask) {
	case IIO_CHAN_INFO_RAW:
		if (chan->channel == 0)
			*val = READ_ONCE(st->sample);
		else
			*val = CHAN1_FIXED_VALUE;
		return IIO_VAL_INT;

	case IIO_CHAN_INFO_SCALE:
		/* Fixed scale for both channels: e.g. millivolts per LSB. */
		*val = 0;
		*val2 = FIXED_SCALE_MILLI;
		return IIO_VAL_INT_PLUS_MICRO;

	default:
		return -EINVAL;
	}
}

static const struct iio_info bitsadc_iio_info = {
	.read_raw = bitsadc_read_raw,
};

/* ---------------- hrtimer: triangle wave + LED threshold ---------------- */

static enum hrtimer_restart bitsadc_timer_fn(struct hrtimer *timer)
{
	struct bitsadc_state *st = container_of(timer, struct bitsadc_state, timer);
	int cur = READ_ONCE(st->sample);
	int next = cur + st->direction * WAVE_STEP;

	if (next >= WAVE_MAX) {
		next = WAVE_MAX;
		st->direction = -1;
	} else if (next <= 0) {
		next = 0;
		st->direction = 1;
	}

	/*
	 * This callback runs in hard-interrupt (atomic) context: hrtimer
	 * callbacks execute directly from the timer interrupt, so they
	 * must never sleep, take a mutex, call anything that might block
	 * (GFP_KERNEL allocation, blocking I/O, etc.), or run for long.
	 * WRITE_ONCE()/READ_ONCE() are sufficient here (no mutex/spinlock
	 * needed) because the only shared state is a single int written
	 * by exactly one context (this timer callback) and read by
	 * read_raw() from process context; on a machine with a natively
	 * aligned int this store/load is already atomic at the hardware
	 * level, so the *_ONCE() macros exist purely to stop the compiler
	 * from caching/reordering/tearing the access - not to add mutual
	 * exclusion, since there is only one writer.
	 */
	WRITE_ONCE(st->sample, next);

	led_set_brightness(&st->led, (next > threshold) ? 1 : 0);

	hrtimer_forward_now(timer, ns_to_ktime(BITSADC_PERIOD_NS));
	return HRTIMER_RESTART;
}

/* ---------------- LED classdev ops ---------------- */

/*
 * This LED is purely a software/sysfs indicator with no real hardware
 * behind it, so there is nothing to drive. But led_classdev requires
 * either brightness_set (atomic context, used here) or
 * brightness_set_blocking to be present - without one, led_set_brightness()
 * has no op to call and fails every time with -ENOTSUPP (-524). This is
 * called from the hrtimer callback, i.e. atomic/interrupt context, so it
 * must not sleep - an empty body is safe and correct here.
 */
static void bitsadc_brightness_set(struct led_classdev *led_cdev,
				    enum led_brightness brightness)
{
}

/* ---------------- platform driver probe/remove ---------------- */

static int bitsadc_probe(struct platform_device *pdev)
{
	struct iio_dev *indio_dev;
	struct bitsadc_state *st;
	int ret;

	indio_dev = devm_iio_device_alloc(&pdev->dev, sizeof(*st));
	if (!indio_dev)
		return -ENOMEM;

	st = iio_priv(indio_dev);
	st->sample = 0;
	st->direction = 1;

	indio_dev->name = BITSADC_NAME;
	indio_dev->info = &bitsadc_iio_info;
	indio_dev->modes = INDIO_DIRECT_MODE;
	indio_dev->channels = bitsadc_channels;
	indio_dev->num_channels = ARRAY_SIZE(bitsadc_channels);

	ret = devm_iio_device_register(&pdev->dev, indio_dev);
	if (ret)
		return ret;

	st->led.name = "bits:status:adc";
	st->led.max_brightness = 1;
	st->led.brightness = 0;
	st->led.flags = 0;
	st->led.brightness_set = bitsadc_brightness_set;

	ret = devm_led_classdev_register(&pdev->dev, &st->led);
	if (ret)
		return ret;

	hrtimer_init(&st->timer, CLOCK_MONOTONIC, HRTIMER_MODE_REL);
	st->timer.function = bitsadc_timer_fn;

	platform_set_drvdata(pdev, st);

	hrtimer_start(&st->timer, ns_to_ktime(BITSADC_PERIOD_NS), HRTIMER_MODE_REL);

	pr_info("probed: threshold=%d\n", threshold);
	return 0;
}

/*
 * platform_driver's .remove callback changed from returning int to
 * returning void in Linux 6.11 (commit 0edb555a65d1...). Support both
 * so this driver builds cleanly whichever side of that change the
 * target kernel is on.
 */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 11, 0)
static void bitsadc_remove(struct platform_device *pdev)
{
	struct bitsadc_state *st = platform_get_drvdata(pdev);

	/*
	 * Must cancel the hrtimer BEFORE devm teardown runs: hrtimer_cancel()
	 * blocks until any in-flight callback finishes, guaranteeing the
	 * callback never fires again and never races with the IIO/LED
	 * device structures being freed by the devm cleanup that follows.
	 */
	hrtimer_cancel(&st->timer);

	pr_info("removed\n");
}
#else
static int bitsadc_remove(struct platform_device *pdev)
{
	struct bitsadc_state *st = platform_get_drvdata(pdev);

	hrtimer_cancel(&st->timer);

	pr_info("removed\n");
	return 0;
}
#endif

static struct platform_driver bitsadc_driver = {
	.driver = {
		.name = BITSADC_NAME,
	},
	.probe  = bitsadc_probe,
	.remove = bitsadc_remove,
};

/* ---------------- module-local platform_device (name-based match, no DT) --- */

static struct platform_device *bitsadc_pdev;

static int __init bitsadc_init(void)
{
	int ret;

	ret = platform_driver_register(&bitsadc_driver);
	if (ret)
		return ret;

	bitsadc_pdev = platform_device_register_simple(BITSADC_NAME, -1, NULL, 0);
	if (IS_ERR(bitsadc_pdev)) {
		ret = PTR_ERR(bitsadc_pdev);
		platform_driver_unregister(&bitsadc_driver);
		return ret;
	}

	return 0;
}

static void __exit bitsadc_exit(void)
{
	platform_device_unregister(bitsadc_pdev);
	platform_driver_unregister(&bitsadc_driver);
}

module_init(bitsadc_init);
module_exit(bitsadc_exit);

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Ruchit Sheta <2025CA01037>");
MODULE_DESCRIPTION("bitsadc: emulated IIO ADC with hrtimer waveform and LED threshold indicator");
