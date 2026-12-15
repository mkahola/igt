/*
 * Copyright © 2020 Intel Corporation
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
 * Author:
 *  Karthik B S <karthik.b.s@intel.com>
 */

/**
 * TEST: kms multipipe modeset
 * Category: Display
 * Description: Test simultaneous modeset on all the supported pipes
 * Driver requirement: i915, xe
 * Mega feature: General Display Features
 */

#include "igt.h"

/**
 * SUBTEST: basic-max-pipe-crc-check
 * Description: Verify if simultaneous modesets on all the supported pipes is
 *              successful. Validate using CRC verification
 */

IGT_TEST_DESCRIPTION("Test simultaneous modeset on all the supported pipes");

typedef struct {
	int drm_fd;
	igt_display_t display;
	struct igt_fb fb;
	igt_pipe_crc_t *pipe_crcs[IGT_MAX_PIPES];
} data_t;

static void free_pipe_crcs(data_t *data)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(data->pipe_crcs); i++) {
		igt_pipe_crc_free(data->pipe_crcs[i]);
		data->pipe_crcs[i] = NULL;
	}
}

static void run_test(data_t *data)
{
	igt_output_t *output;
	igt_crc_t ref_crcs[IGT_MAX_PIPES], new_crcs[IGT_MAX_PIPES];
	igt_display_t *display = &data->display;
	uint16_t width = 0, height = 0;
	igt_crtc_t *crtc = NULL;
	igt_plane_t *plane;
	drmModeModeInfo *mode;

	for_each_connected_output(display, output) {
		mode = igt_output_get_mode(output);
		igt_assert(mode);

		igt_output_set_crtc(output, NULL);

		width = max(width, mode->hdisplay);
		height = max(height, mode->vdisplay);
	}

	igt_create_pattern_fb(data->drm_fd, width, height, DRM_FORMAT_XRGB8888,
			      DRM_FORMAT_MOD_LINEAR, &data->fb);

	/* Collect reference CRC by Committing individually on all outputs*/
	for_each_connected_output(display, output) {
		crtc = igt_next_crtc(display, crtc);
		plane = igt_crtc_get_plane_type(crtc, DRM_PLANE_TYPE_PRIMARY);

		mode = NULL;

		data->pipe_crcs[crtc->crtc_index] =
			igt_crtc_crc_new(crtc, IGT_PIPE_CRC_SOURCE_AUTO);

		igt_output_set_crtc(output,
				    crtc);
		mode = igt_output_get_mode(output);
		igt_assert(mode);

		igt_plane_set_fb(plane, &data->fb);
		igt_fb_set_size(&data->fb, plane, mode->hdisplay, mode->vdisplay);
		igt_plane_set_size(plane, mode->hdisplay, mode->vdisplay);

		igt_display_commit2(display, COMMIT_ATOMIC);
		igt_pipe_crc_collect_crc(data->pipe_crcs[crtc->crtc_index],
					 &ref_crcs[crtc->crtc_index]);
		igt_plane_set_fb(plane, NULL);
		igt_output_set_crtc(output, NULL);
	}

	/* Simultaneously commit on all outputs */
	crtc = NULL;
	for_each_connected_output(display, output) {
		crtc = igt_next_crtc(display, crtc);
		plane = igt_crtc_get_plane_type(crtc, DRM_PLANE_TYPE_PRIMARY);

		mode = NULL;

		igt_output_set_crtc(output,
				    crtc);
		mode = igt_output_get_mode(output);
		igt_assert(mode);

		igt_plane_set_fb(plane, &data->fb);
		igt_fb_set_size(&data->fb, plane, mode->hdisplay, mode->vdisplay);
		igt_plane_set_size(plane, mode->hdisplay, mode->vdisplay);
	}

	igt_display_commit2(display, COMMIT_ATOMIC);

	/* CRC Verification */
	for_each_crtc(display, crtc) {
		igt_pipe_crc_collect_crc(data->pipe_crcs[crtc->crtc_index],
					 &new_crcs[crtc->crtc_index]);
		igt_assert_crc_equal(&ref_crcs[crtc->crtc_index], &new_crcs[crtc->crtc_index]);
	}

	free_pipe_crcs(data);

	for_each_crtc(display, crtc) {
		plane = igt_crtc_get_plane_type(crtc, DRM_PLANE_TYPE_PRIMARY);
		igt_plane_set_fb(plane, NULL);
	}
	for_each_connected_output(display, output)
		igt_output_set_crtc(output, NULL);

	igt_display_commit2(display, COMMIT_ATOMIC);
	igt_remove_fb(data->drm_fd, &data->fb);
}

static void test_multipipe(data_t *data, int num_crtcs)
{
	igt_output_t *output;
	int valid_outputs = 0;

	for_each_connected_output(&data->display, output)
		valid_outputs++;

	igt_require_f(valid_outputs == num_crtcs,
		      "Number of connected outputs(%d) not equal to the "
		      "number of CRTCs supported(%d)\n", valid_outputs, num_crtcs);

	run_test(data);
}

int igt_main()
{
	data_t data = {};
	drmModeResPtr res = NULL;

	igt_fixture() {
		data.drm_fd = drm_open_driver_master(DRIVER_ANY);
		kmstest_set_vt_graphics_mode();

		igt_require_pipe_crc(data.drm_fd);
		igt_display_require(&data.display, data.drm_fd);
		igt_require(data.display.is_atomic);

		res = drmModeGetResources(data.drm_fd);
		igt_assert(res);
	}

	igt_describe("Verify if simultaneous modesets on all the supported "
		     "pipes is successful. Validate using CRC verification");
	igt_subtest("basic-max-pipe-crc-check")
		test_multipipe(&data, res->count_crtcs);

	igt_fixture() {
		free_pipe_crcs(&data);
		igt_remove_fb(data.drm_fd, &data.fb);
		drmModeFreeResources(res);
		igt_display_fini(&data.display);
		drm_close_driver(data.drm_fd);
	}
}
