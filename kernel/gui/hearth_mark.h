/* SPDX-License-Identifier: Apache-2.0
 *
 * The Hearth mark: the four-point spark the user chose for the shell. White only, on an alpha
 * mask, so it blits onto whatever is behind it and carries no colour of its own.
 */
/* Hearth mark - 4-point spark, 16x16 alpha mask.
 * White on any background: blit as white with this as the alpha channel.
 * Generated to match the reference the user approved. */
#ifndef EMBERIX_GUI_HEARTH_MARK_H
#define EMBERIX_GUI_HEARTH_MARK_H
static const unsigned char hearth_mark16_alpha[16][16] = {
    {  0,  0,  0,  0,  0,  0,  0,  8,  8,  0,  0,  0,  0,  0,  0,  0},
    {  0,  0,  0,  0,  0,  2,  0, 44, 44,  0,  2,  0,  0,  0,  0,  0},
    {  0,  0,  0,  0,  0,  4,  1,105,105,  1,  4,  0,  0,  0,  0,  0},
    {  0,  0,  0,  0,  0,  6,  0,176,176,  0,  6,  0,  0,  0,  0,  0},
    {  0,  0,  0,  0,  4,  0, 29,243,243, 29,  0,  4,  0,  0,  0,  0},
    {  0,  1,  3,  6,  0, 80,219,254,254,219, 80,  0,  6,  3,  1,  0},
    {  0,  0,  0,  0, 30,225,255,252,252,255,225, 30,  0,  0,  0,  0},
    {  8, 39, 99,169,241,255,252,255,255,252,255,241,169, 99, 39,  8},
    {  9, 40, 99,170,241,255,252,255,255,252,255,241,170, 99, 40,  9},
    {  0,  0,  0,  0, 30,225,255,252,252,255,225, 30,  0,  0,  0,  0},
    {  0,  1,  3,  6,  0, 80,219,254,254,219, 80,  0,  6,  3,  1,  0},
    {  0,  0,  0,  0,  4,  0, 29,243,243, 29,  0,  4,  0,  0,  0,  0},
    {  0,  0,  0,  0,  0,  6,  0,176,176,  0,  6,  0,  0,  0,  0,  0},
    {  0,  0,  0,  0,  0,  4,  1,105,105,  1,  4,  0,  0,  0,  0,  0},
    {  0,  0,  0,  0,  0,  2,  0, 44, 44,  0,  2,  0,  0,  0,  0,  0},
    {  0,  0,  0,  0,  0,  0,  0,  8,  8,  0,  0,  0,  0,  0,  0,  0},
};
#endif
