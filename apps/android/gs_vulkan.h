/* SPDX-License-Identifier: GPL-3.0-or-later */
/* pn-hybrid Vulkan GS surface.
 *
 * This is the renderer contract that the GS packet translation layer (the
 * Play!-derived GS module, user-sourced) renders into:
 *
 *   GS native framebuffer -> rendered at (640 x 448) * scale  [1x..4x upscaler]
 *   with MSAA samples     -> 1, 2 or 4 (antialiasing, "up to 4x")
 *   final present         -> bilinear blit to the swapchain (upscaler filter)
 *
 * v1 template: draws a structured test pattern through the full chain so the
 * scale/MSAA/blit path is verifiable on device; gs_submit_packet() is the
 * hook where the adapter's translated draw calls land.
 */
#ifndef PN_GS_VULKAN_H
#define PN_GS_VULKAN_H

#include <stdint.h>

struct ANativeWindow;

int  gsvk_init(struct ANativeWindow* window);
void gsvk_destroy(void);
void gsvk_render_frame(void);
void gsvk_set_scale(int scale);   /* 1..4 */
void gsvk_set_msaa(int samples);  /* 1, 2, 4 */

/* GS adapter hook: submit translated GS draw calls (v1: pattern generator). */
typedef void (*gsvk_draw_fn)(void);
void gsvk_set_draw_callback(gsvk_draw_fn fn);

#endif  /* PN_GS_VULKAN_H */
