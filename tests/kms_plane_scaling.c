/*
 * Copyright © 2013,2014 Intel Corporation
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice (including the next
 * paragraph) shall be included in all copies or substantial portions of the
 * Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
 * IN THE SOFTWARE.
 *
 */

/**
 * TEST: kms plane scaling
 * Category: Display
 * Description: Test display plane scaling
 * Driver requirement: i915, xe
 * Mega feature: General Display Features
 */

#include "igt.h"
#include "igt_vec.h"
#include <ctype.h>
#include <math.h>

/**
 * SUBTEST: plane-scaler-with-clipping-clamping-modifiers
 * Description: Tests scaling with clipping and clamping, modifiers.
 *
 * SUBTEST: plane-scaler-with-clipping-clamping-rotation
 * Description: Tests scaling with clipping and clamping, rotation.
 *
 * SUBTEST: plane-scaler-with-clipping-clamping-pixel-formats
 * Description: Tests scaling with clipping and clamping, pixel formats.
 */

/**
 * SUBTEST: invalid-num-scalers
 * Description: Negative test for number of scalers per pipe.
 *
 * SUBTEST: 2x-scaler-multi-pipe
 * Description: Tests scaling with multi-pipe.
 *
 * SUBTEST: invalid-parameters
 * Description: Test parameters which should not be accepted
 *
 * SUBTEST: intel-max-src-size
 * Description: Test for validating max source size.
 */

/**
 * SUBTEST: plane-downscale-max-crc-%s
 * Description: Probe the maximum horizontal and vertical plane downscaling
 *              factor for %arg[1] for each supported pixel format and verify
 *              the downscaled framebuffer renders correctly via crc.
 *
 * arg[1]:
 *
 * @linear:     linear
 * @x-tiled:    X-tiled
 * @y-tiled:    Y-tiled
 * @yf-tiled:   Yf-tiled
 * @4-tiled:    4-tiled
 */

/**
 * SUBTEST: plane-upscale-max-crc-%s
 * Description: Probe the maximum horizontal and vertical plane upscaling
 *              factor for %arg[1] for each supported pixel format and verify
 *              the upscaled framebuffer renders correctly via crc.
 *
 * arg[1]:
 *
 * @linear:     linear
 * @x-tiled:    X-tiled
 * @y-tiled:    Y-tiled
 * @yf-tiled:   Yf-tiled
 * @4-tiled:    4-tiled
 */

/**
 * SUBTEST: plane-%s-max-crc-rotation-180-%s
 * Description: Probe the maximum horizontal and vertical plane %arg[1]
 *              factor with the plane rotated by 180 degrees for %arg[2] for
 *              each supported pixel format and verify the result via crc.
 *
 * arg[1]:
 *
 * @downscale:  downscaling
 * @upscale:    upscaling
 *
 * arg[2]:
 *
 * @linear:     linear
 * @x-tiled:    X-tiled
 * @y-tiled:    Y-tiled
 * @yf-tiled:   Yf-tiled
 * @4-tiled:    4-tiled
 */

/**
 * SUBTEST: plane-%s-max-crc-rotation-%s-y-tiled
 * Description: Probe the maximum horizontal and vertical plane %arg[1]
 *              factor with the plane rotated by %arg[2] degrees for Y-tiled
 *              for each supported pixel format and verify the result via
 *              crc.
 *
 * arg[1]:
 *
 * @downscale:  downscaling
 * @upscale:    upscaling
 *
 * arg[2]:
 *
 * @90:         90
 * @270:        270
 */

IGT_TEST_DESCRIPTION("Test display plane scaling");

typedef struct {
	uint32_t devid;
	int drm_fd;
	igt_display_t display;
	struct igt_fb fb[4];
	bool extended;
} data_t;

struct invalid_paramtests {
	const char *testname;
	uint32_t planesize[2];
	uint32_t vrefresh;
	struct {
		enum igt_atomic_plane_properties prop;
		uint32_t value;
	} params[8];
};

static const struct invalid_paramtests intel_paramtests[] = {
	{
		.testname = "intel-max-src-size",
		.planesize = {3840, 2160},
		.vrefresh = 30,
	},
};

static int get_width(drmModeModeInfo *mode, double scaling_factor)
{
	if (scaling_factor == 0.0)
		return 20;
	else
		return mode->hdisplay * scaling_factor;
}

static int get_height(drmModeModeInfo *mode, double scaling_factor)
{
	if (scaling_factor == 0.0)
		return 20;
	else
		return mode->vdisplay * scaling_factor;
}

static void cleanup_fbs(data_t *data)
{
	for (int i = 0; i < ARRAY_SIZE(data->fb); i++)
		igt_remove_fb(data->drm_fd, &data->fb[i]);
}

static void cleanup_crtc(data_t *data)
{
	igt_display_reset(&data->display);

	cleanup_fbs(data);
}

static void skip_if_erange_or_einval(int ret)
{
	igt_skip_on_f(ret == -ERANGE || ret == -EINVAL,
		      "Unsupported scaling operation (ret = %s)\n",
		      ret == -EINVAL ? "-EINVAL" : "-ERANGE");
}

static uint32_t
check_scaling_pipe_plane_rot(data_t *d, igt_plane_t *plane,
			     uint32_t pixel_format,
			     uint64_t modifier,
			     double sf_plane,
			     bool is_clip_clamp,
			     bool is_upscale,
			     igt_output_t *output,
			     igt_rotation_t rot)
{
	igt_display_t *display = &d->display;
	drmModeModeInfo *mode;
	int commit_ret;
	int w, h;
	int width, height;

	for_each_connector_mode(output, mode) {
		igt_output_override_mode(output, mode);
		igt_debug("Trying mode %dx%d\n",
			  mode->hdisplay, mode->vdisplay);

		if (is_clip_clamp == true) {
			width = mode->hdisplay + 100;
			height = mode->vdisplay + 100;
		} else {
			width = get_width(mode, sf_plane);
			height = get_height(mode, sf_plane);
		}

		if (is_upscale) {
			w = width;
			h = height;
		} else {
			w = mode->hdisplay;
			h = mode->vdisplay;
		}

		/*
		 * guarantee even value width/height to avoid fractional
		 * uv component in chroma subsampling for yuv 4:2:0 formats
		 */
		w = ALIGN(w, 2);
		h = ALIGN(h, 2);

		igt_create_fb(display->drm_fd, w, h, pixel_format, modifier, &d->fb[0]);

		igt_plane_set_fb(plane, &d->fb[0]);
		igt_fb_set_position(&d->fb[0], plane, 0, 0);
		igt_fb_set_size(&d->fb[0], plane, w, h);
		igt_plane_set_position(plane, 0, 0);

		if (is_upscale)
			igt_plane_set_size(plane, mode->hdisplay, mode->vdisplay);
		else
			igt_plane_set_size(plane, width, height);

		if (rot != IGT_ROTATION_0)
			igt_plane_set_rotation(plane, rot);
		commit_ret = igt_display_try_commit2(display, COMMIT_ATOMIC);
		if (commit_ret == -ERANGE || commit_ret == -EINVAL)
			igt_debug("Unsupported scaling factor with fb size %dx%d with return value %s\n",
				  w, h, (commit_ret == -EINVAL) ? "-EINVAL" : "-ERANGE");
		igt_plane_set_fb(plane, NULL);
		igt_plane_set_position(plane, 0, 0);
		cleanup_fbs(d);
		if (commit_ret == 0)
			break;
	}
	return commit_ret;
}

static const igt_rotation_t rotations[] = {
	IGT_ROTATION_0,
	IGT_ROTATION_90,
	IGT_ROTATION_180,
	IGT_ROTATION_270,
};

static bool can_scale(data_t *d, unsigned format)
{
	if (!is_intel_device(d->drm_fd))
		return true;

	switch (format) {
	case DRM_FORMAT_XRGB16161616F:
	case DRM_FORMAT_XBGR16161616F:
	case DRM_FORMAT_ARGB16161616F:
	case DRM_FORMAT_ABGR16161616F:
		if (intel_display_ver(d->devid) >= 11)
			return true;
		/* fall through */
	case DRM_FORMAT_C8:
		return false;
	default:
		return true;
	}
}

static bool test_format(data_t *data,
			struct igt_vec *tested_formats,
			uint32_t format)
{
	if (!igt_fb_supported_format(format))
		return false;

	if (!is_intel_device(data->drm_fd) ||
	    data->extended)
		return true;

	format = igt_reduce_format(format);

	/* only test each format "class" once */
	if (igt_vec_index(tested_formats, &format) >= 0)
		return false;

	igt_vec_push(tested_formats, &format);

	return true;
}

static bool test_crtc_iteration(data_t *data, igt_crtc_t *crtc, int iteration)
{
	if (!is_intel_device(data->drm_fd) ||
	    data->extended)
		return true;

	if ((crtc->hardware_pipe > PIPE_B) && (iteration >= 2))
		return false;

	return true;
}

static const uint64_t modifiers[] = {
	DRM_FORMAT_MOD_LINEAR,
	I915_FORMAT_MOD_X_TILED,
	I915_FORMAT_MOD_Y_TILED,
	I915_FORMAT_MOD_Yf_TILED,
	I915_FORMAT_MOD_4_TILED
};

static const struct {
	uint64_t modifier;
	const char *name;
} scale_modifiers[] = {
	{ DRM_FORMAT_MOD_LINEAR,	"linear" },
	{ I915_FORMAT_MOD_X_TILED,	"x-tiled" },
	{ I915_FORMAT_MOD_Y_TILED,	"y-tiled" },
	{ I915_FORMAT_MOD_Yf_TILED,	"yf-tiled" },
	{ I915_FORMAT_MOD_4_TILED,	"4-tiled" },
};

static const struct {
	igt_rotation_t rot;
	const char *name;
} scale_rotations[] = {
	{ IGT_ROTATION_0,	"" },
	{ IGT_ROTATION_90,	"rotation-90-" },
	{ IGT_ROTATION_180,	"rotation-180-" },
	{ IGT_ROTATION_270,	"rotation-270-" },
};

static const char *format_name_lower(uint32_t format, char *buf, size_t len)
{
	const char *name = igt_format_str(format);
	size_t i;

	for (i = 0; i < len - 1 && name[i]; i++)
		buf[i] = tolower(name[i]);
	buf[i] = '\0';

	return buf;
}

static void yuv_src_alignment(data_t *d, uint32_t format, igt_rotation_t rot,
			      int *halign, int *valign)
{
	int disp_ver = is_intel_device(d->drm_fd) ?
		       intel_display_ver(d->devid) : 0;
	int hsub, vsub;

	*halign = 1;
	*valign = 1;

	if (!igt_format_is_yuv(format))
		return;

	igt_format_get_subsampling(format, &hsub, &vsub);

	/*
	 * these must match to intel_plane_check_src_coordinates() in
	 * i915/Xe driver
	 */
	if (disp_ver >= 20 && igt_format_is_yuv_semiplanar(format)) {
		/* The kernel applies this to display version 35 only. */
		if (disp_ver == 35)
			*valign = 2;
		return;
	}

	*halign = hsub;
	*valign = vsub;
}

static bool scale_format_wanted(data_t *d, igt_plane_t *plane,
				uint32_t format, uint64_t modifier,
				struct igt_vec *tested_formats)
{
	uint32_t reduced;

	if (!igt_fb_supported_format(format))
		return false;

	if (!igt_plane_has_format_mod(plane, format, modifier))
		return false;

	if (!can_scale(d, format))
		return false;

	/* Test each format "class" only once unless --extended was given. */
	if (!d->extended) {
		reduced = igt_reduce_format(format);

		if (igt_vec_index(tested_formats, &reduced) >= 0)
			return false;

		igt_vec_push(tested_formats, &reduced);
	}

	return true;
}

enum scale_dir {
	SCALE_DOWN = 0,
	SCALE_UP,
};

static const char *scale_dir_name(enum scale_dir dir)
{
	return dir == SCALE_DOWN ? "downscale" : "upscale";
}

static int scale_src_cap(data_t *d, enum scale_dir dir, bool src_width,
			 int dst_scaled, int align)
{
	drmModeRes *res;
	int cap;

	/* Room for the overlay's opposite-direction 2x downscale. */
	if (dir == SCALE_UP)
		return ALIGN(2 * dst_scaled, align);

	res = drmModeGetResources(d->drm_fd);
	igt_assert(res);
	cap = ALIGN_DOWN(src_width ? res->max_width : res->max_height, align);
	drmModeFreeResources(res);

	return cap;
}

struct scale_axis {
	const char *name;
	bool scale_width;
	struct igt_fb fb;
	int dst_w, dst_h, dst_scaled, limit;
	int align, cap;
	bool tested;
};

/* 90/270 rotation swaps which source axis lands on the scaled dst axis. */
static bool scale_src_width(const struct scale_axis *a, igt_rotation_t rot)
{
	return a->scale_width != igt_rotation_90_or_270(rot);
}

static void scale_src_size(const struct scale_axis *a, igt_rotation_t rot,
			   int len, int *w, int *h)
{
	int fixed = a->scale_width ? a->dst_h : a->dst_w;

	*w = scale_src_width(a, rot) ? len : fixed;
	*h = scale_src_width(a, rot) ? fixed : len;
}

static int
find_scale_src_limit(data_t *d, igt_plane_t *plane, struct igt_fb *fb,
		     enum scale_dir dir, const struct scale_axis *a,
		     igt_rotation_t rot, int align, int cap)
{
	igt_display_t *display = &d->display;
	int lo, hi, best, w, h;
	int ret;

	igt_assert(align >= 1);

	igt_plane_set_fb(plane, fb);
	igt_plane_set_rotation(plane, rot);
	igt_plane_set_position(plane, 0, 0);
	igt_plane_set_size(plane, a->dst_w, a->dst_h);

	/* Baseline: the unscaled 1:1 source must be accepted. */
	best = ALIGN(a->dst_scaled, align);
	scale_src_size(a, rot, best, &w, &h);
	igt_fb_set_position(fb, plane, 0, 0);
	igt_fb_set_size(fb, plane, w, h);
	ret = igt_display_try_commit_atomic(display,
					    DRM_MODE_ATOMIC_TEST_ONLY |
					    DRM_MODE_ATOMIC_ALLOW_MODESET,
					    NULL);
	if (ret) {
		igt_debug("Unscaled %dx%d source rejected (ret=%d)\n",
			  w, h, ret);
		igt_plane_set_fb(plane, NULL);
		return ret;
	}

	if (dir == SCALE_DOWN) {
		lo = best + align;
		hi = cap;
	} else {
		lo = align;
		hi = best - align;
	}

	while (lo <= hi) {
		int mid = lo + (hi - lo) / 2;

		mid = (dir == SCALE_DOWN) ? ALIGN_DOWN(mid, align) :
					    ALIGN(mid, align);

		scale_src_size(a, rot, mid, &w, &h);
		igt_fb_set_position(fb, plane, 0, 0);
		igt_fb_set_size(fb, plane, w, h);

		ret = igt_display_try_commit_atomic(display,
						    DRM_MODE_ATOMIC_TEST_ONLY |
						    DRM_MODE_ATOMIC_ALLOW_MODESET,
						    NULL);
		if (ret == 0) {
			best = mid;
			if (dir == SCALE_DOWN)
				lo = mid + align;
			else
				hi = mid - align;
		} else {
			if (dir == SCALE_DOWN)
				hi = mid - align;
			else
				lo = mid + align;
		}
	}

	igt_debug("%s %s limit for dst %dx%d rotation %s: %d\n",
		  a->name, scale_dir_name(dir), a->dst_w, a->dst_h,
		  igt_plane_rotation_name(rot), best);

	igt_plane_set_fb(plane, NULL);

	return best;
}

#define LUT_MASK 0xf800

static void set_legacy_lut(data_t *data, igt_crtc_t *crtc,
			   uint16_t mask)
{
	drmModeCrtc *drm_crtc;
	uint16_t *lut;
	int i, lut_size;

	drm_crtc = drmModeGetCrtc(data->drm_fd, crtc->crtc_id);
	lut_size = drm_crtc->gamma_size;
	drmModeFreeCrtc(drm_crtc);

	/* Skip if legacy LUT is not supported: */
	if (!lut_size)
		return;

	lut = malloc(sizeof(uint16_t) * lut_size);

	for (i = 0; i < lut_size; i++)
		lut[i] = (i * 0xffff / (lut_size - 1)) & mask;

	igt_assert_eq(drmModeCrtcSetGamma(data->drm_fd, crtc->crtc_id,
					  lut_size, lut, lut, lut), 0);

	free(lut);
}

static bool scale_has_headroom(enum scale_dir dir, int limit, int dst)
{
	if (limit < 0)
		return false;

	return dir == SCALE_DOWN ? limit > dst : limit < dst;
}

static void scale_plane_set(igt_plane_t *plane, struct scale_axis *a,
			    igt_rotation_t rot, int len, int x, int y)
{
	int w, h;

	scale_src_size(a, rot, len, &w, &h);
	igt_plane_set_fb(plane, &a->fb);
	igt_plane_set_rotation(plane, rot);
	igt_fb_set_position(&a->fb, plane, 0, 0);
	igt_fb_set_size(&a->fb, plane, w, h);
	igt_plane_set_position(plane, x, y);
	igt_plane_set_size(plane, a->dst_w, a->dst_h);
}

static bool scale_try_commit(igt_display_t *display)
{
	return igt_display_try_commit_atomic(display,
					     DRM_MODE_ATOMIC_TEST_ONLY |
					     DRM_MODE_ATOMIC_ALLOW_MODESET,
					     NULL) == 0;
}

static void scale_crc_check(const igt_crc_t *ref, const igt_crc_t *crc,
			    const char *axis, const char *step,
			    char *failures, size_t len)
{
	size_t used = strlen(failures);

	if (igt_check_crc_equal(ref, crc))
		return;

	igt_critical("CRC mismatch on %s %s\n", axis, step);
	snprintf(failures + used, len - used, "%s%s %s",
		 used ? ", " : "", axis, step);
}

static void
check_one_scale_max_crc(data_t *d, igt_crtc_t *crtc, igt_output_t *output,
			uint32_t format, uint64_t modifier, enum scale_dir dir,
			igt_rotation_t rot)
{
	igt_display_t *display = &d->display;
	const int band = 64;
	struct scale_axis axes[] = {
		{ .name = "horizontal", .scale_width = true },
		{ .name = "vertical", .scale_width = false },
	};
	igt_pipe_crc_t *pipe_crc;
	igt_crc_t ref_crc, both_ref_crc, crc;
	drmModeModeInfo mode;
	igt_plane_t *plane, *overlay = NULL;
	int halign, valign, dalign, num_scalers;
	char failures[256] = "";
	char limits[128] = "";
	bool any_tested = false;
	/* Pre-ver14 scalers round planar YUV differently from 1:1. */
	bool mask_lut = is_intel_device(d->drm_fd) &&
			intel_display_ver(d->devid) < 14;

	cleanup_crtc(d);
	/*
	 * commit below will significantly slow the test down but is required
	 * to make the test show all possible expected problems.
	 */
	igt_display_commit2(display, COMMIT_ATOMIC);

	igt_require_pipe_crc(d->drm_fd);

	igt_output_set_crtc(output, crtc);

	if (mask_lut)
		set_legacy_lut(d, crtc, LUT_MASK);

	/* Preferred mode; the largest advertised one may not be usable. */
	mode = output->config.default_mode;
	igt_output_override_mode(output, &mode);

	plane = igt_output_get_plane_type(output, DRM_PLANE_TYPE_PRIMARY);
	igt_require(plane);

	if (igt_crtc_count_plane_type(crtc, DRM_PLANE_TYPE_OVERLAY) > 0)
		overlay = igt_crtc_get_plane_type(crtc, DRM_PLANE_TYPE_OVERLAY);
	if (overlay && (!igt_plane_has_format_mod(overlay, format, modifier) ||
			!igt_plane_has_rotation(overlay, rot))) {
		igt_debug("Overlay plane skipped, no " IGT_FORMAT_FMT " "
			  IGT_MODIFIER_FMT " rotation %s support\n",
			  IGT_FORMAT_ARGS(format), IGT_MODIFIER_ARGS(modifier),
			  igt_plane_rotation_name(rot));
		overlay = NULL;
	}
	num_scalers = igt_crtc_num_scalers(crtc);

	yuv_src_alignment(d, format, rot, &halign, &valign);
	/* Each dst side is also a source side at 1:1, possibly rotated. */
	dalign = max(halign, valign);

	/* Search both axes first so the CRC phase only commits known limits. */
	for (int i = 0; i < ARRAY_SIZE(axes); i++) {
		struct scale_axis *a = &axes[i];
		bool src_width = scale_src_width(a, rot);
		int align = src_width ? halign : valign;
		int cap, w, h;
		size_t used;

		/* dst is a thin band spanning the whole scaled axis */
		a->dst_w = ALIGN(a->scale_width ? mode.hdisplay : band, dalign);
		a->dst_h = ALIGN(a->scale_width ? band : mode.vdisplay, dalign);
		a->dst_scaled = a->scale_width ? a->dst_w : a->dst_h;

		cap = scale_src_cap(d, dir, src_width, a->dst_scaled, align);
		a->align = align;
		a->cap = cap;

		/* Every probed and committed source is a crop of this fb. */
		scale_src_size(a, rot, cap, &w, &h);
		igt_create_color_fb(display->drm_fd, w, h, format, modifier,
				    0.0, 1.0, 0.0, &a->fb);

		a->limit = find_scale_src_limit(d, plane, &a->fb, dir, a, rot,
						align, cap);
		if (!scale_has_headroom(dir, a->limit, a->dst_scaled)) {
			igt_debug("No %s %s headroom (limit src %d, dst %d)\n",
				  a->name, scale_dir_name(dir),
				  a->limit, a->dst_scaled);
			igt_remove_fb(display->drm_fd, &a->fb);
			continue;
		}

		a->tested = true;
		any_tested = true;

		used = strlen(limits);
		snprintf(limits + used, sizeof(limits) - used,
			 "%s%s src %d -> dst %d (%.2fx)", used ? ", " : "",
			 a->name, a->limit, a->dst_scaled,
			 dir == SCALE_DOWN ?
			 (double)a->limit / a->dst_scaled :
			 (double)a->dst_scaled / a->limit);
	}

	if (!any_tested) {
		if (mask_lut)
			set_legacy_lut(d, crtc, 0xffff);
		igt_skip("No %s headroom on either axis for " IGT_FORMAT_FMT
			 " " IGT_MODIFIER_FMT "\n", scale_dir_name(dir),
			 IGT_FORMAT_ARGS(format), IGT_MODIFIER_ARGS(modifier));
	}

	igt_info("Max %s for " IGT_FORMAT_FMT " " IGT_MODIFIER_FMT
		 " rotation %s: %s\n", scale_dir_name(dir),
		 IGT_FORMAT_ARGS(format), IGT_MODIFIER_ARGS(modifier),
		 igt_plane_rotation_name(rot), limits);

	pipe_crc = igt_crtc_crc_new(crtc, IGT_PIPE_CRC_SOURCE_AUTO);

	for (int i = 0; i < ARRAY_SIZE(axes); i++) {
		struct scale_axis *a = &axes[i];
		/* The overlay band sits right next to the primary band. */
		int ox = a->scale_width ? 0 : a->dst_w;
		int oy = a->scale_width ? a->dst_h : 0;
		int ovl_limit, opp;

		if (!a->tested)
			continue;

		/* Reference: unscaled crop of exactly the destination size. */
		scale_plane_set(plane, a, rot, a->dst_scaled, 0, 0);
		igt_display_commit2(display, COMMIT_ATOMIC);
		igt_pipe_crc_collect_crc(pipe_crc, &ref_crc);

		/* Primary: limit sized crop scaled into the same rectangle. */
		scale_plane_set(plane, a, rot, a->limit, 0, 0);
		igt_display_commit2(display, COMMIT_ATOMIC);
		igt_pipe_crc_collect_crc(pipe_crc, &crc);
		scale_crc_check(&ref_crc, &crc, a->name, "primary",
				failures, sizeof(failures));

		if (!overlay)
			continue;

		/* Overlay alone in the primary's place, at primary's limit. */
		igt_plane_set_fb(plane, NULL);
		ovl_limit = a->limit;
		scale_plane_set(overlay, a, rot, ovl_limit, 0, 0);
		if (!scale_try_commit(display)) {
			ovl_limit = find_scale_src_limit(d, overlay, &a->fb,
							 dir, a, rot,
							 a->align, a->cap);
			igt_info("Overlay %s %s limit %d, primary %d\n",
				 a->name, scale_dir_name(dir), ovl_limit,
				 a->limit);
			if (!scale_has_headroom(dir, ovl_limit,
						a->dst_scaled))
				continue;
			scale_plane_set(overlay, a, rot, ovl_limit, 0, 0);
		}
		igt_display_commit2(display, COMMIT_ATOMIC);
		igt_pipe_crc_collect_crc(pipe_crc, &crc);
		scale_crc_check(&ref_crc, &crc, a->name, "overlay",
				failures, sizeof(failures));

		if (num_scalers < 2) {
			igt_plane_set_fb(overlay, NULL);
			continue;
		}

		/* Both planes scaled at once, each into its own band. */
		scale_plane_set(plane, a, rot, a->dst_scaled, 0, 0);
		scale_plane_set(overlay, a, rot, a->dst_scaled, ox, oy);
		if (!scale_try_commit(display)) {
			/* e.g. 64bpp on joiner b+c, which share one dbuf slice pair */
			igt_info("Primary and overlay %s don't fit together "
				 "unscaled, skipping two plane steps\n", a->name);
			igt_plane_set_fb(overlay, NULL);
			continue;
		}
		igt_display_commit2(display, COMMIT_ATOMIC);
		igt_pipe_crc_collect_crc(pipe_crc, &both_ref_crc);

		scale_plane_set(plane, a, rot, a->limit, 0, 0);
		scale_plane_set(overlay, a, rot, ovl_limit, ox, oy);
		if (scale_try_commit(display)) {
			igt_display_commit2(display, COMMIT_ATOMIC);
			igt_pipe_crc_collect_crc(pipe_crc, &crc);
			scale_crc_check(&both_ref_crc, &crc, a->name,
					"primary+overlay", failures,
					sizeof(failures));
		} else {
			igt_info("Primary and overlay %s %s at their limits "
				 "rejected together\n",
				 a->name, scale_dir_name(dir));
		}

		/* Overlay scaled 2x the other way, primary at its limit. */
		opp = ALIGN(dir == SCALE_DOWN ? a->dst_scaled / 2 :
						a->dst_scaled * 2, a->align);
		scale_plane_set(plane, a, rot, a->limit, 0, 0);
		scale_plane_set(overlay, a, rot, opp, ox, oy);
		if (scale_try_commit(display)) {
			igt_display_commit2(display, COMMIT_ATOMIC);
			igt_pipe_crc_collect_crc(pipe_crc, &crc);
			scale_crc_check(&both_ref_crc, &crc, a->name,
					"primary+overlay opposite", failures,
					sizeof(failures));
		} else {
			igt_info("Primary %s %s at its limit with overlay "
				 "2x %s rejected\n", a->name,
				 scale_dir_name(dir),
				 scale_dir_name(dir == SCALE_DOWN ?
						SCALE_UP : SCALE_DOWN));
		}

		igt_plane_set_fb(overlay, NULL);
	}

	igt_plane_set_fb(plane, NULL);
	if (overlay)
		igt_plane_set_fb(overlay, NULL);
	igt_display_commit2(display, COMMIT_ATOMIC);

	igt_reset_fifo_underrun_reporting(display->drm_fd);

	igt_pipe_crc_free(pipe_crc);
	for (int i = 0; i < ARRAY_SIZE(axes); i++)
		igt_remove_fb(display->drm_fd, &axes[i].fb);

	if (mask_lut)
		set_legacy_lut(d, crtc, 0xffff);

	igt_assert_f(!failures[0] || igt_skip_crc_compare,
		     "%s CRC mismatch on: %s\n", scale_dir_name(dir), failures);
}

static void
test_scale_max_crc(data_t *d, igt_crtc_t *crtc, igt_output_t *output,
		   uint64_t modifier, enum scale_dir dir, igt_rotation_t rot)
{
	igt_plane_t *plane;
	struct igt_vec tested_formats;
	uint32_t format;

	plane = igt_crtc_get_plane_type(crtc, DRM_PLANE_TYPE_PRIMARY);
	if (!igt_plane_has_rotation(plane, rot)) {
		igt_info("Pipe %s primary plane has no rotation %s, skipping\n",
			 igt_crtc_name(crtc), igt_plane_rotation_name(rot));
		return;
	}

	igt_vec_init(&tested_formats, sizeof(uint32_t));

	for_each_plane_format(plane, format) {
		char fname[32];

		if (!scale_format_wanted(d, plane, format, modifier,
					 &tested_formats))
			continue;

		format_name_lower(format, fname, sizeof(fname));

		/* Per-format dynamics keep dmesg within the log budget. */
		igt_dynamic_f("pipe-%s-%s-%s", igt_crtc_name(crtc),
			      igt_output_name(output), fname)
			check_one_scale_max_crc(d, crtc, output, format,
						modifier, dir, rot);
	}

	igt_vec_fini(&tested_formats);
}

static uint32_t
test_scaler_with_modifier_crtc(data_t *d,
			       double sf_plane,
			       bool is_clip_clamp,
			       bool is_upscale, igt_crtc_t *crtc,
			       igt_output_t *output)
{
	unsigned format = DRM_FORMAT_XRGB8888;
	igt_plane_t *plane;
	uint32_t ret;

	cleanup_crtc(d);

	igt_output_set_crtc(output, crtc);

	for_each_plane_on_crtc(crtc, plane) {
		if (plane->type == DRM_PLANE_TYPE_CURSOR)
			continue;

		for (int i = 0; i < ARRAY_SIZE(modifiers); i++) {
			uint64_t modifier = modifiers[i];

			if (igt_plane_has_format_mod(plane, format, modifier))
				ret = check_scaling_pipe_plane_rot(d, plane,
								   format, modifier,
								   sf_plane,
								   is_clip_clamp,
								   is_upscale,
								   output,
								   IGT_ROTATION_0);
			if (ret != 0)
				return ret;
		}
	}
	return ret;
}

static uint32_t
test_scaler_with_rotation_crtc(data_t *d,
			       double sf_plane,
			       bool is_clip_clamp,
			       bool is_upscale, igt_crtc_t *crtc,
			       igt_output_t *output)
{
	unsigned format = DRM_FORMAT_XRGB8888;
	uint64_t modifier = DRM_FORMAT_MOD_LINEAR;
	igt_plane_t *plane;
	uint32_t ret;

	cleanup_crtc(d);

	igt_output_set_crtc(output, crtc);

	for_each_plane_on_crtc(crtc, plane) {
		if (plane->type == DRM_PLANE_TYPE_CURSOR)
			continue;

		for (int i = 0; i < ARRAY_SIZE(rotations); i++) {
			igt_rotation_t rot = rotations[i];

			if (igt_plane_has_rotation(plane, rot))
				ret = check_scaling_pipe_plane_rot(d, plane,
								   format, modifier,
								   sf_plane,
								   is_clip_clamp,
								   is_upscale,
								   output,
								   rot);
			if (ret != 0)
				return ret;
		}
	}
	return ret;
}

static uint32_t
test_scaler_with_pixel_format_crtc(data_t *d, double sf_plane,
				   bool is_clip_clamp,
				   bool is_upscale, igt_crtc_t *crtc,
				   igt_output_t *output)
{
	uint64_t modifier = DRM_FORMAT_MOD_LINEAR;
	igt_plane_t *plane;
	uint32_t ret;

	cleanup_crtc(d);

	igt_output_set_crtc(output, crtc);

	for_each_plane_on_crtc(crtc, plane) {
		struct igt_vec tested_formats;
		int iteration = 0;
		uint32_t format;

		if (plane->type == DRM_PLANE_TYPE_CURSOR)
			continue;

		igt_vec_init(&tested_formats, sizeof(uint32_t));

		for_each_plane_format(plane, format) {
			if (!test_crtc_iteration(d, crtc, iteration++))
				continue;

			if (test_format(d, &tested_formats, format) &&
			    igt_plane_has_format_mod(plane, format, modifier) &&
			    can_scale(d, format))
				ret = check_scaling_pipe_plane_rot(d, plane,
								   format, modifier,
								   sf_plane,
								   is_clip_clamp,
								   is_upscale,
								   output,
								   IGT_ROTATION_0);
			if (ret != 0) {
				igt_vec_fini(&tested_formats);
				return ret;
			}
		}
		igt_vec_fini(&tested_formats);
	}
	return ret;
}

static igt_crtc_t *
find_connected_pipe(igt_display_t *display, bool second, igt_output_t **output)
{
	igt_crtc_t *crtc;
	bool first_output = false;
	bool found = false;

	igt_display_reset(display);

	for_each_crtc(display, crtc) {
		for_each_valid_output_on_crtc(display,
					      crtc,
					      *output) {
			if (igt_output_get_driving_crtc(*output) != NULL)
				continue;

			igt_output_set_crtc(*output, crtc);
			if (intel_pipe_output_combo_valid(display)) {
				found = true;

				if (second) {
					first_output = true;
					second = false;
					found = false;
				}
				break;
			}
			igt_output_set_crtc(*output, NULL);
		}
		if (found)
			break;
	}

	igt_display_reset(display);

	if (first_output)
		igt_require_f(found, "No second valid output found\n");
	else
		igt_require_f(found, "No valid outputs found\n");

	return crtc;
}

static void
test_invalid_num_scalers(data_t *d, igt_crtc_t *crtc, igt_output_t *output)
{
	igt_display_t *display = &d->display;
	int width, height;
	igt_plane_t *plane[3];
	drmModeModeInfo *mode;
	int ret;

	cleanup_crtc(d);

	igt_output_set_crtc(output, crtc);

	width = height = 20;
	mode = igt_output_get_mode(output);

	plane[0] = igt_crtc_get_plane_type_index(crtc, DRM_PLANE_TYPE_OVERLAY,
						 0);
	igt_require(plane[0]);
	plane[1] = igt_crtc_get_plane_type_index(crtc, DRM_PLANE_TYPE_OVERLAY,
						 1);
	igt_require(plane[1]);
	plane[2] = igt_crtc_get_plane_type_index(crtc, DRM_PLANE_TYPE_OVERLAY,
						 2);
	igt_require(plane[2]);

	igt_create_fb(display->drm_fd,
		      width, height,
		      DRM_FORMAT_XRGB8888,
		      DRM_FORMAT_MOD_LINEAR,
		      &d->fb[0]);
	igt_create_fb(display->drm_fd,
		      width, height,
		      DRM_FORMAT_XRGB8888,
		      DRM_FORMAT_MOD_LINEAR,
		      &d->fb[1]);
	igt_create_fb(display->drm_fd,
		      width, height,
		      DRM_FORMAT_XRGB8888,
		      DRM_FORMAT_MOD_LINEAR,
		      &d->fb[2]);

	igt_plane_set_fb(plane[0], &d->fb[0]);
	igt_plane_set_fb(plane[1], &d->fb[1]);
	igt_plane_set_fb(plane[2], &d->fb[2]);

	igt_plane_set_size(plane[0], mode->hdisplay, mode->vdisplay);
	igt_plane_set_size(plane[1], mode->hdisplay, mode->vdisplay);
	igt_plane_set_size(plane[2], mode->hdisplay, mode->vdisplay);

	/*
	 * This commit is expected to fail for intel devices. intel devices support
	 * max 2 scalers/pipe. In dmesg we can find: Too many scaling requests 3 > 2.
	 * For devices (non-intel, or possible future intel) that are able to perform
	 * this amount of scaling; handle that case aswell.
	 */
	ret = igt_display_try_commit_atomic(display, DRM_MODE_ATOMIC_ALLOW_MODESET, NULL);
	igt_skip_on_f(ret == 0, "Cannot test handling of too many scaling ops, the device supports a large amount.\n");
	igt_assert(ret == -EINVAL || ret == -ERANGE);

	/* cleanup */
	igt_plane_set_fb(plane[0], NULL);
	igt_plane_set_fb(plane[1], NULL);
	igt_plane_set_fb(plane[2], NULL);
	cleanup_fbs(d);
}

static void test_scaler_with_multi_pipe_plane(data_t *d)
{
	igt_display_t *display = &d->display;
	igt_crtc_t *crtc1;
	igt_crtc_t *crtc2;
	igt_output_t *output1, *output2;
	drmModeModeInfo *mode1, *mode2;
	igt_plane_t *plane[4];
	int ret1, ret2;

	cleanup_fbs(d);

	crtc1 = find_connected_pipe(display, false, &output1);
	crtc2 = find_connected_pipe(display, true, &output2);
	igt_skip_on(!output1 || !output2);

	igt_info("Using (pipe %s + %s) and (pipe %s + %s) to run the subtest.\n",
		 igt_crtc_name(crtc1), igt_output_name(output1),
		 igt_crtc_name(crtc2), igt_output_name(output2));

	igt_output_set_crtc(output1,
			    crtc1);
	igt_output_set_crtc(output2,
			    crtc2);

	igt_require(igt_crtc_num_scalers(crtc1) >= 2);
	igt_require(igt_crtc_num_scalers(crtc2) >= 2);

	plane[0] = igt_output_get_plane(output1, 0);
	igt_require(plane[0]);
	plane[1] = igt_output_get_plane(output1, 0);
	igt_require(plane[1]);
	plane[2] = igt_output_get_plane(output2, 1);
	igt_require(plane[2]);
	plane[3] = igt_output_get_plane(output2, 1);
	igt_require(plane[3]);

	igt_create_fb(d->drm_fd, 600, 600, DRM_FORMAT_XRGB8888,
		      DRM_FORMAT_MOD_LINEAR, &d->fb[0]);
	igt_create_fb(d->drm_fd, 500, 500, DRM_FORMAT_XRGB8888,
		      DRM_FORMAT_MOD_LINEAR, &d->fb[1]);
	igt_create_fb(d->drm_fd, 700, 700, DRM_FORMAT_XRGB8888,
		      DRM_FORMAT_MOD_LINEAR, &d->fb[2]);
	igt_create_fb(d->drm_fd, 400, 400, DRM_FORMAT_XRGB8888,
		      DRM_FORMAT_MOD_LINEAR, &d->fb[3]);

	igt_plane_set_fb(plane[0], &d->fb[0]);
	igt_plane_set_fb(plane[1], &d->fb[1]);
	igt_plane_set_fb(plane[2], &d->fb[2]);
	igt_plane_set_fb(plane[3], &d->fb[3]);

	if (igt_display_try_commit_atomic(display,
				DRM_MODE_ATOMIC_TEST_ONLY |
				DRM_MODE_ATOMIC_ALLOW_MODESET,
				NULL) != 0) {
		bool found = igt_override_all_active_output_modes_to_fit_bw(display);
		igt_require_f(found, "No valid mode combo found.\n");
	}

	igt_display_commit2(display, COMMIT_ATOMIC);

	mode1 = igt_output_get_mode(output1);
	mode2 = igt_output_get_mode(output2);

	/* upscaling primary */
	igt_plane_set_size(plane[0], mode1->hdisplay, mode1->vdisplay);
	igt_plane_set_size(plane[2], mode2->hdisplay, mode2->vdisplay);
	ret1 = igt_display_try_commit2(display, COMMIT_ATOMIC);

	/* upscaling sprites */
	igt_plane_set_size(plane[1], mode1->hdisplay, mode1->vdisplay);
	igt_plane_set_size(plane[3], mode2->hdisplay, mode2->vdisplay);
	ret2 = igt_display_try_commit2(display, COMMIT_ATOMIC);

	igt_plane_set_fb(plane[0], NULL);
	igt_plane_set_fb(plane[1], NULL);
	igt_plane_set_fb(plane[2], NULL);
	igt_plane_set_fb(plane[3], NULL);
	cleanup_fbs(d);

	igt_skip_on_f(ret1 == -ERANGE || ret1 == -EINVAL ||
		      ret2 == -ERANGE || ret2 == -EINVAL,
		      "Scaling op is not supported by driver\n");
	igt_assert_eq(ret1 && ret2, 0);
}

static void invalid_parameter_tests(data_t *d)
{
	igt_display_t *display = &d->display;
	igt_crtc_t *crtc;
	igt_output_t *output;
	igt_fb_t fb;
	igt_plane_t *plane;
	int rval;

	static const struct invalid_paramtests paramtests[] = {
		{
			.testname = "less-than-1-height-src",
			.planesize = {256, 8},
			.params = {{IGT_PLANE_SRC_H, IGT_FIXED(0, 30) }, {~0}}
		},
		{
			.testname = "less-than-1-width-src",
			.planesize = {8, 256},
			.params = {{IGT_PLANE_SRC_W, IGT_FIXED(0, 30) }, {~0}}
		},
	};

	igt_fixture() {
		crtc = igt_first_crtc_with_single_output(display, &output);

		igt_output_set_crtc(output, crtc);
		plane = igt_output_get_plane_type(output, DRM_PLANE_TYPE_PRIMARY);

		igt_require(igt_crtc_num_scalers(crtc) >= 1);

		igt_create_fb(d->drm_fd, 256, 256,
			      DRM_FORMAT_XRGB8888,
			      DRM_FORMAT_MOD_LINEAR,
			      &fb);
	}

	igt_describe("test parameters which should not be accepted");
	igt_subtest_with_dynamic("invalid-parameters") {
		for (uint32_t i = 0; i < ARRAY_SIZE(paramtests); i++) {
			igt_dynamic(paramtests[i].testname) {
				igt_plane_set_position(plane, 0, 0);
				igt_plane_set_fb(plane, &fb);
				igt_plane_set_size(plane,
						   paramtests[i].planesize[0],
						   paramtests[i].planesize[1]);

				for (uint32_t j = 0; paramtests[i].params[j].prop != ~0; j++)
					igt_plane_set_prop_value(plane,
								 paramtests[i].params[j].prop,
								 paramtests[i].params[j].value);

				rval = igt_display_try_commit2(&d->display, COMMIT_ATOMIC);

				igt_assert(rval == -EINVAL || rval == -ERANGE);
			}
		}
	}

	igt_fixture() {
		igt_remove_fb(d->drm_fd, &fb);
		igt_output_set_crtc(output, NULL);
	}
}

static drmModeModeInfo *find_mode(data_t *data, igt_output_t *output, const struct invalid_paramtests *test)
{
	drmModeModeInfo *found = NULL, *mode;

	for_each_connector_mode(output, mode) {
		if (mode->hdisplay == test->planesize[0] &&
		    mode->vdisplay == test->planesize[1] &&
		    mode->vrefresh >= test->vrefresh) {
			if (found && found->vrefresh < mode->vrefresh)
				continue;

			found = mode;
		}
	}

	return found;
}

/*
 *	Max source/destination width/height for intel driver.
 *	These numbers are coming from
 *	drivers/gpu/drm/i915/display/skl_scaler.c in kernel sources.
 *
 *	DISPLAY_VER < 11
 *		max_src_w = 4096
 *		max_src_h = 4096
 *		max_dst_w = 4096
 *		max_dst_h = 4096
 *
 *	DISPLAY_VER = 11
 *		max_src_w = 5120
 *		max_src_h = 4096
 *		max_dst_w = 5120
 *		max_dst_h = 4096
 *
 *	DISPLAY_VER = 12-13
 *		max_src_w = 5120
 *		max_src_h = 8192
 *		max_dst_w = 8192
 *		max_dst_h = 8192
 *
 *	DISPLAY_VER = 14
 *		max_src_w = 4096
 *		max_src_h = 8192
 *		max_dst_w = 8192
 *		max_dst_h = 8192
 */
static void intel_max_source_size_test(data_t *d, igt_crtc_t *crtc,
				       igt_output_t *output,
				       const struct invalid_paramtests *param)
{
	igt_fb_t fb;
	igt_plane_t *plane;
	int rval;
	drmModeModeInfo *mode = NULL;

	cleanup_crtc(d);

	igt_output_set_crtc(output, crtc);

	/*
	 * Need to get the mode again, because it may have changed
	 * after setting the pipe.
	 */
	mode = find_mode(d, output, param);
	igt_assert(mode);
	if (!mode)
		return;

	igt_output_override_mode(output, mode);
	plane = igt_output_get_plane_type(output, DRM_PLANE_TYPE_PRIMARY);

	igt_create_fb(d->drm_fd, 5120, 4320,
		      DRM_FORMAT_XRGB8888,
		      DRM_FORMAT_MOD_LINEAR,
		      &fb);

	igt_plane_set_position(plane, 0, 0);
	igt_plane_set_fb(plane, &fb);
	igt_plane_set_size(plane, param->planesize[0], param->planesize[1]);

	rval = igt_display_try_commit2(&d->display, COMMIT_ATOMIC);

	if (intel_display_ver(d->devid) < 11 || intel_display_ver(d->devid) >= 14)
		igt_assert_eq(rval, -EINVAL);
	else
		igt_assert_eq(rval, 0);

	igt_plane_set_fb(plane, NULL);
	cleanup_fbs(d);
}

static bool
crtc_output_combo_valid(igt_display_t *display, igt_crtc_t *crtc,
			igt_output_t *output)
{
	bool ret = true;

	igt_display_reset(display);

	igt_output_set_crtc(output, crtc);
	if (!intel_pipe_output_combo_valid(display))
		ret = false;
	igt_output_set_crtc(output, NULL);

	return ret;
}

static igt_output_t *
scale_output_for_crtc(data_t *d, igt_crtc_t *crtc)
{
	igt_display_t *display = &d->display;
	igt_output_t *output, *best = NULL;
	uint64_t best_area = 0;

	if (igt_crtc_num_scalers(crtc) < 1)
		return NULL;

	for_each_valid_output_on_crtc(display, crtc, output) {
		drmModeModeInfo *mode = &output->config.default_mode;
		uint64_t area = (uint64_t)mode->hdisplay * mode->vdisplay;

		if (area <= best_area ||
		    !crtc_output_combo_valid(display, crtc, output))
			continue;

		best_area = area;
		best = output;
	}

	return best;
}

static void
test_scale_max_crc_pipes(data_t *d, uint64_t modifier, enum scale_dir dir,
			 igt_rotation_t rot)
{
	igt_crtc_t *crtc;

	for_each_crtc(&d->display, crtc) {
		igt_output_t *output = scale_output_for_crtc(d, crtc);

		if (output)
			test_scale_max_crc(d, crtc, output, modifier, dir,
					   rot);
	}
}

static void scale_max_crc_subtests(data_t *d, int r)
{
	igt_rotation_t rot = scale_rotations[r].rot;

	for (int m = 0; m < ARRAY_SIZE(scale_modifiers); m++) {
		uint64_t modifier = scale_modifiers[m].modifier;

		/* Of these modifiers only Y tiling does 90/270 in practice. */
		if (igt_rotation_90_or_270(rot) &&
		    modifier != I915_FORMAT_MOD_Y_TILED)
			continue;

		igt_describe_f("Probe the maximum horizontal and vertical "
			       "plane downscaling factor at rotation %s for "
			       "each supported pixel format and verify the "
			       "downscaled output matches an unscaled "
			       "reference using CRCs.",
			       igt_plane_rotation_name(rot));
		igt_subtest_with_dynamic_f("plane-downscale-max-crc-%s%s",
					   scale_rotations[r].name,
					   scale_modifiers[m].name)
			test_scale_max_crc_pipes(d, modifier, SCALE_DOWN, rot);

		igt_describe_f("Probe the maximum horizontal and vertical "
			       "plane upscaling factor at rotation %s for "
			       "each supported pixel format and verify the "
			       "upscaled output matches an unscaled reference "
			       "using CRCs.", igt_plane_rotation_name(rot));
		igt_subtest_with_dynamic_f("plane-upscale-max-crc-%s%s",
					   scale_rotations[r].name,
					   scale_modifiers[m].name)
			test_scale_max_crc_pipes(d, modifier, SCALE_UP, rot);
	}
}

static int opt_handler(int opt, int opt_index, void *_data)
{
	data_t *data = _data;

	switch (opt) {
	case 'e':
		data->extended = true;
		break;
	}

	return IGT_OPT_HANDLER_SUCCESS;
}

static const struct option long_opts[] = {
	{ .name = "extended", .has_arg = false, .val = 'e', },
	{}
};

static const char help_str[] =
	"  --extended\t\tRun the extended tests\n";

static data_t data;

int igt_main_args("", long_opts, help_str, opt_handler, &data)
{
	igt_crtc_t *crtc;
	uint32_t ret = -EINVAL;

	igt_fixture() {
		data.drm_fd = drm_open_driver_master(DRIVER_ANY);
		igt_display_require(&data.display, data.drm_fd);
		data.devid = is_intel_device(data.drm_fd) ?
			intel_get_drm_devid(data.drm_fd) : 0;
		igt_require(data.display.is_atomic);
	}

	igt_subtest_group() {
		igt_output_t *output;

		igt_describe("Tests scaling with clipping and clamping, pixel formats.");
		igt_subtest_with_dynamic("plane-scaler-with-clipping-clamping-pixel-formats") {
			for_each_crtc(&data.display, crtc) {
				igt_dynamic_f("pipe-%s", igt_crtc_name(crtc)) {
					for_each_valid_output_on_crtc(&data.display,
								      crtc,
								      output) {
						igt_info("Trying on %s\n", igt_output_name(output));
						if (!crtc_output_combo_valid(&data.display, crtc, output))
							continue;
						if (igt_crtc_num_scalers(crtc) < 1)
							continue;

						ret = test_scaler_with_pixel_format_crtc(&data, 0.0, true,
											 false,
											 crtc,
											 output);
						if (ret == 0)
							break;
						igt_info("Required scaling operation not supported on %s trying on next output\n",
							 igt_output_name(output));
					}
					skip_if_erange_or_einval(ret);
				}
			}
		}


		igt_describe("Tests scaling with clipping and clamping, rotation.");
		igt_subtest_with_dynamic("plane-scaler-with-clipping-clamping-rotation") {
			for_each_crtc(&data.display, crtc) {
				igt_dynamic_f("pipe-%s", igt_crtc_name(crtc)) {
					for_each_valid_output_on_crtc(&data.display,
								      crtc,
								      output) {
						igt_info("Trying on %s\n", igt_output_name(output));
						if (!crtc_output_combo_valid(&data.display, crtc, output))
							continue;
						if (igt_crtc_num_scalers(crtc) < 1)
							continue;

						ret = test_scaler_with_rotation_crtc(&data, 0.0, true,
										     false,
										     crtc,
										     output);
						if (ret == 0)
							break;
						igt_info("Required scaling operation not supported on %s trying on next output\n",
							 igt_output_name(output));
					}
					skip_if_erange_or_einval(ret);
				}
			}
		}

		igt_describe("Tests scaling with clipping and clamping, modifiers.");
		igt_subtest_with_dynamic("plane-scaler-with-clipping-clamping-modifiers") {
			for_each_crtc(&data.display, crtc) {
				igt_dynamic_f("pipe-%s", igt_crtc_name(crtc)) {
					for_each_valid_output_on_crtc(&data.display,
								      crtc,
								      output) {
						igt_info("Trying on %s\n", igt_output_name(output));
						if (!crtc_output_combo_valid(&data.display, crtc, output))
							continue;
						if (igt_crtc_num_scalers(crtc) < 1)
							continue;

						ret = test_scaler_with_modifier_crtc(&data, 0.0, true,
										     false,
										     crtc,
										     output);
						if (ret == 0)
							break;
						igt_info("Required scaling operation not supported on %s trying on next output\n",
							 igt_output_name(output));
					}
					skip_if_erange_or_einval(ret);
				}
			}
		}

		for (int index = 0; index < ARRAY_SIZE(intel_paramtests); index++) {
			igt_describe("Test for validating max source size.");
			igt_subtest_with_dynamic(intel_paramtests[index].testname) {
				igt_require_intel(data.drm_fd);
				for_each_crtc(&data.display, crtc) {
					for_each_valid_output_on_crtc(&data.display,
								      crtc,
								      output) {
						if (igt_crtc_num_scalers(crtc) < 1)
							continue;
						/*
						 * Need to find mode with lowest vrefresh else
						 * we can exceed cdclk limits.
						 */
						if (find_mode(&data, output, &intel_paramtests[index]))
							igt_dynamic_f("pipe-%s-%s",
								      igt_crtc_name(crtc), igt_output_name(output))
								intel_max_source_size_test(&data,
											   crtc,
											   output,
											   &intel_paramtests[index]);
						else
							igt_info("Unable to find the lowest " \
								 "refresh rate mode on output " \
								 "%s pipe %s\n",
								 igt_output_name(output),
								 igt_crtc_name(crtc));
						continue;
					}
					break;
				}
			}
		}

		igt_describe("Negative test for number of scalers per pipe.");
		igt_subtest_with_dynamic("invalid-num-scalers") {
			for_each_crtc_with_valid_output(&data.display, crtc, output) {
				if (!crtc_output_combo_valid(&data.display, crtc, output))
					continue;
				if (igt_crtc_num_scalers(crtc) < 1)
						continue;

				igt_dynamic_f("pipe-%s-%s-invalid-num-scalers",
					      igt_crtc_name(crtc), igt_output_name(output))
					test_invalid_num_scalers(&data,
								 crtc,
								 output);
			}
		}

		for (int r = 0; r < ARRAY_SIZE(scale_rotations); r++)
			scale_max_crc_subtests(&data, r);
	}

	igt_subtest_group()
		invalid_parameter_tests(&data);

	igt_describe("Tests scaling with multi-pipe.");
	igt_subtest_f("2x-scaler-multi-pipe")
		test_scaler_with_multi_pipe_plane(&data);

	igt_fixture() {
		igt_display_fini(&data.display);
		drm_close_driver(data.drm_fd);
	}
}
