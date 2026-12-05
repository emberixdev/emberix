/* SPDX-License-Identifier: Apache-2.0 */
/* The version as the system shows it. The milestone suffix ("-m5") is for the build log and the
 * source tarball; the public form is the number alone, so a person reading the desktop, the about
 * panel or the shell's 'ver' sees the same thing everywhere. */

#include <emberix/version.h>

static char public_form[24];
static char label_form[32];

const char *emberix_version_public(void)
{
	unsigned n = 0;
	while (EMBERIX_VERSION[n] && EMBERIX_VERSION[n] != '-' && n < sizeof(public_form) - 1) {
		public_form[n] = EMBERIX_VERSION[n];
		n++;
	}
	public_form[n] = '\0';
	return public_form;
}

const char *emberix_version_label(void)
{
	const char *v = emberix_version_public();
	unsigned n = 0;
	while (v[n] && n < sizeof(label_form) - 8) {
		label_form[n] = v[n];
		n++;
	}
	const char *tail = " ALPHA";
	for (unsigned i = 0; tail[i]; i++)
		label_form[n++] = tail[i];
	label_form[n] = '\0';
	return label_form;
}
