/*
 *
 * (C) COPYRIGHT 2015, 2017 ARM Limited. All rights reserved.
 *
 * This program is free software and is provided to you under the terms of the
 * GNU General Public License version 2 as published by the Free Software
 * Foundation, and any use by you of this program is subject to the terms
 * of such GNU licence.
 *
 * A copy of the licence is included with the program, and can also be obtained
 * from Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor,
 * Boston, MA  02110-1301, USA.
 *
 */



#include <mali_kbase.h>
#include <mali_kbase_defs.h>
#include <linux/pm_runtime.h>
#include <linux/clk.h>
#include <linux/version.h>
#ifdef CONFIG_MALI_DEVFREQ
#include <linux/pm_opp.h>
#endif
#include "mali_kbase_config_platform.h"

#ifdef CONFIG_MALI_DEVFREQ
/*
 * The power domain of the GPU is switched on and off with the GPU clock at
 * the rate it had when the GPU went idle. Rockchip SoCs, at least, can fail
 * to power the domain up when that is the highest operating point, which
 * happens when devfreq keeps the clock there (userspace or performance
 * governor), so put the clock at the lowest operating point around the
 * power domain transitions.
 */
static void kbase_gpu_clk_set_power_down_rate(struct kbase_device *kbdev)
{
	unsigned long freq = 0;
	struct dev_pm_opp *opp;

	if (!kbdev->clock)
		return;

#if LINUX_VERSION_CODE >= KERNEL_VERSION(4, 11, 0)
	opp = dev_pm_opp_find_freq_ceil(kbdev->dev, &freq);
	if (IS_ERR(opp))
		return;
	dev_pm_opp_put(opp);
#else
	rcu_read_lock();
	opp = dev_pm_opp_find_freq_ceil(kbdev->dev, &freq);
	rcu_read_unlock();
	if (IS_ERR(opp))
		return;
#endif

	if (clk_get_rate(kbdev->clock) > freq &&
	    clk_set_rate(kbdev->clock, freq))
		dev_err(kbdev->dev, "Failed to set the power down clock rate\n");
}

static void kbase_gpu_clk_restore_rate(struct kbase_device *kbdev)
{
	if (!kbdev->clock || !kbdev->current_freq)
		return;

	if (clk_get_rate(kbdev->clock) != kbdev->current_freq &&
	    clk_set_rate(kbdev->clock, kbdev->current_freq))
		dev_err(kbdev->dev, "Failed to restore the clock rate\n");
}
#else
static inline void kbase_gpu_clk_set_power_down_rate(struct kbase_device *kbdev)
{
}

static inline void kbase_gpu_clk_restore_rate(struct kbase_device *kbdev)
{
}
#endif

static int pm_callback_power_on(struct kbase_device *kbdev)
{
	int ret = 1; /* Assume GPU has been powered off */
	int error;

	dev_dbg(kbdev->dev, "pm_callback_power_on %p\n",
			(void *)kbdev->dev->pm_domain);

	/* devfreq may have raised the clock while the GPU was suspended */
	if (pm_runtime_status_suspended(kbdev->dev))
		kbase_gpu_clk_set_power_down_rate(kbdev);
	error = pm_runtime_get_sync(kbdev->dev);
	if (error == 1) {
		/*
		 * Let core know that the chip has not been
		 * powered off, so we can save on re-initialization.
		 */
		ret = 0;
	}

	dev_dbg(kbdev->dev, "pm_runtime_get_sync returned %d\n", error);

	return ret;
}

static void pm_callback_power_off(struct kbase_device *kbdev)
{
	dev_dbg(kbdev->dev, "pm_callback_power_off\n");

	pm_runtime_mark_last_busy(kbdev->dev);
	pm_runtime_put_autosuspend(kbdev->dev);
}

int kbase_device_runtime_init(struct kbase_device *kbdev)
{
	int ret = 0;

	dev_dbg(kbdev->dev, "kbase_device_runtime_init\n");

	pm_runtime_set_autosuspend_delay(kbdev->dev, AUTO_SUSPEND_DELAY);
	pm_runtime_use_autosuspend(kbdev->dev);

	pm_runtime_set_active(kbdev->dev);
	pm_runtime_enable(kbdev->dev);

	if (!pm_runtime_enabled(kbdev->dev)) {
		dev_warn(kbdev->dev, "pm_runtime not enabled");
		ret = -ENOSYS;
	}

	return ret;
}

void kbase_device_runtime_disable(struct kbase_device *kbdev)
{
	dev_dbg(kbdev->dev, "kbase_device_runtime_disable\n");
	pm_runtime_disable(kbdev->dev);
}

static int pm_callback_runtime_on(struct kbase_device *kbdev)
{
	dev_dbg(kbdev->dev, "pm_callback_runtime_on\n");

	kbase_gpu_clk_restore_rate(kbdev);

	return 0;
}

static void pm_callback_runtime_off(struct kbase_device *kbdev)
{
	dev_dbg(kbdev->dev, "pm_callback_runtime_off\n");

	kbase_gpu_clk_set_power_down_rate(kbdev);
}

static void pm_callback_resume(struct kbase_device *kbdev)
{
	int ret = pm_callback_runtime_on(kbdev);

	WARN_ON(ret);
}

static void pm_callback_suspend(struct kbase_device *kbdev)
{
	pm_callback_runtime_off(kbdev);
}

struct kbase_pm_callback_conf pm_callbacks = {
	.power_on_callback = pm_callback_power_on,
	.power_off_callback = pm_callback_power_off,
	.power_suspend_callback = pm_callback_suspend,
	.power_resume_callback = pm_callback_resume,
#ifdef KBASE_PM_RUNTIME
	.power_runtime_init_callback = kbase_device_runtime_init,
	.power_runtime_term_callback = kbase_device_runtime_disable,
	.power_runtime_on_callback = pm_callback_runtime_on,
	.power_runtime_off_callback = pm_callback_runtime_off,
#else				/* KBASE_PM_RUNTIME */
	.power_runtime_init_callback = NULL,
	.power_runtime_term_callback = NULL,
	.power_runtime_on_callback = NULL,
	.power_runtime_off_callback = NULL,
#endif				/* KBASE_PM_RUNTIME */
};


