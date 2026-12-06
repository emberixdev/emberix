# The Emberix mark

One mark, used everywhere: a checkered flag with the word EMBER on it. There is no flame in the
mark at any size; the word is the mark. It is drawn from the size it is
given by `mark_draw()` in `kernel/gui/mark.c`, so there is no image inside the system to keep in
step, and the same code produces the PNG assets in `media/mark/`.

## Proportions

Chosen for the smallest size first, because 16 px is where a detailed flag turns to grey mush:

* a pole two pixels wide at 16 px and wider as the size grows, showing above and below the cloth;
* a real grid of squares, starting dark at the top left so it never merges into the light pole: six
  columns and five rows at 64 px and above, four and four below that, so the checker is never a
  token row of squares;
* two full rows of checker above the word and one below it, counted in whole squares, so the band
  never cuts a square in half. The band is a solid plate across the cloth with the word knocked out
  of it, and it is only as tall as the rows it was given. Where the cloth is too short for that
  (16 px) the band takes the whole cloth and the checker gives way to the word;
* the face is the 8 x 16 bitmap face where the band can hold it, and a 3 x 5 face below that, where
  five rows are the least that keeps E, M, B and R apart. The order is fixed: EMBER, then EMBR,
  then EMR, and a form is only skipped when the height it can reach is less than two thirds of the
  height the best form reaches. Heights are compared in pixels, not in scales, because the two
  faces scale differently. So 512 px sets EMBER in the 8 x 16 face, 48 px sets EMBR in the same
  face at one pixel per font pixel, and 32 and 16 px fall back to EMR in the 3 x 5 face;
* one font pixel of tracking between letters in the 8 x 16 face, because without it the M crowds
  the E and the word reads as a block;
* the flutter: `mark_draw_wave()` draws the same cloth displaced by one travelling wave across its
  width, pinned at the pole and growing from 30% of the amplitude there to full at the free end, with
  every column moved by a whole number of pixels, so the band and the word ride the fabric and every
  edge stays hard. The amplitude is a twenty-fourth of the drawn size. Below `MARK_WAVE_MIN` (64 px)
  the wave is not worth its pixels and the mark stays flat, so the taskbar orb, the 16, 32 and 48 px
  assets and every small icon keep the still word. The wave is used on the about-panel badge, the
  desktop watermark and the 256 and 512 px assets (`mark-256-wave.png`, `mark-512-wave.png`,
  `social-preview-wave.png`);
* no antialiasing anywhere: every edge lands on a whole pixel.

## Colourways

| name | cloth | band and word | used on |
| --- | --- | --- | --- |
| `mark_ink_dark` | navy `#0B1B2B` and white checks, white pole | pale blue band `#DCE6F1`, navy word `#0B1B2B` | light and mid-blue backgrounds, the start orb, the square PNG assets |
| `mark_ink_bright` | blue `#2E5C8A` and white checks, white pole | pale blue band `#DCE6F1`, near-black word `#14202E` | dark backgrounds: the social preview, the flipped assets |

The desktop watermark uses neither colourway. Its ink is mixed from the wallpaper under it, toward
white on a dark field and toward black on a light one, and the word is the wallpaper itself knocked
out of the band - so the same drawing reads on the blue Ember gradient and on the pale sky of the
Graphite photograph, and a new theme's picture needs no new table of colours.

## Assets

`media/mark/` holds square PNGs rendered by `tools/mkmark.c`:

| file | size | use |
| --- | --- | --- |
| `mark-16.png` | 16 x 16 | taskbar and window icons; EMR in the 3 x 5 face, the cloth itself is the band |
| `mark-32.png` | 32 x 32 | large icons |
| `mark-48.png` | 48 x 48 | shell and file listing; EMBR in the 8 x 16 face |
| `mark-256.png` | 256 x 256 | artwork |
| `mark-512.png` | 512 x 512 | the GitHub organisation avatar |
| `mark-256-flip.png`, `mark-512-flip.png` | 256, 512 | the flipped colourway on a light plate |

Regenerate them with:

```
make mark-assets
```

which builds `build/tools/mkmark` from the same `mark.c` the kernel uses, writes PPMs and converts
them to PNG. Nothing here is copied from anyone: the geometry is ours and the only inputs are
`gui_fill_rect()` and the tree's own bitmap face.

## The version label

`0.5.26 ALPHA` - the public form of `EMBERIX_VERSION` (`emberix_version_public()` cuts the
milestone suffix off) plus the stage. It is drawn by `mark_label()` in the same file, in the
tree's 8x16 bitmap face scaled by whole blocks, all caps, with a hard shadow behind it: the look
of an old game's frame counter, not a smoothed UI font. It appears over the desktop's bottom right
corner and, larger, in the about panel.
