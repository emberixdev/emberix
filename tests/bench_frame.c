/* SPDX-License-Identifier: Apache-2.0 */
/*
 * What a frame costs: the full desktop render, timed on the host.
 *
 * The same setup as mkshot (four windows, the wallpaper, the taskbar), rendered over and
 * over into a memory buffer, so the number is the drawing code itself and nothing else.
 * The kernel redraws this way on every keystroke, so the per-frame time is what a keystroke
 * costs; on real hardware it is this plus the framebuffer write.
 *
 * usage: bench_frame [frames]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../kernel/gui/apps.h"
#include "../kernel/gui/shell.h"
#include "../kernel/gui/wm.h"
#include "../kernel/gui/theme.h"
#include "../kernel/gui/icons.h"
#include "../kernel/fs/vfs.h"
#include "../kernel/fs/sysgen.h"
#include "../kernel/image/image.h"

extern const uint8_t builtin_img_wall_png[];
extern const size_t builtin_img_wall_png_size;

#define W 800
#define H 600

static uint32_t wp[192 * 144];
static struct image wp_img;

int main(int argc, char **argv)
{
	int frames = argc > 1 ? atoi(argv[1]) : 200;

	struct vfs_embed list[1];
	list[0].path = "/Media/wall.png";
	list[0].data = builtin_img_wall_png;
	list[0].size = builtin_img_wall_png_size;
	if (!vfs_init(list, 1) || !sysgen_dirs() || sysgen_files("bench\n") == 0) {
		fprintf(stderr, "setup failed\n");
		return 1;
	}
	theme_init();
	wm_init(W, H);
	apps_init();
	icons_init();
	if (img_decode(builtin_img_wall_png, builtin_img_wall_png_size, &wp_img, wp,
		       192 * 144) == IMG_OK)
		wm_set_wallpaper(&wp_img);
	wm_set_start("Hearth", icon_image(ICON_MARK));
	wm_set_title_icon(icon_image(ICON_MARK));
	wm_set_clock("01:20 UTC");
	wm_set_banner("Emberix bench");
	shell_start();
	struct wm_window *sh = wm_find(shell_window());
	if (sh) {
		sh->x = 8;
		sh->y = 6;
		sh->w = 470;
		sh->h = 250;
		wm_write_line(sh, "hearth> the window that is always open");
	}
	struct app *fm = app_open_files(vfs_find("/System/Libraries"));
	if (fm && wm_find(fm->win)) {
		wm_find(fm->win)->x = 486;
		wm_find(fm->win)->y = 6;
	}
	struct app *vw = app_open_path(vfs_find("/Media/wall.png"));
	if (vw && wm_find(vw->win)) {
		wm_find(vw->win)->x = 486;
		wm_find(vw->win)->y = 270;
	}
	(void)app_dialog("Program", "demo of a missing DLL: app.exe: kernel32.dll, error 126 (ERROR_MOD_NOT_FOUND)");

	uint32_t *fb = malloc((size_t)W * H * 4);
	if (!fb) {
		fprintf(stderr, "no memory\n");
		return 1;
	}
	struct surface s;
	surf_init(&s, fb, W, H, W);

	/* one warm-up frame, then the timed run */
	wm_render(&s);
	struct timespec t0, t1;
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (int i = 0; i < frames; i++)
		wm_render(&s);
	clock_gettime(CLOCK_MONOTONIC, &t1);
	long long ns = (long long)(t1.tv_sec - t0.tv_sec) * 1000000000LL + (t1.tv_nsec - t0.tv_nsec);
	printf("bench_frame: %d frames, %d x %d, %u windows: %.3f ms/frame (%.1f fps at host speed)\n",
	       frames, W, H, wm_count(), (double)ns / 1e6 / frames,
	       1e9 / ((double)ns / frames));
	free(fb);
	return 0;
}
