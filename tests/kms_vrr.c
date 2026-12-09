/*
 * Copyright 2018 Advanced Micro Devices, Inc.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER(S) OR AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR
 * OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE,
 * ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR
 * OTHER DEALINGS IN THE SOFTWARE.
 */

/**
 * TEST: kms vrr
 * Category: Display
 * Description: Test to validate diffent features of VRR
 * Driver requirement: i915, xe
 * Mega feature: Adaptive Sync
 */

#include "igt.h"
#include "igt_pm.h"
#include "igt_psr.h"
#include "i915/intel_drrs.h"
#include "igt_vrr.h"
#include "sw_sync.h"
#include <fcntl.h>
#include <signal.h>

/**
 * SUBTEST: flip-basic
 * Description: Tests that VRR is enabled and that the difference between flip
 *              timestamps converges to the requested rate
 *
 * SUBTEST: flip-basic-fastset
 * Description: Tests that VRR is enabled without modeset and that the difference
 *              between flip timestamps converges to the requested rate
 *
 * SUBTEST: flip-dpms
 * Description: Tests with DPMS that VRR is enabled and that the difference
 *              between flip timestamps converges to the requested rate.
 *
 * SUBTEST: flip-suspend
 * Description: Tests that VRR is enabled and that the difference between flip
 *              timestamps converges to the requested rate in a suspend test
 *
 * SUBTEST: flipline
 * Description: Make sure that flips happen at flipline decision boundary.
 *
 * SUBTEST: seamless-rr-switch-vrr
 * Description: Test to switch RR seamlessly without modeset.
 *
 * SUBTEST: seamless-rr-switch-drrs
 * Description: Test to switch RR seamlessly without modeset.
 * Mega feature: General Display Features
 *
 * SUBTEST: seamless-rr-switch-virtual-top-down
 * Description: Vrr seamless refresh rate switch for virtual modes, traversing
 *              the full range from the highest to the lowest refresh rate.
 *
 * SUBTEST: seamless-rr-switch-virtual-bottom-up
 * Description: Vrr seamless refresh rate switch for virtual modes, traversing
 *              the full range from the lowest to the highest refresh rate.
 *
 * SUBTEST: lobf
 * Description: Test to validate link-off between active frames in non-psr
 *              operation
 *
 * SUBTEST: max-min
 * Description: Oscillates between highest and lowest refresh each frame for
 *              manual flicker profiling
 *
 * SUBTEST: negative-basic
 * Description: Make sure that VRR should not be enabled on the Non-VRR panel.
 *
 * SUBTEST: lobf-dc3co
 * Description: Test DC3CO entry during LOBF.
 *
 * SUBTEST: cmrr-desktop-mode
 * Description: Test to set a desktop mode CMRR target refresh rate and verify
 *              it is correctly applied.
 *
 * SUBTEST: cmrr-video-mode
 * Description: Test to set standard video timing refresh rates via CMRR
 *              and verify each target rate is correctly applied.
 */

#define NSECS_PER_SEC (1000000000ull)
#define CMRR_NUMERATOR 1000ULL
#define CMRR_DENOMINATOR 1000ULL
#define CMRR_VIDEO_MODE_DENOMINATOR 1001ULL
#define TARGET_RR_SAMP_COUNT 100

/* Acceptable deviation from the expected refresh rate. */
#define CMRR_RR_TOLERANCE_HZ 0.02

/*
 * Each test measurement step runs for ~5 seconds.
 * This gives a decent sample size + enough time for any adaptation to occur if necessary.
 */
#define TEST_DURATION_NS (5000000000ull)

#define LOBF_IDLE_DURATION_NS (1000000000ull)

/* Refresh rate step (Hz) of the virtual RR sweeps. */
#define VIRTUAL_RR_STEP_HZ 10

enum {
	TEST_BASIC = 1 << 0,
	TEST_DPMS = 1 << 1,
	TEST_SUSPEND = 1 << 2,
	TEST_FLIPLINE = 1 << 3,
	TEST_SEAMLESS_VRR = 1 << 4,
	TEST_SEAMLESS_DRRS = 1 << 5,
	TEST_SEAMLESS_VIRTUAL_RR_TOP_DOWN = 1 << 6,
	TEST_SEAMLESS_VIRTUAL_RR_BOTTOM_UP = 1 << 7,
	TEST_FASTSET = 1 << 8,
	TEST_MAXMIN = 1 << 9,
	TEST_LINK_OFF = 1 << 10,
	TEST_NEGATIVE = 1 << 11,
	TEST_FORCE_RR = 1 << 12,
	TEST_CMRR_DESKTOP_MODE = 1 << 13,
	TEST_CMRR_VIDEO_MODE = 1 << 14,
};

enum {
	CMRR_VIDEO_MODE,
	CMRR_DESKTOP_MODE,
	CMRR_DISABLE,
};

enum {
	HIGH_RR_MODE,
	LOW_RR_MODE,
	RR_MODES_COUNT,
};

typedef struct range {
	unsigned int min;
	unsigned int max;
} range_t;

typedef struct vtest_ns {
	uint64_t min;
	uint64_t rate_ns;
	uint64_t max;
} vtest_ns_t;

typedef struct tolerance_config{
	int min_rate;	/* Min refresh rate in Hz */
	int max_rate;	/* Max refresh rate in Hz */
	int tolerance;	/* Tolerance in Hz */
} tolerance_config_t;

/*
 * Tolerance values are determined based on predefined ranges
 * ≤ 120 Hz: +/- 1
 * 121-240 Hz: +/- 10
 * > 240 Hz: +/- 20
 */
tolerance_config_t tolerance_table[] = {
	{1, 120, 1},
	{121, 240, 10},
	{241, INT_MAX, 20}
};

typedef struct data {
	igt_display_t display;
	int drm_fd;
	int debugfs_fd;
	igt_plane_t *primary;
	igt_fb_t fb[2];
	range_t range;
	drmModeModeInfo switch_modes[RR_MODES_COUNT];
	vtest_ns_t vtest_ns;
	uint64_t duration_ns;
	bool static_image;
	uint32_t flag;
} data_t;

typedef void (*test_t)(data_t*, igt_crtc_t *crtc, igt_output_t*, uint32_t);

/* Converts a timespec structure to nanoseconds. */
static uint64_t timespec_to_ns(struct timespec *ts)
{
	return ts->tv_sec * NSECS_PER_SEC + ts->tv_nsec;
}

/*
 * Gets an event from DRM and returns its timestamp in nanoseconds.
 * Asserts if the event from DRM is not matched with requested one.
 *
 * This blocks until the event is received.
 */
static uint64_t get_kernel_event_ns(data_t *data, uint32_t event)
{
	struct drm_event_vblank ev;

	igt_set_timeout(1, "Waiting for an event\n");
	igt_assert_eq(read(data->drm_fd, &ev, sizeof(ev)), sizeof(ev));
	igt_assert_eq(ev.base.type, event);
	igt_reset_timeout();

	return ev.tv_sec * NSECS_PER_SEC + ev.tv_usec * 1000ull;
}

/*
 * Returns the current CLOCK_MONOTONIC time in nanoseconds.
 * The regular IGT helpers can't be used since they default to
 * CLOCK_MONOTONIC_RAW - which isn't what the kernel uses for its timestamps.
 */
static uint64_t get_time_ns(void)
{
	struct timespec ts;
	memset(&ts, 0, sizeof(ts));
	errno = 0;

	if (!clock_gettime(CLOCK_MONOTONIC, &ts))
		return timespec_to_ns(&ts);

	igt_warn("Could not read monotonic time: %s\n", strerror(errno));
	igt_fail(-errno);

	return 0;
}

/* Instead of running on default mode, loop through the connector modes
 * and find the mode with max refresh rate to exercise full vrr range.
 */
static drmModeModeInfo
output_mode_with_maxrate(igt_output_t *output, unsigned int vrr_max)
{
	int i;
	drmModeConnectorPtr connector = output->config.connector;
	drmModeModeInfo mode = *igt_output_get_mode(output);

	igt_info("Default Mode: ");
	kmstest_dump_mode(&mode);

	for (i = 0; i < connector->count_modes; i++)
		if (connector->modes[i].vrefresh > mode.vrefresh &&
		    connector->modes[i].vrefresh <= vrr_max)
			mode = connector->modes[i];

	return mode;
}

/**
 * get_mode_with_video_timing:
 * @output: Display output containing connector mode list
 * @fps: Requested integer refresh rate in Hz
 * @matched_mode: Returned mode that matches @fps
 *
 * Find and return a connector mode that matches the requested
 * video timing refresh rate in Hz.
 *
 * Returns: true when a mode is found, false otherwise
 */

static bool
get_mode_with_video_timing(igt_output_t *output, uint32_t fps,
			   drmModeModeInfo *matched_mode)
{
	drmModeConnectorPtr connector;

	connector = output->config.connector;
	if (!connector)
		return false;

	for (int i = 0; i < connector->count_modes; i++) {
		if (connector->modes[i].vrefresh == fps) {
			*matched_mode = connector->modes[i];
			return true;
		}
	}

	return false;
}

static drmModeModeInfo
low_rr_mode_with_same_res(igt_output_t *output, unsigned int vrr_min)
{
	int i;
	drmModeConnectorPtr connector = output->config.connector;
	drmModeModeInfo mode = *igt_output_get_mode(output);

	for (i = 0; i < connector->count_modes; i++)
		if (connector->modes[i].hdisplay == mode.hdisplay &&
		    connector->modes[i].vdisplay == mode.vdisplay &&
		    connector->modes[i].vrefresh < mode.vrefresh &&
		    connector->modes[i].vrefresh >= vrr_min)
			mode = connector->modes[i];

	return mode;
}

static bool
virtual_rr_vrr_range_mode(data_t *data, drmModeModeInfo *mode, float virtual_refresh_rate)
{
	uint64_t clock_hz = mode->clock * 1000;
	uint32_t virtual_vtotal;

	virtual_vtotal = clock_hz / (mode->htotal * virtual_refresh_rate);
	if (is_intel_device(data->drm_fd) && virtual_vtotal > 8192) {
		igt_info("VTotal (%u) exceeds 8192 at %.2f Hz, skipping\n",
			 virtual_vtotal, virtual_refresh_rate);
		return false;
	}

	mode->vsync_start = virtual_vtotal - (mode->vtotal - mode->vsync_start);
	mode->vsync_end   = virtual_vtotal - (mode->vtotal - mode->vsync_end);
	mode->vtotal = virtual_vtotal;
	mode->vrefresh = virtual_refresh_rate;
	return true;
}

/*
 * Virtual RR modes are derived from the HIGH_RR mode, so they all keep its
 * pixel clock and every transition stays a fastset. That is only meaningful
 * on an eDP panel when the mode we start from is the highest one. A panel
 * with a single mode (a VRR range only) is supported too.
 *
 * @same_clock is cleared when another refresh rate uses a different pixel
 * clock than the start mode.
 */
static bool
virtual_rr_supported(data_t *data, igt_output_t *output, bool *same_clock)
{
	drmModeConnector *connector = output->config.connector;
	drmModeModeInfo *high = &data->switch_modes[HIGH_RR_MODE];

	*same_clock = true;

	if (connector->connector_type != DRM_MODE_CONNECTOR_eDP) {
		igt_debug("Connector %s is not eDP\n", output->name);
		return false;
	}

	/* No usable VRR range: nothing to sweep, and 0 Hz would divide by zero. */
	if (!data->range.min || data->range.max <= data->range.min) {
		igt_debug("%s: no usable VRR range (%u-%u Hz)\n",
			  output->name, data->range.min, data->range.max);
		return false;
	}

	for (int i = 0; i < connector->count_modes; i++) {
		drmModeModeInfo *mode = &connector->modes[i];

		if (mode->hdisplay != high->hdisplay ||
		    mode->vdisplay != high->vdisplay)
			continue;

		/* Starting from a lower mode is not allowed. */
		if (mode->vrefresh > high->vrefresh &&
		    mode->vrefresh <= data->range.max) {
			igt_debug("%s: mode %ux%u@%u is higher than the start mode\n",
				  output->name, mode->hdisplay, mode->vdisplay,
				  mode->vrefresh);
			return false;
		}

		if (mode->vrefresh != high->vrefresh) {
			igt_debug("Multiple RR panel: %u kHz/%u Hz vs %u kHz/%u Hz (%s clock)\n",
				  high->clock, high->vrefresh,
				  mode->clock, mode->vrefresh,
				  mode->clock == high->clock ? "same" : "different");
			if (mode->clock != high->clock)
				*same_clock = false;
		}
	}

	return true;
}

/* Read min and max vrr range from the connector debugfs. */
static range_t
get_vrr_range(data_t *data, igt_output_t *output)
{
	char buf[256];
	char *start_loc;
	int fd, res;
	range_t range;

	fd = igt_debugfs_connector_dir(data->drm_fd, output->name, O_RDONLY);
	igt_assert_lte(0, fd);

	res = igt_debugfs_simple_read(fd, "vrr_range", buf, sizeof(buf));
	igt_require(res > 0);

	close(fd);

	igt_assert(start_loc = strstr(buf, "Min: "));
	igt_assert_eq(sscanf(start_loc, "Min: %u", &range.min), 1);

	igt_assert(start_loc = strstr(buf, "Max: "));
	igt_assert_eq(sscanf(start_loc, "Max: %u", &range.max), 1);

	return range;
}

/* Returns true if driver supports VRR. */
static bool has_vrr(igt_output_t *output)
{
	return igt_output_has_prop(output, IGT_CONNECTOR_VRR_CAPABLE);
}

/* Returns true if an output supports VRR. */
static bool vrr_capable(igt_output_t *output)
{
	return igt_output_get_prop(output, IGT_CONNECTOR_VRR_CAPABLE);
}

/* Toggles variable refresh rate on the pipe. */
static void set_vrr_on_crtc(data_t *data, igt_crtc_t *crtc,
			    bool need_modeset, bool enabled)
{
	igt_crtc_set_prop_value(crtc,
				    IGT_CRTC_VRR_ENABLED,
				    enabled);

	igt_assert(igt_display_try_commit_atomic(&data->display,
						 need_modeset ? DRM_MODE_ATOMIC_ALLOW_MODESET : 0,
						 NULL) == 0);
}

static void paint_bar(cairo_t *cr, unsigned int x, unsigned int y,
		      unsigned int w, unsigned int h,
		      unsigned int bar, unsigned int num_bars,
		      float start_r, float start_g, float start_b,
		      float end_r, float end_g, float end_b)
{
	float progress = (float)bar / (float)num_bars;
	float color[] = {
		start_r + progress * (end_r - start_r),
		start_g + progress * (end_g - start_g),
		start_b + progress * (end_b - start_b)
	};
	igt_paint_color(cr, x, y, w, h,
			color[0] > 0 ? color[0] : 0.0,
			color[1] > 0 ? color[1] : 0.0,
			color[2] > 0 ? color[2] : 0.0);
}

/* Prepare the display for testing on the given pipe. */
static void prepare_test(data_t *data, igt_output_t *output, igt_crtc_t *crtc)
{
	unsigned int num_bars = 256;
	drmModeModeInfo mode;
	cairo_t *cr;
	int bar_width, bar_height, bar_remaining, horizontal_bar_height;
	int num_painted_fbs;

	mode = *igt_output_get_mode(output);

	data->vtest_ns.min = igt_kms_frame_time_from_vrefresh(data->range.min);
	data->vtest_ns.max = igt_kms_frame_time_from_vrefresh(data->range.max);

	/* If unspecified on the command line, default rate to the midpoint */
	if (!(data->flag & TEST_FORCE_RR)) {
		range_t *range = &data->range;
		data->vtest_ns.rate_ns = igt_kms_frame_time_from_vrefresh(
						(range->min + range->max) / 2);
	}

	if (data->duration_ns == 0)
		data->duration_ns = TEST_DURATION_NS;

	/* Prepare resources */
	igt_create_color_fb(data->drm_fd, mode.hdisplay, mode.vdisplay,
			    DRM_FORMAT_XRGB8888, DRM_FORMAT_MOD_LINEAR,
			    0.50, 0.50, 0.50, &data->fb[0]);

	igt_create_color_fb(data->drm_fd, mode.hdisplay, mode.vdisplay,
			    DRM_FORMAT_XRGB8888, DRM_FORMAT_MOD_LINEAR,
			    0.50, 0.50, 0.50, &data->fb[1]);

	bar_width = mode.hdisplay / num_bars;
	horizontal_bar_height = mode.vdisplay / 8;
	bar_height = mode.vdisplay - horizontal_bar_height * 2;
	bar_remaining = mode.hdisplay % bar_width;
	num_painted_fbs = data->static_image ? 2 : 1;
	for (int i = 0; i < num_painted_fbs; ++i) {
		cr = igt_get_cairo_ctx(data->drm_fd, &data->fb[i]);
		for (int j = 0; j < num_bars; ++j) {
			unsigned int width = bar_width;
			if (j == num_bars - 1)
				width += bar_remaining;

			/* Red->Green->Blue gradient */
			if (j < num_bars / 2)
				paint_bar(cr, j * bar_width, 0, width,
					  bar_height,
					  j, num_bars / 2,
					  1.0, 0.0, 0.0, 0.0, 1.0, 0.0);
			else
				paint_bar(cr, j * bar_width, 0, width,
					  bar_height,
					  j - num_bars / 2, num_bars / 2,
					  0.0, 1.0, 0.0, 0.0, 0.0, 1.0);
		}
		igt_paint_color(cr, 0, mode.vdisplay - horizontal_bar_height,
				mode.hdisplay, horizontal_bar_height,
				1.00, 1.00, 1.00);
		igt_put_cairo_ctx(cr);
	}

	/* Take care of any required modesetting before the test begins. */
	data->primary = igt_output_get_plane_type(output, DRM_PLANE_TYPE_PRIMARY);
	igt_plane_set_fb(data->primary, &data->fb[0]);

	/* Clear vrr_enabled state before enabling it, because
	 * it might be left enabled if the previous test fails.
	 */
	igt_crtc_set_prop_value(crtc,
				    IGT_CRTC_VRR_ENABLED, 0);

	igt_display_commit2(&data->display, COMMIT_ATOMIC);
}

/* Performs an atomic non-blocking page-flip on a pipe. */
static void
do_flip(data_t *data, igt_fb_t *fb)
{
	int ret;

	igt_set_timeout(1, "Scheduling page flip\n");

	igt_plane_set_fb(data->primary, fb);

	do {
		ret = igt_display_try_commit_atomic(&data->display,
				  DRM_MODE_ATOMIC_NONBLOCK |
				  DRM_MODE_PAGE_FLIP_EVENT,
				  data);
	} while (ret == -EBUSY);

	igt_assert_eq(ret, 0);
	igt_reset_timeout();
}

static void
calculate_tolerance(uint64_t *threshold_hi, uint64_t *threshold_lo, uint64_t rates_ns)
{
	uint32_t refresh_rate = NSECS_PER_SEC / rates_ns;

	if (refresh_rate <= 0)
		return;

	/*
	 * Current IGT implementation follows this sequence:
	 * 1. Perform a page flip (`do_flip`).
	 * 2. Wait for the flip completion event.
	 * 3. Compare the timestamp of the flip completion event with the previous frame’s
	 *    completion timestamp.
	 * 4. Adjust CPU cycle burning based on the relative frame time.
	 * 5. Tolerance Check: Determine if the flip completion time falls within
	 *    the acceptable range.
	 *
	 * We set a tolerance value as the acceptable range of time within which a
	 * flip completion event should occur. If a flip completes too early or too
	 * late, it is marked as out of tolerance.
	 * As a result, additional CPU cycles are burned to match the `target_ns`.
	 * Even if the next frame is on time, the total frame time now includes:
	 * Burned CPU cycle time (from the previous frame) + Flip completion event time.
	 * This leads to miscalculation, causing **false out-of-range detections**.
	 * The impact is more significant on High Refresh Rate (HRR) panels, where:
	 * The allowed tolerance window is smaller and more correction time is required.
	 * i.e. for 210hz (4.762ms), allowed range is 209hz(4.784ms) to 211hz(4.739ms).
	 * This comes just 23 microsecond tolerance, which is much lesser
	 * for accounting HW/SW latency, CPU burn cycle latency and correction logic
	 * applied in igt for validation.
	 *
	 * To address this implement a Bucketing Strategy:
	 * Provide a small tolerance buffer to allow IGT tests to account for correction.
	 * Based on range of asked refresh rate. This prevents excessive failures due to minor
	 * timing adjustments.
	 */
	for (int i = 0; i < ARRAY_SIZE(tolerance_table); i++) {
		if (refresh_rate >= tolerance_table[i].min_rate &&
		    refresh_rate <= tolerance_table[i].max_rate) {
			*threshold_hi =
				NSECS_PER_SEC / (((float)NSECS_PER_SEC / rates_ns) +
							tolerance_table[i].tolerance);
			*threshold_lo =
				NSECS_PER_SEC / (((float)NSECS_PER_SEC / rates_ns) -
							tolerance_table[i].tolerance);

			return;
		}
	}
}

/*
 * Flips at the given rate and measures against the expected value.
 * Returns the pass rate as a percentage from 0 - 100.
 *
 * The VRR API is quite flexible in terms of definition - the driver
 * can arbitrarily restrict the bounds further than the absolute
 * min and max range. But VRR is really about extending the flip
 * to prevent stuttering or to match a source content rate.
 */
static uint32_t
flip_and_measure(data_t *data, igt_output_t *output,
		 uint64_t *rates_ns, int num_rates, uint64_t duration_ns)
{
	uint64_t start_ns, last_event_ns, target_ns, exp_rate_ns;
	uint32_t total_flip = 0, total_pass = 0;
	bool front = false;
	vtest_ns_t vtest_ns = data->vtest_ns;
	uint64_t *threshold_hi, *threshold_lo;

	threshold_hi = malloc(sizeof(uint64_t) * num_rates);
	threshold_lo = malloc(sizeof(uint64_t) * num_rates);
	igt_assert(threshold_hi && threshold_lo);

	for (int i = 0; i < num_rates; ++i) {
		if ((rates_ns[i] <= vtest_ns.min) && (rates_ns[i] >= vtest_ns.max))
			exp_rate_ns = rates_ns[i];
		else
			exp_rate_ns = vtest_ns.max;

		calculate_tolerance(&threshold_hi[i], &threshold_lo[i], exp_rate_ns);

		if (!(data->flag & TEST_LINK_OFF))
			igt_info("Requested rate[%d]: %" PRIu64 " ns (%.2f Hz), Expected rate between: %" PRIu64 " ns (%.2f Hz) to %" PRIu64 " ns (%.2f Hz)\n",
				 i, rates_ns[i], (float)NSECS_PER_SEC / rates_ns[i],
				 threshold_hi[i], (float)NSECS_PER_SEC / threshold_hi[i],
				 threshold_lo[i], (float)NSECS_PER_SEC / threshold_lo[i]);
	}

	/* Align with the flip completion event to speed up convergence. */
	do_flip(data, &data->fb[0]);
	start_ns = last_event_ns = target_ns = get_kernel_event_ns(data,
							DRM_EVENT_FLIP_COMPLETE);

	for (int i = 0;;++i) {
		uint64_t event_ns, wait_ns;
		int64_t diff_ns;
		uint64_t rate_ns = rates_ns[(i + 1) % num_rates];
		uint64_t th_lo_ns = threshold_lo[i % num_rates];
		uint64_t th_hi_ns = threshold_hi[i % num_rates];

		front = !front;
		do_flip(data, front ? &data->fb[1] : &data->fb[0]);

		/* We need to cpture flip event instead of vblank event,
		 * because vblank is triggered after each frame, but depending
		 * on the vblank evasion time flip might or might not happen in
		 * that same frame.
		 */
		event_ns = get_kernel_event_ns(data, DRM_EVENT_FLIP_COMPLETE);

		igt_debug("event_ns - last_event_ns: %" PRIu64 " (%.2f Hz)\n",
			  event_ns - last_event_ns,
			  (float)NSECS_PER_SEC / (event_ns - last_event_ns));

		/*
		 * Check if the difference between the two flip timestamps
		 * was within the required threshold from the expected rate.
		 */
		diff_ns = event_ns - last_event_ns;

		if (llabs(diff_ns) < th_lo_ns && llabs(diff_ns) > th_hi_ns)
			total_pass += 1;

		last_event_ns = event_ns;
		total_flip += 1;

		if (event_ns - start_ns > duration_ns)
			break;

		/*
		 * Burn CPU until next timestamp, sleeping isn't accurate enough.
		 * The target timestamp is based on the delta b/w event timestamps
		 * and whatever the time left to reach the expected refresh rate.
		 */
		diff_ns = event_ns - target_ns;
		wait_ns = ((diff_ns + rate_ns - 1) / rate_ns) * rate_ns;
		wait_ns -= diff_ns;
		target_ns = event_ns + wait_ns;

		/*
		 * FIXME: This logic makes next immediate frame time calculation
		 * in inconsistent state, even if next flip comes on correct time,
		 * it will be marked as fail due to time difference from previous
		 * flip. Needs to reset at every cycle for correct measurement.
		 * Once this is corrected, igt/test can ask for more stricter pass
		 * criteria.
		 */

		while (get_time_ns() < target_ns - 10);
	}

	if (!(data->flag & TEST_LINK_OFF)) {
		igt_info("Completed %u flips, %u were in threshold for [", total_flip, total_pass);

		for (int i = 0; i < num_rates; ++i) {
			igt_info("(%llu Hz) %" PRIu64 "ns%s", (NSECS_PER_SEC / rates_ns[i]),
				 rates_ns[i], i < num_rates - 1 ? "," : "");
		}
		igt_info("]\n");

		return total_flip ? ((total_pass * 100) / total_flip) : 0;
	}
	return 0;
}

/* Measure and verify the effective refresh rate against the expected CMRR target rate. */
static void
flip_and_measure_target_rr(data_t *data, igt_crtc_t *crtc,
			   double vrefresh, uint32_t cmrr_mode)
{
	uint64_t last_vblank_ns, vblank_ns, frame_time_ns;
	uint64_t total_frame_time_ns = 0;
	uint32_t last_seq, seq, seq_delta;
	uint32_t err_frames = 0, valid_frames;
	double avg_frame_time_ns, avg_refresh_rate;
	double expected_rr = 0;
	bool front = false;
	uint32_t i;

	switch (cmrr_mode) {
	case CMRR_VIDEO_MODE:
		expected_rr = (vrefresh * CMRR_NUMERATOR) /
			      (double)CMRR_VIDEO_MODE_DENOMINATOR;
		break;
	case CMRR_DESKTOP_MODE:
		expected_rr = (vrefresh * CMRR_NUMERATOR) /
			      (double)CMRR_DENOMINATOR;
		break;
	case CMRR_DISABLE:
		expected_rr = vrefresh;
		break;
	default:
		igt_assert_f(0, "Invalid CMRR mode %u\n", cmrr_mode);
	}

	do_flip(data, &data->fb[0]);
	(void)get_kernel_event_ns(data, DRM_EVENT_FLIP_COMPLETE);
	igt_wait_for_vblank_ts_seq(crtc, &last_vblank_ns, &last_seq);

	for (i = 0; i < TARGET_RR_SAMP_COUNT; i++) {
		front = !front;

		do_flip(data, front ? &data->fb[1] : &data->fb[0]);
		igt_wait_for_vblank_ts_seq(crtc, &vblank_ns, &seq);
		(void)get_kernel_event_ns(data, DRM_EVENT_FLIP_COMPLETE);

		frame_time_ns = vblank_ns - last_vblank_ns;
		seq_delta = seq - last_seq;

		last_vblank_ns = vblank_ns;
		last_seq = seq;

		/*
		 * Use only single-frame intervals. If delta > 1, one or
		 * more vblanks were missed, so the interval is not valid
		 * for calculating the average frame time.
		 */
		if (seq_delta != 1) {
			igt_debug("vblank seq delta = %u\n", seq_delta);
			err_frames++;
			continue;
		}

		total_frame_time_ns += frame_time_ns;
	}

	valid_frames = TARGET_RR_SAMP_COUNT - err_frames;

	igt_assert_f(valid_frames >= 90,
		     "Valid frames below threshold (90): valid_frames=%u, err_frames=%u\n",
		     valid_frames, err_frames);

	avg_frame_time_ns = (double)total_frame_time_ns / valid_frames;
	avg_refresh_rate = (double)NSECS_PER_SEC / avg_frame_time_ns;

	igt_assert_f(fabs(avg_refresh_rate - expected_rr) <= CMRR_RR_TOLERANCE_HZ,
		     "CMRR refresh rate mismatch: measured avg_rr = %.3f Hz, "
		     "expected_rr = %.3f Hz\n",
		      avg_refresh_rate, expected_rr);

	igt_info("Average RR (Hz): %.2f, Expected RR (Hz): %.2f, error frames = %u\n",
		 avg_refresh_rate, expected_rr, err_frames);
}

/**
 * Programs the requested CMRR target refresh rate for @mode, verifies that the measured
 * refresh rate matches the expected CMRR behaviour,then disables CMRR and verifies that
 * the refresh rate returns to the mode's nominal refresh rate. The function asserts that
 * all target refresh rate programming operations succeed.
 */
static void
run_cmrr(data_t *data, igt_crtc_t *crtc, igt_output_t *output,
	 const drmModeModeInfo *mode, uint32_t cmrr_mode)
{
	uint32_t numerator, denominator;
	bool ret;
	double rr_from_mode = igt_vrr_mode_line_refresh_hz(mode);

	switch (cmrr_mode) {
	case CMRR_VIDEO_MODE:
		numerator = mode->vrefresh * CMRR_NUMERATOR;
		denominator = CMRR_VIDEO_MODE_DENOMINATOR;
		break;
	case CMRR_DESKTOP_MODE:
		numerator = mode->vrefresh * CMRR_NUMERATOR;
		denominator = CMRR_DENOMINATOR;
		break;
	default:
		igt_assert_f(0, "Unsupported CMRR mode %u\n",
			     cmrr_mode);
	}

	igt_output_override_mode(output, mode);
	igt_info("Override mode:");
	kmstest_dump_mode((drmModeModeInfo *)mode);
	igt_display_commit2(&data->display, COMMIT_ATOMIC);

	ret = igt_vrr_target_rr_debugfs_write(data->drm_fd,
					      crtc->crtc_index,
					      numerator,
					      denominator);
	igt_assert_f(ret, "Failed to program CMRR target RR (%u/%u)\n",
		     numerator, denominator);

	flip_and_measure_target_rr(data, crtc, mode->vrefresh, cmrr_mode);

	ret = igt_vrr_target_rr_debugfs_write(data->drm_fd, crtc->crtc_index, 0, 0);

	igt_assert_f(ret, "Failed to disable CMRR target RR\n");

	flip_and_measure_target_rr(data, crtc, rr_from_mode, CMRR_DISABLE);
}

/* Validate CMRR behavior for supported video and desktop display modes. */
static
void test_cmrr(data_t *data, igt_crtc_t *crtc,
	       igt_output_t *output, uint32_t flags)
{
	drmModeModeInfo mode;
	bool found = false;
	drmModeConnectorPtr connector = output->config.connector;
	uint32_t j;

	igt_require_f(igt_vrr_target_refresh_rate_supported(data->drm_fd, crtc->crtc_index),
		      "CMRR not supported\n");
	prepare_test(data, output, crtc);
	set_vrr_on_crtc(data, crtc, true, false);

	if (flags & TEST_CMRR_VIDEO_MODE) {
		found = false;
		for (j = 0; j < igt_vrr_standard_video_timing_fps_count; j++) {
			if (!get_mode_with_video_timing(output,
							igt_vrr_standard_video_timing_fps[j],
							&mode))
				continue;

			found = true;
			run_cmrr(data, crtc, output, &mode, CMRR_VIDEO_MODE);
		}
		igt_require_f(found, "No video mode found.\n");
	}

	if (flags & TEST_CMRR_DESKTOP_MODE) {
		found = false;
		for (j = 0; j < connector->count_modes; j++) {
			mode = connector->modes[j];
			/*
			 * Mode-line based refresh-rate calculations may differ slightly from
			 * the theoretical value due to rounding. Use a small margin to avoid
			 * rejecting valid CMRR-capable modes.
			 */
			if (igt_vrr_mode_line_refresh_hz(&mode) - mode.vrefresh <= 0.04)
				continue;

			found = true;
			run_cmrr(data, crtc, output, &mode, CMRR_DESKTOP_MODE);
		}
		igt_require_f(found, "No desktop mode found.\n");
	}
}

/* Basic VRR flip functionality test - enable, measure, disable, measure */
static void
test_basic(data_t *data, igt_crtc_t *crtc, igt_output_t *output,
	   uint32_t flags)
{
	uint32_t result;
	vtest_ns_t vtest_ns;
	range_t range;
	uint64_t rate[] = {0};

	prepare_test(data, output, crtc);
	range = data->range;
	vtest_ns = data->vtest_ns;
	rate[0] = vtest_ns.rate_ns;

	igt_info("VRR Test execution on %s, PIPE_%s with VRR range: (%u-%u) Hz\n",
		 output->name, igt_crtc_name(crtc), range.min, range.max);
	igt_info("Override Mode: ");
	kmstest_dump_mode(&data->switch_modes[HIGH_RR_MODE]);

	set_vrr_on_crtc(data, crtc,
			!(flags & TEST_FASTSET), true);

	/*
	 * Do a short run with VRR, but don't check the result.
	 * This is to make sure we were actually in the middle of
	 * active flipping before doing the DPMS/suspend steps.
	 */
	flip_and_measure(data, output, rate, 1, 250000000ull);

	if (flags & TEST_DPMS) {
		kmstest_set_connector_dpms(output->display->drm_fd,
					   output->config.connector,
					   DRM_MODE_DPMS_OFF);
		kmstest_set_connector_dpms(output->display->drm_fd,
					   output->config.connector,
					   DRM_MODE_DPMS_ON);
	}

	if (flags & TEST_SUSPEND)
		igt_system_suspend_autoresume(SUSPEND_STATE_MEM,
					      SUSPEND_TEST_NONE);

	/*
	 * Check flipline mode by making sure that flips happen at flipline
	 * decision boundary.
	 *
	 * Example: if range is 40 - 60Hz and
	 * if refresh_rate > 60Hz:
	 *      Flip should happen at the flipline boundary & returned refresh rate
	 *      would be 60Hz.
	 * if refresh_rate is 50Hz:
	 *      Flip will happen right away so returned refresh rate is 50Hz.
	 * if refresh_rate < 40Hz:
	 *      h/w will terminate the vblank at Vmax which is obvious.
	 *      So, vblank termination should happen at Vmax, and flip done at
	 *      next Vmin.
	 */
	if (flags & TEST_FLIPLINE) {
		rate[0] = igt_kms_frame_time_from_vrefresh(range.max + 5);
		result = flip_and_measure(data, output, rate, 1, data->duration_ns);
		igt_assert_f(result > 75,
			     "Refresh rate (%u Hz) %"PRIu64"ns: Target VRR on threshold not reached, result was %u%%\n",
			     (range.max + 5), rate[0], result);
	}

	if (flags & ~(TEST_NEGATIVE | TEST_MAXMIN)) {
		rate[0] = vtest_ns.rate_ns;
		result = flip_and_measure(data, output, rate, 1, data->duration_ns);
		igt_assert_f(result > 75,
			     "Refresh rate (%u Hz) %"PRIu64"ns: Target VRR on threshold not reached, result was %u%%\n",
			     ((range.max + range.min) / 2), rate[0], result);
	}

	if (flags & TEST_FLIPLINE) {
		rate[0] = igt_kms_frame_time_from_vrefresh(range.min - 10);
		result = flip_and_measure(data, output, rate, 1, data->duration_ns);
		igt_assert_f(result < 50,
			     "Refresh rate (%u Hz) %"PRIu64"ns: Target VRR on threshold exceeded, result was %u%%\n",
			     (range.min - 10), rate[0], result);
	}

	if (flags & TEST_MAXMIN) {
		unsigned int range_min =
			/* For Intel h/w tweak the min rate, as h/w will terminate the vblank at Vmax. */
			is_intel_device(data->drm_fd) ? (range.min + 2) : range.min;
		uint64_t maxmin_rates[] = {
			vtest_ns.max,
			igt_kms_frame_time_from_vrefresh(range_min)
		};

		result = flip_and_measure(data, output, maxmin_rates, 2, data->duration_ns);
		igt_assert_f(result > 75,
			     "Refresh rates (%u/%u Hz) %"PRIu64"ns/%"PRIu64"ns: Target VRR on threshold not reached, result was %u%%\n",
			     range.max, range_min, maxmin_rates[0], maxmin_rates[1], result);
		return;
	}

	/*
	 * If we request VRR on a non-VRR panel, it is unlikely to reject the
	 * modeset. And the expected behavior is the same as disabling VRR on
	 * a VRR capable panel.
	 */
	set_vrr_on_crtc(data, crtc,
			!(flags & TEST_FASTSET),
			(flags & TEST_NEGATIVE) ? true : false);
	rate[0] = vtest_ns.rate_ns;
	result = flip_and_measure(data, output, rate, 1, data->duration_ns);
	igt_assert_f(result < 10,
		     "Refresh rate (%u Hz) %"PRIu64"ns: Target VRR %s threshold exceeded, result was %u%%\n",
		     ((range.max + range.min) / 2), rate[0], (flags & TEST_NEGATIVE)? "on" : "off", result);
}

static void
test_seamless_rr_basic(data_t *data, igt_crtc_t *crtc, igt_output_t *output,
		       uint32_t flags)
{
	uint32_t result;
	vtest_ns_t vtest_ns;
	uint64_t rate[] = {0};
	bool vrr = !!(flags & TEST_SEAMLESS_VRR);

	igt_info("Use HIGH_RR Mode as default (VRR: %s): ", vrr ? "ON" : "OFF");
	kmstest_dump_mode(&data->switch_modes[HIGH_RR_MODE]);

	prepare_test(data, output, crtc);
	vtest_ns = data->vtest_ns;

	if (vrr)
		set_vrr_on_crtc(data, crtc,
				false, true);
	else {
		/*
		 * Sink with DRRS and VRR can be in downclock mode.
		 * so switch to High clock mode as test preparation
		 */
		igt_output_override_mode(output, &data->switch_modes[HIGH_RR_MODE]);
		igt_assert(igt_display_try_commit_atomic(&data->display, DRM_MODE_PAGE_FLIP_EVENT, NULL) == 0);
	}

	rate[0] = vtest_ns.max;
	result = flip_and_measure(data, output, rate, 1, data->duration_ns);
	igt_assert_f(result > 75,
		     "Refresh rate (%u Hz) %"PRIu64"ns: Target VRR %s threshold not reached, result was %u%%\n",
		     data->range.max, rate[0], vrr ? "on" : "off", result);

	/* Switch to low rr mode without modeset. */
	igt_info("Switch to LOW_RR Mode (VRR: %s): ", vrr ? "ON" : "OFF");
	kmstest_dump_mode(&data->switch_modes[LOW_RR_MODE]);
	igt_output_override_mode(output, &data->switch_modes[LOW_RR_MODE]);
	igt_assert(igt_display_try_commit_atomic(&data->display, 0, NULL) == 0);

	rate[0] = vtest_ns.min;
	result = flip_and_measure(data, output, rate, 1, data->duration_ns);
	igt_assert_f(result > 75,
		     "Refresh rate (%u Hz) %"PRIu64"ns: Target VRR %s threshold not reached, result was %u%%\n",
		     data->range.min, rate[0], vrr ? "on" : "off", result);

	/* Switch back to high rr mode without modeset. */
	igt_info("Switch back to HIGH_RR Mode (VRR: %s): ", vrr ? "ON" : "OFF");
	kmstest_dump_mode(&data->switch_modes[HIGH_RR_MODE]);
	igt_output_override_mode(output, &data->switch_modes[HIGH_RR_MODE]);
	igt_assert(igt_display_try_commit_atomic(&data->display, 0, NULL) == 0);

	rate[0] = vtest_ns.rate_ns;
	result = flip_and_measure(data, output, rate, 1, data->duration_ns);
	igt_assert_f(vrr ? (result > 75) : (result < 10),
		     "Refresh rate (%u Hz) %"PRIu64"ns: Target VRR %s threshold %s, result was %u%%\n",
		     ((data->range.max + data->range.min) / 2), rate[0],
		     vrr ? "on" : "off", vrr ? "not reached" : "exceeded", result);
}

static void
test_seamless_virtual_rr_basic(data_t *data, igt_crtc_t *crtc,
			       igt_output_t *output, uint32_t flags)
{
	uint32_t result;
	int vrefresh;
	uint64_t rate[] = {0};
	int start, end, step;
	bool same_clock, done = false;
	drmModeModeInfo virtual_mode;

	igt_skip_on_f(!virtual_rr_supported(data, output, &same_clock),
		      "%s: Needs an eDP panel with a VRR range, starting from its highest mode.\n",
		      igt_output_name(output));

	/*
	 * Single mode or identical clocks: both sweeps are allowed.
	 * Different clocks: only the top-down sweep (high to low) is allowed.
	 */
	igt_skip_on_f(!same_clock && (flags & TEST_SEAMLESS_VIRTUAL_RR_BOTTOM_UP),
		      "%s: Panel modes use different pixel clocks, only top-down is allowed.\n",
		      igt_output_name(output));

	igt_info("Use HIGH_RR Mode as default\n");
	kmstest_dump_mode(&data->switch_modes[HIGH_RR_MODE]);

	prepare_test(data, output, crtc);
	rate[0] = igt_kms_frame_time_from_vrefresh(data->switch_modes[HIGH_RR_MODE].vrefresh);

	/*
	 * Sink with DRR and VRR can be in downclock mode so
	 * switch to highest refresh rate mode.
	 */
	igt_output_override_mode(output, &data->switch_modes[HIGH_RR_MODE]);
	igt_assert(igt_display_try_commit_atomic(&data->display,
						 DRM_MODE_PAGE_FLIP_EVENT |
						 DRM_MODE_ATOMIC_ALLOW_MODESET,
						 NULL) == 0);

	result = flip_and_measure(data, output, rate, 1, TEST_DURATION_NS);
	igt_assert_f(result > 75,
		     "Refresh rate (%u Hz) %"PRIu64"ns: Target threshold not reached, result was %u%%\n",
		     data->switch_modes[HIGH_RR_MODE].vrefresh, rate[0], result);

	/* Switch to Virtual RR */
	virtual_mode = *igt_output_get_mode(output);

	if (flags & TEST_SEAMLESS_VIRTUAL_RR_TOP_DOWN) {
		start = data->range.max;
		end = data->range.min;
		step = -VIRTUAL_RR_STEP_HZ;
	} else {
		start = data->range.min;
		end = data->range.max;
		step = VIRTUAL_RR_STEP_HZ;
	}

	for (vrefresh = start; !done; vrefresh += step) {
		/* Clamp the last step, so the end of the range is always tested. */
		if ((step > 0 && vrefresh >= end) ||
		    (step < 0 && vrefresh <= end)) {
			vrefresh = end;
			done = true;
		}

		if (!virtual_rr_vrr_range_mode(data, &virtual_mode, vrefresh))
			continue;

		igt_info("Requesting Virtual Mode with Refresh Rate (%d Hz): \n", vrefresh);
		kmstest_dump_mode(&virtual_mode);

		igt_output_override_mode(output, &virtual_mode);

		igt_assert(igt_display_try_commit_atomic(&data->display, DRM_MODE_ATOMIC_TEST_ONLY, NULL) == 0);
		igt_assert(igt_display_try_commit_atomic(&data->display, 0, NULL) == 0);

		rate[0] = igt_kms_frame_time_from_vrefresh(vrefresh);
		result = flip_and_measure(data, output, rate, 1, TEST_DURATION_NS);
		igt_assert_f(result > 75,
			     "Refresh rate (%d Hz) %"PRIu64"ns: Target threshold not reached, result was %u%%\n",
			     vrefresh, rate[0], result);
	}
}

/**
 * lobf_flip_video_timing_fps:
 * @data: test data
 * @output: output under test
 * @mode: mode currently committed on @output
 *
 * Flips at every standard video timing rate, from the highest to the lowest,
 * on the currently committed @mode. Rates above the panel refresh rate can't
 * be driven, so they are skipped.
 *
 * Returns: true as soon as LOBF gets enabled, false if no rate enables it.
 */
static bool
lobf_flip_video_timing_fps(data_t *data, igt_output_t *output,
			   const drmModeModeInfo *mode)
{
	uint64_t rate[] = {0};

	for (int i = igt_vrr_standard_video_timing_fps_count - 1; i >= 0; i--) {
		uint32_t fps = igt_vrr_standard_video_timing_fps[i];

		if (fps > (mode->vrefresh / 2))
			continue;

		igt_info("Testing LOBF with a %u hz flip rate on %u hz panel refresh rate: ",
			 fps, mode->vrefresh);

		rate[0] = igt_kms_frame_time_from_vrefresh(fps);
		flip_and_measure(data, output, rate, 1, NSECS_PER_SEC);

		if (igt_get_i915_edp_lobf_status(data->drm_fd, output->name)) {
			igt_info("LOBF enabled\n");
			return true;
		}
		igt_info("LOBF not enabled\n");
	}

	return false;
}

/* FIXME: test_lobf : Lobf can be enabled when
 * (Set Context Latency + Guardband) > (First SDP Position + Wake Time)
 * one the depends patches are merged please fix this function.
 */

static void
test_lobf(data_t *data, igt_crtc_t *crtc, igt_output_t *output,
	  uint32_t flags)
{
	uint64_t rate[] = {0};
	bool lobf_enabled = false;

	prepare_test(data, output, crtc);
	data->flag |= flags;

	if (flags & TEST_LINK_OFF) {
		if (!igt_has_lobf_debugfs(data->drm_fd, output))
			igt_skip("i915_edp_lobf_status not present for %s\n",
				 igt_output_name(output));

		if (!igt_is_aux_less_alpm_enabled(data->drm_fd, output->name))
			igt_skip("%s: Aux-less ALPM not enabled, LOBF not supported.\n",
				 igt_output_name(output));

		if (psr_sink_support(data->drm_fd, data->debugfs_fd, PSR_MODE_1, output) ||
		    psr_sink_support(data->drm_fd, data->debugfs_fd, PSR_MODE_2, output) ||
		    psr_sink_support(data->drm_fd, data->debugfs_fd, PR_MODE, output))
			psr_disable(data->drm_fd, data->debugfs_fd, output);
	}

	igt_info("LOBF test execution on %s, PIPE %s with VRR range: (%u-%u) Hz\n",
		 output->name, igt_crtc_name(crtc), data->range.min,
		 data->range.max);

	/* Settle on the high refresh rate mode and sweep the content rates. */
	igt_output_override_mode(output, &data->switch_modes[HIGH_RR_MODE]);
	igt_display_commit2(&data->display, COMMIT_ATOMIC);

	rate[0] = igt_kms_frame_time_from_vrefresh(data->switch_modes[HIGH_RR_MODE].vrefresh);
	flip_and_measure(data, output, rate, 1, TEST_DURATION_NS);

	lobf_enabled = lobf_flip_video_timing_fps(data, output,
						  &data->switch_modes[HIGH_RR_MODE]);

	/* No content rate enabled LOBF, retry the sweep on the low RR mode. */
	if (!lobf_enabled) {
		igt_info("LOBF test execution with lower refresh rate\n");
		igt_output_override_mode(output, &data->switch_modes[LOW_RR_MODE]);
		igt_display_commit2(&data->display, COMMIT_ATOMIC);

		rate[0] = igt_kms_frame_time_from_vrefresh(
				data->switch_modes[LOW_RR_MODE].vrefresh);
		flip_and_measure(data, output, rate, 1, TEST_DURATION_NS);

		lobf_enabled = lobf_flip_video_timing_fps(data, output,
							  &data->switch_modes[LOW_RR_MODE]);
	}

	igt_assert_f(lobf_enabled, "LOBF not enabled\n");
}

static void test_lobf_dc3co(data_t *data, igt_crtc_t *crtc,
			    igt_output_t *output, uint32_t flags)
{
	unsigned long dc3co_count_before, dc3co_count_after;

	dc3co_count_before = igt_read_dc_counter(data->debugfs_fd,
						 IGT_INTEL_CHECK_DC3CO);

	test_lobf(data, crtc, output, flags);

	usleep(LOBF_IDLE_DURATION_NS / 1000);

	dc3co_count_after = igt_read_dc_counter(data->debugfs_fd,
						IGT_INTEL_CHECK_DC3CO);

	igt_assert_f(dc3co_count_after > dc3co_count_before,
		     "DC3CO should be entered during link-off periods. "
		     "Before: %lu, After: %lu\n",
		     dc3co_count_before, dc3co_count_after);
}

static void test_cleanup(data_t *data, igt_crtc_t *crtc, igt_output_t *output)
{
	igt_crtc_set_prop_value(crtc,
				    IGT_CRTC_VRR_ENABLED, false);

	if (data->primary)
		igt_plane_set_fb(data->primary, NULL);

	igt_output_set_crtc(output, NULL);
	igt_output_override_mode(output, NULL);
	igt_display_commit2(&data->display, COMMIT_ATOMIC);

	igt_remove_fb(data->drm_fd, &data->fb[1]);
	igt_remove_fb(data->drm_fd, &data->fb[0]);
}

static bool output_constraint(data_t *data, igt_output_t *output, uint32_t flags)
{

	if ((flags & (TEST_SEAMLESS_VRR | TEST_SEAMLESS_DRRS)) &&
	    output->config.connector->connector_type != DRM_MODE_CONNECTOR_eDP) {
		igt_info("%s: Connected panel is not eDP.\n", igt_output_name(output));
		return false;
	}

	if ((flags & TEST_SEAMLESS_DRRS) &&
	    !intel_output_has_drrs(data->drm_fd, output)) {
		igt_info("%s: Won't support DRRS.\n", igt_output_name(output));
		return false;
	}

	/* Reset output */
	igt_display_reset(&data->display);

	/* Capture VRR range */
	data->range = get_vrr_range(data, output);

	/*
	 * Override mode with max vrefresh.
	 *   - vrr_min range should be less than the override mode vrefresh.
	 *   - Limit the vrr_max range with the override mode vrefresh.
	 */
	data->switch_modes[HIGH_RR_MODE] = output_mode_with_maxrate(output, data->range.max);
	if (data->switch_modes[HIGH_RR_MODE].vrefresh < data->range.min) {
		igt_info("%s: Can't find a valid mode with refresh rate (%d) greater than Vmin (%d).\n",
			 igt_output_name(output), data->switch_modes[HIGH_RR_MODE].vrefresh, data->range.min);
		return false;
	}

	data->range.max = data->switch_modes[HIGH_RR_MODE].vrefresh;
	igt_output_override_mode(output, &data->switch_modes[HIGH_RR_MODE]);

	/* Search for a low refresh rate mode. */
	if (!(flags & (TEST_SEAMLESS_VRR | TEST_SEAMLESS_DRRS | TEST_LINK_OFF)))
		return true;

	data->switch_modes[LOW_RR_MODE] = low_rr_mode_with_same_res(output, data->range.min);
	if (data->switch_modes[LOW_RR_MODE].vrefresh == data->switch_modes[HIGH_RR_MODE].vrefresh) {
		igt_info("%s: Not found a valid low refresh rate mode.\n", igt_output_name(output));
		return false;
	}

	data->range.min = data->switch_modes[LOW_RR_MODE].vrefresh;

	return true;
}

static bool config_constraint(data_t *data, igt_output_t *output, uint32_t flags)
{
	if (!has_vrr(output)) {
		igt_info("Driver doesn't support VRR.\n");
		return false;
	}

	if (flags & TEST_LINK_OFF)
		goto out;

	/* For Negative tests, panel should be non-vrr. */
	if ((flags & TEST_NEGATIVE) && vrr_capable(output)) {
		igt_info("%s: Can't run negative tests on VRR panel.\n", igt_output_name(output));
		return false;
	}

	if ((flags & ~TEST_NEGATIVE) && !vrr_capable(output)) {
		igt_info("%s: Can't run VRR tests on non-VRR panel.\n", igt_output_name(output));
		return false;
	}

	if ((flags & (TEST_SEAMLESS_VRR | TEST_SEAMLESS_DRRS)) &&
	    (intel_display_ver(data->drm_fd) >= 20)) {
		igt_info("DRRS is not supported on LNL and newer platforms\n");
		return false;
	}

out:
	if (!output_constraint(data, output, flags))
		return false;

	return true;
}

/* Runs tests on outputs that are VRR capable. */
static void
run_vrr_test(data_t *data, test_t test, uint32_t flags)
{
	igt_output_t *output;

	for_each_connected_output(&data->display, output) {
		igt_crtc_t *crtc;

		if (!config_constraint(data, output, flags))
			continue;

		for_each_crtc(&data->display, crtc) {
			igt_output_set_crtc(output,
					    crtc);

			if (!intel_pipe_output_combo_valid(&data->display)) {
				igt_output_set_crtc(output, NULL);
				continue;
			}

			igt_dynamic_f("pipe-%s-%s",
				      igt_crtc_name(crtc), output->name)
				test(data,
				     crtc,
				     output, flags);

			test_cleanup(data,
				     crtc,
				     output);

			break;
		}
	}
}

static int opt_handler(int opt, int opt_index, void *_data)
{
	data_t *data = _data;

	switch (opt) {
	case 'd':
		data->duration_ns = atoi(optarg) * NSECS_PER_SEC;
		break;
	case 'r':
		data->vtest_ns.rate_ns = igt_kms_frame_time_from_vrefresh(atoi(optarg));
		data->flag |= TEST_FORCE_RR;
		break;
	case 's':
		data->static_image = true;
		break;
	}
	return IGT_OPT_HANDLER_SUCCESS;
}

static const struct option long_opts[] = {
	{ .name = "duration", .has_arg = true, .val = 'd', },
	{ .name = "refresh-rate", .has_arg = true, .val = 'r', },
	{ .name = "static-image", .has_arg = false, .val = 's', },
	{}
};

static const char help_str[] =
	"  --duration <duration-seconds>\t\tHow long to run the test for\n"
	"  --refresh-rate <refresh-hz>\t\tThe refresh rate to flip at\n"
	"  --static-image\t\tFlip a static image for flicker profiling\n";

static data_t data;

int igt_main_args("drs:", long_opts, help_str, opt_handler, &data)
{
	igt_fixture() {
		data.drm_fd = drm_open_driver_master(DRIVER_ANY);
		data.debugfs_fd = igt_debugfs_dir(data.drm_fd);

		kmstest_set_vt_graphics_mode();

		igt_display_require(&data.display, data.drm_fd);
		igt_require(data.display.is_atomic);
		igt_display_require_output(&data.display);
	}

	igt_describe("Tests that VRR is enabled and that the difference between flip "
		     "timestamps converges to the requested rate");
	igt_subtest_with_dynamic("flip-basic")
		run_vrr_test(&data, test_basic, TEST_BASIC);

	igt_describe("Tests with DPMS that VRR is enabled and that the difference between flip "
		     "timestamps converges to the requested rate.");
	igt_subtest_with_dynamic("flip-dpms")
		run_vrr_test(&data, test_basic, TEST_DPMS);

	igt_describe("Tests that VRR is enabled and that the difference between flip "
		     "timestamps converges to the requested rate in a suspend test");
	igt_subtest_with_dynamic("flip-suspend")
		run_vrr_test(&data, test_basic, TEST_SUSPEND);

	igt_describe("Make sure that flips happen at flipline decision boundary.");
	igt_subtest_with_dynamic("flipline")
		run_vrr_test(&data, test_basic, TEST_FLIPLINE);

	igt_describe("Make sure that VRR should not be enabled on the Non-VRR panel.");
	igt_subtest_with_dynamic("negative-basic")
		run_vrr_test(&data, test_basic, TEST_NEGATIVE);

	igt_describe("Oscillates between highest and lowest refresh each frame for manual "
		     "flicker profiling");
	igt_subtest_with_dynamic("max-min")
		run_vrr_test(&data, test_basic, TEST_MAXMIN);

	igt_subtest_group() {
		igt_fixture()
			igt_require_intel(data.drm_fd);

		igt_describe("Test to switch RR seamlessly without modeset.");
		igt_subtest_with_dynamic("seamless-rr-switch-vrr")
			run_vrr_test(&data, test_seamless_rr_basic, TEST_SEAMLESS_VRR);

		igt_describe("Test to switch RR seamlessly without modeset.");
		igt_subtest_with_dynamic("seamless-rr-switch-drrs")
			run_vrr_test(&data, test_seamless_rr_basic, TEST_SEAMLESS_DRRS);

		igt_describe("Tests that VRR is enabled without modeset and that the difference "
			     "between flip timestamps converges to the requested rate");
		igt_subtest_with_dynamic("flip-basic-fastset")
			run_vrr_test(&data, test_basic, TEST_FASTSET);

		igt_describe("Switch to every virtual mode in the VRR range, from the highest to the lowest "
			     "refresh rate, without modeset.");
		igt_subtest_with_dynamic("seamless-rr-switch-virtual-top-down")
			run_vrr_test(&data, test_seamless_virtual_rr_basic,
				     TEST_SEAMLESS_VIRTUAL_RR_TOP_DOWN);

		igt_describe("Switch to every virtual mode in the VRR range, from the lowest to the highest "
			     "refresh rate, without modeset.");
		igt_subtest_with_dynamic("seamless-rr-switch-virtual-bottom-up")
			run_vrr_test(&data, test_seamless_virtual_rr_basic,
				     TEST_SEAMLESS_VIRTUAL_RR_BOTTOM_UP);

		igt_describe("Test to validate the link-off between active frames in "
			     "non-PSR operation.");
		igt_subtest_with_dynamic("lobf") {
			igt_require(intel_display_ver(intel_get_drm_devid(data.drm_fd)) >= 20);

			run_vrr_test(&data, test_lobf, TEST_LINK_OFF);
		}

		igt_describe("This test validates DC3CO entry during LOBF (Link-Off Between "
			     "Frames) periods while VRR is active and PSR is disabled.");

		igt_subtest_with_dynamic("lobf-dc3co") {
			igt_require(intel_display_ver(intel_get_drm_devid(data.drm_fd)) >= 35);

			igt_require_dc_counter(data.debugfs_fd, IGT_INTEL_CHECK_DC3CO);

			run_vrr_test(&data, test_lobf_dc3co, TEST_LINK_OFF);
		}
	}

	igt_subtest_group() {
		igt_fixture()
			igt_require_intel(data.drm_fd);

		igt_describe("Test to validate CMRR in desktop mode.");
		igt_subtest_with_dynamic("cmrr-desktop-mode") {
			run_vrr_test(&data, test_cmrr, TEST_CMRR_DESKTOP_MODE);
		}

		igt_describe("Test to validate CMRR in video mode.");
		igt_subtest_with_dynamic("cmrr-video-mode") {
			run_vrr_test(&data, test_cmrr, TEST_CMRR_VIDEO_MODE);
		}
	}
	igt_fixture() {
		close(data.debugfs_fd);
		igt_display_fini(&data.display);
		drm_close_driver(data.drm_fd);
	}
}
