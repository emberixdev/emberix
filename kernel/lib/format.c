/* SPDX-License-Identifier: Apache-2.0 */
/*
 * Allocation-free printf engine.
 * Supports: %c %s %d %i %u %x %X %o %p %%, flags - 0 + space #,
 * width and precision (including *), and length modifiers h hh l ll z.
 * Everything is 64-bit capable. No floating point, by design.
 */
#include <kernel.h>

struct snctx {
	char *buf;
	size_t size;
	size_t pos;
};

static void sn_put(char c, void *p)
{
	struct snctx *s = p;
	if (s->size && s->pos < s->size - 1)
		s->buf[s->pos] = c;
	s->pos++;
}

struct spec {
	bool left, zero, plus, space, alt;
	int width;
	int prec;
};

#define OUT(ch) do { put((ch), ctx); n++; } while (0)

static int pad(kputc_fn put, void *ctx, char c, int count)
{
	int n = 0;
	for (int i = 0; i < count; i++)
		OUT(c);
	return n;
}

static int emit_str(kputc_fn put, void *ctx, const char *s, size_t len, const struct spec *sp)
{
	int n = 0;
	int padn = sp->width > (int)len ? sp->width - (int)len : 0;
	if (!sp->left)
		n += pad(put, ctx, ' ', padn);
	for (size_t i = 0; i < len; i++)
		OUT(s[i]);
	if (sp->left)
		n += pad(put, ctx, ' ', padn);
	return n;
}

static int emit_num(kputc_fn put, void *ctx, unsigned long long v, bool neg,
		    unsigned base, bool upper, const struct spec *sp)
{
	char digits[24];
	int nd = 0, n = 0;
	const char *set = upper ? "0123456789ABCDEF" : "0123456789abcdef";

	if (v == 0 && sp->prec != 0)
		digits[nd++] = '0';
	while (v) {
		digits[nd++] = set[v % base];
		v /= base;
	}

	char sign = neg ? '-' : sp->plus ? '+' : sp->space ? ' ' : 0;
	const char *prefix = "";
	if (sp->alt && base == 16 && nd)
		prefix = upper ? "0X" : "0x";
	else if (sp->alt && base == 8 && (nd == 0 || digits[nd - 1] != '0'))
		prefix = "0";

	int zeros = sp->prec > nd ? sp->prec - nd : 0;
	int total = nd + zeros + (sign ? 1 : 0) + (int)strlen(prefix);
	int padn = sp->width > total ? sp->width - total : 0;
	bool zero_fill = sp->zero && !sp->left && sp->prec < 0;

	if (!sp->left && !zero_fill)
		n += pad(put, ctx, ' ', padn);
	if (sign)
		OUT(sign);
	for (const char *p = prefix; *p; p++)
		OUT(*p);
	if (zero_fill)
		n += pad(put, ctx, '0', padn);
	n += pad(put, ctx, '0', zeros);
	while (nd)
		OUT(digits[--nd]);
	if (sp->left)
		n += pad(put, ctx, ' ', padn);
	return n;
}

int kvformat(kputc_fn put, void *ctx, const char *fmt, va_list ap)
{
	int n = 0;

	for (; *fmt; fmt++) {
		if (*fmt != '%') {
			OUT(*fmt);
			continue;
		}
		fmt++;

		struct spec sp = { .prec = -1 };
		for (;; fmt++) {
			if (*fmt == '-') sp.left = true;
			else if (*fmt == '0') sp.zero = true;
			else if (*fmt == '+') sp.plus = true;
			else if (*fmt == ' ') sp.space = true;
			else if (*fmt == '#') sp.alt = true;
			else break;
		}
		if (*fmt == '*') {
			sp.width = va_arg(ap, int);
			if (sp.width < 0) {
				sp.left = true;
				sp.width = -sp.width;
			}
			fmt++;
		} else {
			while (*fmt >= '0' && *fmt <= '9') {
				if (sp.width < 100000)
					sp.width = sp.width * 10 + (*fmt - '0');
				fmt++;
			}
		}
		if (*fmt == '.') {
			fmt++;
			sp.prec = 0;
			if (*fmt == '*') {
				sp.prec = va_arg(ap, int);
				fmt++;
			} else {
				while (*fmt >= '0' && *fmt <= '9') {
					if (sp.prec < 100000)
						sp.prec = sp.prec * 10 + (*fmt - '0');
					fmt++;
				}
			}
		}

		int lng = 0;
		for (;; fmt++) {
			if (*fmt == 'l') lng++;
			else if (*fmt == 'z' || *fmt == 'j' || *fmt == 't') lng = 2;
			else if (*fmt == 'h') { /* promoted to int anyway */ }
			else break;
		}

		switch (*fmt) {
		case 'c': {
			char c = (char)va_arg(ap, int);
			n += emit_str(put, ctx, &c, 1, &sp);
			break;
		}
		case 's': {
			const char *s = va_arg(ap, const char *);
			if (!s)
				s = "(null)";
			size_t len = sp.prec >= 0 ? strnlen(s, (size_t)sp.prec) : strlen(s);
			n += emit_str(put, ctx, s, len, &sp);
			break;
		}
		case 'd':
		case 'i': {
			long long v = lng ? va_arg(ap, long long) : va_arg(ap, int);
			bool neg = v < 0;
			unsigned long long u = neg ? 0ULL - (unsigned long long)v : (unsigned long long)v;
			n += emit_num(put, ctx, u, neg, 10, false, &sp);
			break;
		}
		case 'u':
		case 'x':
		case 'X':
		case 'o': {
			unsigned long long v = lng ? va_arg(ap, unsigned long long) : va_arg(ap, unsigned int);
			unsigned base = *fmt == 'u' ? 10 : *fmt == 'o' ? 8 : 16;
			n += emit_num(put, ctx, v, false, base, *fmt == 'X', &sp);
			break;
		}
		case 'p': {
			void *p = va_arg(ap, void *);
			struct spec ps = sp;
			if (!p) {
				n += emit_str(put, ctx, "(nil)", 5, &sp);
				break;
			}
			ps.alt = true;
			n += emit_num(put, ctx, (unsigned long long)(uintptr_t)p, false, 16, false, &ps);
			break;
		}
		case '%':
			OUT('%');
			break;
		case '\0':
			return n; /* dangling % at end of string */
		default:
			OUT('%');
			OUT(*fmt);
			break;
		}
	}
	return n;
}

int kvsnprintf(char *buf, size_t size, const char *fmt, va_list ap)
{
	struct snctx s = { buf, size, 0 };
	int n = kvformat(sn_put, &s, fmt, ap);
	if (size)
		buf[s.pos < size ? s.pos : size - 1] = '\0';
	return n;
}

int ksnprintf(char *buf, size_t size, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	int n = kvsnprintf(buf, size, fmt, ap);
	va_end(ap);
	return n;
}
