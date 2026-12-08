/*
 * Copyright © 2008-2011 Kristian Høgsberg
 * Copyright © 2011 Intel Corporation
 * Copyright © 2017, 2018 Collabora, Ltd.
 * Copyright © 2017, 2018 General Electric Company
 * Copyright (c) 2018 DisplayLink (UK) Ltd.
 * Copyright (c) 2021 The Linux Foundation. All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining
 * a copy of this software and associated documentation files (the
 * "Software"), to deal in the Software without restriction, including
 * without limitation the rights to use, copy, modify, merge, publish,
 * distribute, sublicense, and/or sell copies of the Software, and to
 * permit persons to whom the Software is furnished to do so, subject to
 * the following conditions:
 *
 * The above copyright notice and this permission notice (including the
 * next paragraph) shall be included in all copies or substantial
 * portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
 * EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
 * MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
 * NONINFRINGEMENT.  IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
 * BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
 * ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Changes from Qualcomm Technologies, Inc. are provided under the following license:
 *
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 * SPDX-License-Identifier: BSD-3-Clause-Clear
 */

#include "config.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <ctype.h>
#include <string.h>
#include <dlfcn.h>

#include <gbm_priv.h>
#include "sdm-internal.h"
#include "pixman-renderer.h"
#include "pixel-formats.h"
#include "renderer-gl/gl-renderer.h"
#include "shared/weston-egl-ext.h"
#include "linux-dmabuf.h"
#include "linux-explicit-synchronization.h"

static struct gbm_device *
create_gbm_device(int fd)
{
	return gbm_create_device(fd);
}

/* When initializing EGL, if the preferred buffer format isn't available
 * we may be able to substitute an ARGB format for an XRGB one.
 *
 * This returns NULL if substitution isn't possible. The caller is responsible
 * for checking for NULL before calling the GL renderer.
 *
 * This works around https://bugs.freedesktop.org/show_bug.cgi?id=89689
 * but it's entirely possible we'll see this again on other implementations.
 */
static const struct pixel_format_info *
fallback_format_for(const struct pixel_format_info *format)
{
	return pixel_format_get_info_by_opaque_substitute(format->format);
}

static int
drm_backend_create_gl_renderer(struct drm_backend *b)
{
	const struct pixel_format_info *format[3] = {
		pixel_format_get_info(b->gbm_format),
		NULL,
		NULL,
	};
	struct gl_renderer_display_options options = {
		.egl_platform = EGL_PLATFORM_GBM_KHR,
		.egl_native_display = b->gbm,
		.egl_surface_type = EGL_WINDOW_BIT,
		.formats = format,
		.formats_count = 1,
	};

	if (!format[0])
		return -1;

	format[1] = fallback_format_for(format[0]);
	if (format[1])
		options.formats_count = 2;

	return weston_compositor_init_renderer(b->compositor,
					       WESTON_RENDERER_GL,
					       &options.base);
}

int
init_egl(struct drm_backend *b)
{
	b->gbm = create_gbm_device(b->drm.fd);

	if (!b->gbm)
		return -1;

	if (drm_backend_create_gl_renderer(b) < 0) {
		gbm_device_destroy(b->gbm);
		return -1;
	}

	return 0;
}

static void
create_gbm_surface(struct gbm_device *gbm, struct drm_output *output)
{
	struct weston_mode *mode = output->base.current_mode;

	/* We may allocate with no modifiers in the following situations:
	 *
	 * 1. old GBM version, so HAVE_GBM_MODIFIERS is false;
	 * 2. the KMS driver does not support modifiers;
	 * 3. if allocating with modifiers failed, what can happen when the KMS
	 *    display device supports modifiers but the GBM driver does not,
	 *    e.g. the old i915 Mesa driver.
	 */
	if (!output->gbm_surface)
		output->gbm_surface = gbm_surface_create(gbm,
							 mode->width, mode->height,
							 output->gbm_format,
							 output->gbm_bo_flags);
}

/* Init output state that depends on gl or gbm */
int
drm_output_init_egl(struct drm_output *output, struct drm_backend *b)
{
	const struct weston_renderer *renderer = b->compositor->renderer;
	const struct weston_mode *mode = output->base.current_mode;
	const struct pixel_format_info *format[2] = {
		pixel_format_get_info(output->gbm_format),
		NULL,
	};
	struct gl_renderer_output_options options = {
		.formats = format,
		.formats_count = 1,
		.area = { 0, 0, mode->width, mode->height },
		.fb_size = { mode->width, mode->height },
	};

	if (!format[0])
		return -1;
	format[1] = fallback_format_for(format[0]);

	assert(output->gbm_surface == NULL);
	create_gbm_surface(b->gbm, output);
	if (!output->gbm_surface) {
		weston_log("failed to create gbm surface\n");
		return -1;
	}

	if (format[1])
		options.formats_count = 2;
	options.window_for_legacy = (EGLNativeWindowType) output->gbm_surface;
	options.window_for_platform = output->gbm_surface;
	if (renderer->gl->output_window_create(&output->base, &options) < 0) {
		weston_log("failed to create gl renderer output state\n");
		gbm_surface_destroy(output->gbm_surface);
		output->gbm_surface = NULL;
		return -1;
	}

	return 0;
}

void
drm_output_fini_egl(struct drm_output *output)
{
	const struct weston_renderer *renderer = output->base.compositor->renderer;

	renderer->gl->output_destroy(&output->base);
	gbm_surface_destroy(output->gbm_surface);
	output->gbm_surface = NULL;
}

struct drm_fb *
drm_output_render_gl(struct drm_output *output, pixman_region32_t *damage)
{
	struct drm_backend *b = to_drm_backend(output->base.compositor);
	struct gbm_bo *bo;
	struct drm_fb *ret;

	output->base.compositor->renderer->repaint_output(&output->base,
							  damage, NULL);

	bo = gbm_surface_lock_front_buffer(output->gbm_surface);
	if (!bo) {
		weston_log("failed to lock front buffer: %s\n",
			   strerror(errno));
		return NULL;
	}

	/* The renderer always produces an opaque image. */
	ret = drm_fb_get_from_bo(bo, b, true, BUFFER_GBM_SURFACE);
	if (!ret) {
		weston_log("failed to get drm_fb for bo\n");
		gbm_surface_release_buffer(output->gbm_surface, bo);
		return NULL;
	}
	ret->gbm_surface = output->gbm_surface;

	return ret;
}

/* CPU (pixman) rendering, used when there is no GPU (no /dev/kgsl-3d0) or
 * when pixman is asked for. The render target is a GBM bo mapped for the CPU:
 * SDM needs its dma-buf fd to scan it out, so a plain dumb buffer is not
 * enough. */

int
init_pixman(struct drm_backend *b)
{
	b->gbm = create_gbm_device(b->drm.fd);
	if (!b->gbm)
		return -1;

	if (weston_compositor_init_renderer(b->compositor,
					    WESTON_RENDERER_PIXMAN, NULL) < 0) {
		gbm_device_destroy(b->gbm);
		b->gbm = NULL;
		return -1;
	}

	return 0;
}

static bool
drm_output_pixman_rb_discarded(weston_renderbuffer_t rb, void *data);

static void
drm_output_pixman_buffer_destroy(struct drm_output *output, unsigned int i)
{
	const struct weston_renderer *renderer =
		output->base.compositor->renderer;

	if (output->renderbuffer[i])
		renderer->destroy_renderbuffer(output->renderbuffer[i]);
	output->renderbuffer[i] = NULL;

	if (output->dumb_bo[i]) {
		if (output->bo_map[i])
			gbm_perform(GBM_PERFORM_CPU_UNMAP_FOR_BO,
				    output->dumb_bo[i]);
		gbm_bo_destroy(output->dumb_bo[i]);
	}
	output->bo_map[i] = NULL;
	output->dumb_bo[i] = NULL;
}

static int
drm_output_pixman_buffer_create(struct drm_output *output,
				struct drm_backend *b, unsigned int i)
{
	const struct weston_renderer *renderer =
		output->base.compositor->renderer;
	const struct weston_mode *mode = output->base.current_mode;
	uint8_t *map = NULL;
	int stride;
	int ret;

	output->dumb_bo[i] = gbm_bo_create(b->gbm, mode->width, mode->height,
					   output->pixman_format->format,
					   output->gbm_bo_flags);
	if (!output->dumb_bo[i]) {
		weston_log("pixman: failed to create gbm bo\n");
		return -1;
	}

	ret = gbm_perform(GBM_PERFORM_CPU_MAP_FOR_BO, output->dumb_bo[i], &map);
	if (ret != GBM_ERROR_NONE || !map) {
		weston_log("pixman: gbm bo map failed with ret = %d\n", ret);
		goto err;
	}
	output->bo_map[i] = map;
	stride = gbm_bo_get_stride(output->dumb_bo[i]);

	output->renderbuffer[i] =
		renderer->create_renderbuffer(&output->base,
					      output->pixman_format, map,
					      stride,
					      drm_output_pixman_rb_discarded,
					      output);
	if (!output->renderbuffer[i]) {
		weston_log("pixman: failed to create renderbuffer\n");
		goto err;
	}

	return 0;

err:
	drm_output_pixman_buffer_destroy(output, i);
	return -1;
}

/* The renderer drops a renderbuffer, e.g. when the output is resized:
 * build a new bo and renderbuffer in its place */
static bool
drm_output_pixman_rb_discarded(weston_renderbuffer_t rb, void *data)
{
	struct drm_output *output = data;
	struct drm_backend *b = output->backend;
	unsigned int i;

	for (i = 0; i < ARRAY_LENGTH(output->renderbuffer); i++) {
		if (rb != output->renderbuffer[i])
			continue;

		drm_output_pixman_buffer_destroy(output, i);
		if (drm_output_pixman_buffer_create(output, b, i) < 0)
			break;
		return true;
	}

	weston_log("failed to reload pixman gbm and render buffers\n");
	return false;
}

int
drm_output_init_pixman(struct drm_output *output, struct drm_backend *b)
{
	const struct weston_renderer *renderer = b->compositor->renderer;
	const struct weston_mode *mode = output->base.current_mode;
	struct pixman_renderer_output_options options = {
		.use_shadow = b->use_pixman_shadow,
		.fb_size = { mode->width, mode->height },
	};
	unsigned int i;

	output->pixman_format = pixel_format_get_info(output->gbm_format);
	if (!output->pixman_format || !output->pixman_format->pixman_format) {
		weston_log("Error: gbm format 0x%x unsupported by Pixman, "
			   "output '%s'.\n", output->gbm_format,
			   output->base.name);
		return -1;
	}
	options.format = output->pixman_format;

	if (renderer->pixman->output_create(&output->base, &options) < 0)
		return -1;

	for (i = 0; i < ARRAY_LENGTH(output->renderbuffer); i++) {
		if (drm_output_pixman_buffer_create(output, b, i) < 0)
			goto err;
	}

	weston_log("SDM: output %s uses pixman, %s shadow framebuffer.\n",
		   output->base.name,
		   b->use_pixman_shadow ? "with" : "without");

	return 0;

err:
	for (i = 0; i < ARRAY_LENGTH(output->renderbuffer); i++)
		drm_output_pixman_buffer_destroy(output, i);
	renderer->pixman->output_destroy(&output->base);

	return -1;
}

void
drm_output_fini_pixman(struct drm_output *output)
{
	const struct weston_renderer *renderer =
		output->base.compositor->renderer;
	unsigned int i;

	for (i = 0; i < ARRAY_LENGTH(output->renderbuffer); i++)
		drm_output_pixman_buffer_destroy(output, i);

	renderer->pixman->output_destroy(&output->base);
}

struct drm_fb *
drm_output_render_pixman(struct drm_output *output, pixman_region32_t *damage)
{
	struct drm_backend *b = to_drm_backend(output->base.compositor);
	struct weston_compositor *ec = output->base.compositor;
	weston_renderbuffer_t rb;

	output->current_image ^= 1;

	rb = output->renderbuffer[output->current_image];
	ec->renderer->repaint_output(&output->base, damage, rb);

	return drm_fb_get_from_bo(output->dumb_bo[output->current_image], b,
				  true, BUFFER_PIXMAN_GBM);
}
