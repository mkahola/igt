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
 * Description: Test simultaneous modeset on multiple connected pipes
 * Driver requirement: i915, xe
 * Mega feature: General Display Features
 */

#include "igt.h"

/**
 * SUBTEST: basic-max-pipe-crc-check
 * Description: Verify if simultaneous modesets on all the supported pipes is
 *              successful. Validate using CRC verification
 *
 * SUBTEST: connected-outputs-crc-check
 * Description: Verify if simultaneous modesets on all connected outputs
 *              (2 or more, up to the number of supported pipes) is successful.
 *              Validate using CRC verification
 */

IGT_TEST_DESCRIPTION("Test simultaneous modeset on multiple connected pipes");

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

static void reset_test_state(data_t *data)
{
	free_pipe_crcs(data);
	igt_display_reset(&data->display);

	if (data->fb.fb_id) {
		igt_display_try_commit2(&data->display, COMMIT_ATOMIC);
		igt_remove_fb(data->drm_fd, &data->fb);
	}
}

static void run_test(data_t *data, igt_output_t **outputs,
		     igt_crtc_t **crtcs, int n_pairs)
{
	igt_crc_t ref_crcs[IGT_MAX_PIPES], new_crcs[IGT_MAX_PIPES];
	igt_display_t *display = &data->display;
	uint16_t width = 0, height = 0;
	igt_plane_t *plane;
	drmModeModeInfo *mode;
	bool fitted;
	int i;

	reset_test_state(data);

	for (i = 0; i < n_pairs; i++) {
		for_each_connector_mode(outputs[i], mode) {
			width = max(width, mode->hdisplay);
			height = max(height, mode->vdisplay);
		}
	}
	igt_assert(width && height);

	igt_create_pattern_fb(data->drm_fd, width, height, DRM_FORMAT_XRGB8888,
			      DRM_FORMAT_MOD_LINEAR, &data->fb);

	/*
	 * Fit simultaneous modes within available bandwidth with primary
	 * planes attached before collecting reference CRCs, so both reference
	 * and simultaneous commits use the same fitted modes.
	 */
	for (i = 0; i < n_pairs; i++) {
		plane = igt_crtc_get_plane_type(crtcs[i],
						DRM_PLANE_TYPE_PRIMARY);

		igt_output_set_crtc(outputs[i], crtcs[i]);
		igt_plane_set_fb(plane, &data->fb);
	}

	fitted = igt_fit_modes_in_bw(display);
	igt_require(intel_pipe_output_combo_valid(display));
	igt_assert_f(fitted, "Unable to fit modes in bw\n");

	for (i = 0; i < n_pairs; i++) {
		plane = igt_crtc_get_plane_type(crtcs[i],
						DRM_PLANE_TYPE_PRIMARY);
		igt_plane_set_fb(plane, NULL);
		igt_output_set_crtc(outputs[i], NULL);
	}

	/* Collect reference CRC by committing individually on each output */
	for (i = 0; i < n_pairs; i++) {
		plane = igt_crtc_get_plane_type(crtcs[i],
						DRM_PLANE_TYPE_PRIMARY);

		data->pipe_crcs[i] =
			igt_crtc_crc_new(crtcs[i], IGT_PIPE_CRC_SOURCE_AUTO);

		igt_output_set_crtc(outputs[i], crtcs[i]);
		mode = igt_output_get_mode(outputs[i]);
		igt_assert(mode);

		igt_plane_set_fb(plane, &data->fb);
		igt_fb_set_size(&data->fb, plane,
				mode->hdisplay, mode->vdisplay);
		igt_plane_set_size(plane, mode->hdisplay, mode->vdisplay);

		igt_display_commit2(display, COMMIT_ATOMIC);
		igt_pipe_crc_collect_crc(data->pipe_crcs[i], &ref_crcs[i]);
		igt_plane_set_fb(plane, NULL);
		igt_output_set_crtc(outputs[i], NULL);
	}

	/* Simultaneously commit on all selected outputs */
	for (i = 0; i < n_pairs; i++) {
		plane = igt_crtc_get_plane_type(crtcs[i],
						DRM_PLANE_TYPE_PRIMARY);

		igt_output_set_crtc(outputs[i], crtcs[i]);
		mode = igt_output_get_mode(outputs[i]);
		igt_assert(mode);

		igt_plane_set_fb(plane, &data->fb);
		igt_fb_set_size(&data->fb, plane,
				mode->hdisplay, mode->vdisplay);
		igt_plane_set_size(plane, mode->hdisplay, mode->vdisplay);
	}

	igt_display_commit2(display, COMMIT_ATOMIC);

	/* CRC Verification */
	for (i = 0; i < n_pairs; i++) {
		igt_pipe_crc_collect_crc(data->pipe_crcs[i], &new_crcs[i]);
		igt_assert_crc_equal(&ref_crcs[i], &new_crcs[i]);
	}

	free_pipe_crcs(data);

	for (i = 0; i < n_pairs; i++) {
		plane = igt_crtc_get_plane_type(crtcs[i],
						DRM_PLANE_TYPE_PRIMARY);
		igt_plane_set_fb(plane, NULL);
		igt_output_set_crtc(outputs[i], NULL);
		igt_output_override_mode(outputs[i], NULL);
	}

	igt_display_commit2(display, COMMIT_ATOMIC);
	igt_remove_fb(data->drm_fd, &data->fb);
}

static void test_max_pipe(data_t *data)
{
	igt_output_t *outputs[IGT_MAX_PIPES];
	igt_crtc_t *crtcs[IGT_MAX_PIPES];
	int num_crtcs = igt_display_n_crtcs(&data->display);
	int n_pairs;

	n_pairs = igt_assign_crtcs_for_outputs(&data->display, outputs,
					       crtcs, num_crtcs);
	igt_require_f(n_pairs == num_crtcs,
		      "Number of validly routed connected outputs(%d) is less "
		      "than the number of CRTCs supported(%d)\n",
		      n_pairs, num_crtcs);

	run_test(data, outputs, crtcs, n_pairs);
}

static void test_connected_outputs(data_t *data)
{
	igt_output_t *outputs[IGT_MAX_PIPES];
	igt_crtc_t *crtcs[IGT_MAX_PIPES];
	int num_crtcs = igt_display_n_crtcs(&data->display);
	int n_pairs;

	igt_require_f(num_crtcs >= 2,
		      "At least 2 CRTCs are required (found %d)\n", num_crtcs);

	n_pairs = igt_assign_crtcs_for_outputs(&data->display, outputs,
					       crtcs, num_crtcs);
	igt_require_f(n_pairs >= 2,
		      "At least 2 validly routed connected outputs are required (found %d)\n",
		      n_pairs);

	igt_dynamic_f("%dx-outputs", n_pairs)
		run_test(data, outputs, crtcs, n_pairs);
}

int igt_main()
{
	data_t data = {};

	igt_fixture() {
		data.drm_fd = drm_open_driver_master(DRIVER_ANY);
		kmstest_set_vt_graphics_mode();

		igt_require_pipe_crc(data.drm_fd);
		igt_display_require(&data.display, data.drm_fd);
		igt_require(data.display.is_atomic);
	}

	igt_describe("Verify if simultaneous modesets on all the supported "
		     "pipes is successful. Validate using CRC verification");
	igt_subtest("basic-max-pipe-crc-check")
		test_max_pipe(&data);

	igt_describe("Verify if simultaneous modesets on all connected outputs "
		     "(2 or more, up to the number of supported pipes) is "
		     "successful. Validate using CRC verification");
	igt_subtest_with_dynamic("connected-outputs-crc-check")
		test_connected_outputs(&data);

	igt_fixture() {
		reset_test_state(&data);
		igt_display_fini(&data.display);
		drm_close_driver(data.drm_fd);
	}
}
