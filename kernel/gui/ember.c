/* SPDX-License-Identifier: Apache-2.0 */
#include <kernel.h>
#include "ember.h"
#include "text.h"

static struct ember_ctx *cur;

static bool num_arg(struct cinder *ci, const struct cinder_val *a, int64_t *out)
{
	if (a->t != CI_NUM) {
		ci->error = CI_ERR_TYPE;
		return false;
	}
	*out = a->n;
	return true;
}

static bool nums(struct cinder *ci, const struct cinder_val *args, unsigned argc, unsigned want,
		 int64_t *v)
{
	if (argc != want) {
		ci->error = CI_ERR_CALL;
		return false;
	}
	for (unsigned i = 0; i < want; i++)
		if (!num_arg(ci, &args[i], &v[i]))
			return false;
	return true;
}

static void nil(struct cinder_val *r)
{
	r->t = CI_NIL;
	r->n = 0;
	r->b = false;
}

static void num(struct cinder_val *r, int64_t n)
{
	r->t = CI_NUM;
	r->n = n;
	r->b = false;
}

/* the first three Ember-machine slots after the base six belong to the DLL translator's builtins;
 * the compiler numbers builtins from one list, so these keep the numbering without being usable */
static bool b_unused(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		     struct cinder_val *ret)
{
	(void)args;
	(void)argc;
	(void)ret;
	ci->error = CI_ERR_CALL;
	return false;
}

static bool b_rgb(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	int64_t v[3];
	if (!nums(ci, args, argc, 3, v))
		return false;
	for (int i = 0; i < 3; i++)
		v[i] = v[i] < 0 ? 0 : v[i] > 255 ? 255 : v[i];
	num(ret, (int64_t)gui_rgb((uint8_t)v[0], (uint8_t)v[1], (uint8_t)v[2]));
	return true;
}

static uint32_t col(int64_t c)
{
	return (uint32_t)c & 0xFFFFFFu;
}

static bool b_clear(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		    struct cinder_val *ret)
{
	int64_t v[1];
	if (!nums(ci, args, argc, 1, v))
		return false;
	cur->draw_calls++;
	if (cur->s)
		gui_fill_rect(cur->s, cur->x, cur->y, cur->w, cur->h, col(v[0]));
	nil(ret);
	return true;
}

static bool b_rect(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		   struct cinder_val *ret)
{
	int64_t v[5];
	if (!nums(ci, args, argc, 5, v))
		return false;
	cur->draw_calls++;
	if (cur->s)
		gui_fill_rect(cur->s, cur->x + (int)v[0], cur->y + (int)v[1], (int)v[2], (int)v[3],
			      col(v[4]));
	nil(ret);
	return true;
}

static bool b_frame(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		    struct cinder_val *ret)
{
	int64_t v[5];
	if (!nums(ci, args, argc, 5, v))
		return false;
	cur->draw_calls++;
	if (cur->s)
		gui_frame(cur->s, cur->x + (int)v[0], cur->y + (int)v[1], (int)v[2], (int)v[3],
			  col(v[4]));
	nil(ret);
	return true;
}

static bool b_line(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		   struct cinder_val *ret)
{
	int64_t v[5];
	if (!nums(ci, args, argc, 5, v))
		return false;
	cur->draw_calls++;
	if (cur->s)
		gui_line(cur->s, cur->x + (int)v[0], cur->y + (int)v[1], cur->x + (int)v[2],
			 cur->y + (int)v[3], col(v[4]));
	nil(ret);
	return true;
}

static bool b_text(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		   struct cinder_val *ret)
{
	if (argc != 4 || args[0].t != CI_NUM || args[1].t != CI_NUM || args[2].t != CI_STR ||
	    args[3].t != CI_NUM) {
		ci->error = CI_ERR_TYPE;
		return false;
	}
	size_t n = 0;
	const char *s = cinder_str_of(ci, &args[2], &n);
	cur->draw_calls++;
	if (cur->s && s)
		font_text_draw(cur->s, cur->x + (int)args[0].n, cur->y + (int)args[1].n, s, n,
			       col(args[3].n));
	nil(ret);
	return true;
}

static bool b_key(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	(void)args;
	if (argc != 0) {
		ci->error = CI_ERR_CALL;
		return false;
	}
	num(ret, cur->key);
	return true;
}

static bool b_clickx(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		     struct cinder_val *ret)
{
	(void)args;
	if (argc != 0) {
		ci->error = CI_ERR_CALL;
		return false;
	}
	num(ret, cur->clickx);
	return true;
}

static bool b_clicky(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		     struct cinder_val *ret)
{
	(void)args;
	if (argc != 0) {
		ci->error = CI_ERR_CALL;
		return false;
	}
	num(ret, cur->clicky);
	return true;
}

static bool b_time(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		   struct cinder_val *ret)
{
	(void)args;
	if (argc != 0) {
		ci->error = CI_ERR_CALL;
		return false;
	}
	num(ret, (int64_t)cur->clock_ms);
	return true;
}

static bool b_get(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	int64_t v[1];
	if (!nums(ci, args, argc, 1, v))
		return false;
	if (v[0] < 0 || v[0] >= EMBER_SLOTS) {
		ci->error = CI_ERR_INDEX;
		return false;
	}
	num(ret, cur->slot[v[0]]);
	return true;
}

static bool b_set(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		  struct cinder_val *ret)
{
	int64_t v[2];
	if (!nums(ci, args, argc, 2, v))
		return false;
	if (v[0] < 0 || v[0] >= EMBER_SLOTS) {
		ci->error = CI_ERR_INDEX;
		return false;
	}
	cur->slot[v[0]] = v[1];
	nil(ret);
	return true;
}

static bool b_width(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		    struct cinder_val *ret)
{
	(void)args;
	if (argc != 0) {
		ci->error = CI_ERR_CALL;
		return false;
	}
	num(ret, cur->w);
	return true;
}

static bool b_height(struct cinder *ci, const struct cinder_val *args, unsigned argc,
		     struct cinder_val *ret)
{
	(void)args;
	if (argc != 0) {
		ci->error = CI_ERR_CALL;
		return false;
	}
	num(ret, cur->h);
	return true;
}

void ember_init(struct ember_ctx *e)
{
	memset(e, 0, sizeof(*e));
	e->clickx = e->clicky = -1;
}

void ember_install(struct cinder *ci, struct ember_ctx *e)
{
	cur = e;
	ci->builtin_count = 0;
	cinder_install_builtins(ci);
	cinder_builtin(ci, "export", b_unused);
	cinder_builtin(ci, "arg", b_unused);
	cinder_builtin(ci, "ret", b_unused);
	cinder_builtin(ci, "rgb", b_rgb);
	cinder_builtin(ci, "clear", b_clear);
	cinder_builtin(ci, "rect", b_rect);
	cinder_builtin(ci, "frame", b_frame);
	cinder_builtin(ci, "line", b_line);
	cinder_builtin(ci, "text", b_text);
	cinder_builtin(ci, "key", b_key);
	cinder_builtin(ci, "clickx", b_clickx);
	cinder_builtin(ci, "clicky", b_clicky);
	cinder_builtin(ci, "time", b_time);
	cinder_builtin(ci, "get", b_get);
	cinder_builtin(ci, "set", b_set);
	cinder_builtin(ci, "width", b_width);
	cinder_builtin(ci, "height", b_height);
}

bool ember_run(struct cinder *ci, struct ember_ctx *e, const uint8_t *bytes, size_t len)
{
	ember_install(ci, e);
	e->clock_ms += 16;
	e->runs++;
	if (!cinder_load(ci, bytes, len))
		return false;
	ci->step_limit = 200000;
	return cinder_run(ci);
}
