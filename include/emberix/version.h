/* SPDX-License-Identifier: Apache-2.0 */
#ifndef EMBERIX_VERSION_H
#define EMBERIX_VERSION_H

#define EMBERIX_VERSION    "0.5.27-m5"
#define FLUX_VERSION       "0.1"
#define EMBERIX_BANNER     "Emberix " EMBERIX_VERSION " (FLUX " FLUX_VERSION ")"

/* The public form of the version, with the milestone suffix cut off: "0.5.27". */
const char *emberix_version_public(void);
/* What the desktop, the about panel and the shell show: "0.5.27 ALPHA". */
const char *emberix_version_label(void);

#endif
