---
name: icon-review
description: Review UI icons for uneven size, visual weight, alignment, clipping or spacing. Compare clean screenshots, horizontal and vertical guides, and a blurred squint test.
---

# Review icons at display size

Start with the interface at its intended size. Keep a clean copy of every
candidate before adding guides or blur. A mockup can settle a design choice;
repeat the review on the rendered build before calling the change verified.

## Capture a controlled comparison

1. Use the project's private-data-safe screenshot path. In Switchblade, run
   from the repository root with `--demo` and headless rendering only.
   Use `--help` for modes. In a POSIX shell or Git Bash, set `bin` to the
   built executable (`.build/win/switchblade.com` for the Windows CLI). For example:

   ```sh
   bin=./.build/switchblade
   review=$(mktemp -d)
   "$bin" --demo --headless-query "timer" --headless-render "$review/clean.png"
   ```

   Change the query to exercise the target. Verify which artwork appeared:
   demo renders can show a fallback for sites whose favicons require a fetch.
   Keep demo isolation intact. Use a bundled asset or label a mockup explicitly.
2. Include a round mark with a cutout, a dense mark and a wide thin one.
   Show the same marks in each placement, such as a search pill and its
   result row. Include adjacent text, badges and the container edges.
3. Match query, selection, theme, scale, crop and animation state between
   versions. Record pixels per point. Keep the same crop for every variant;
   independently trimming each icon hides alignment errors.

## Measure the visible artwork

- Check the source, rasterized mark and final composite. A square tile over
  a circular rim can leave arcs even when the source is intact. Check masks,
  double padding, clipping, tint and background contrast before editing art.
- For transparent artwork, measure the bounds at 50% alpha. For a screenshot,
  compare the mark against its local background, excluding the label and
  frame. Use the same threshold across candidates. Divide pixel distances by
  the capture scale to report logical units.
- Fit the longest visible side to one target per placement. Scale uniformly,
  center the visible bounds in the slot and keep the hit target fixed. If a
  stroke changes, measure and fit again. Preserve brand proportions and
  respect the asset's usage terms.
- Measure both horizontal gaps: container inner edge to first visible icon
  pixel, and last icon edge to first visible text edge. Check the shared text
  column, trailing actions and truncation before shifting a title and badge.
  Change one variable per comparison.

## Squint, then check alignment

1. Compare originals and candidates sharp, then blur each complete crop with
   the same Gaussian sigma. Start at 2 pt (4 px at 2×). Look for marks that
   disappear, dominate, drift or merge with their label. For equal-sized
   monochrome icons, summed absolute luminance difference from the background
   inside the icon slot helps explain differences in weight. Treat it as a
   diagnostic: forcing equal totals can make a wide letter oversized.
2. On separate copies of **both** sharp and blurred images, draw thin horizontal
   rules across icon and label at the capital letter's top, midpoint and
   bottom. Add the intended icon box's top, bottom and vertical edges. Draw
   guides **after** blurring. Use identical coordinates for each version of
   the same placement.
3. Compare the outer contour to the text midpoint. A gap at the bottom of a
   circle shifts its center of mass upward. Centering by mass alone can push
   the circle too low. Check small optical corrections at 1× and 2× with
   guides removed. Keep text and neighboring controls stationary during this pass.

For example, this produces a sharp/blurred pair from one 2× capture with
FFmpeg. Substitute the measured top, midpoint and bottom **pixel** coordinates
of the capital and the target icon box (`x`, `y`, `width`, `height`).
Use the capture directory from above in the same shell. Make a new directory
for each version. This command replaces only the derived guide sheet.

```sh
rules='drawbox=x=0:y=46:w=iw:h=1:c=orange@0.7:t=fill,drawbox=x=0:y=56:w=iw:h=1:c=pink@0.7:t=fill,drawbox=x=0:y=66:w=iw:h=1:c=orange@0.7:t=fill,drawbox=x=43:y=42:w=28:h=28:c=cyan@0.8:t=1'
ffmpeg -nostdin -y -i "$review/clean.png" -filter_complex \
  "[0:v]format=rgba,split[a][b];[a]${rules}[sharp];[b]gblur=sigma=4:steps=3,${rules}[soft];[sharp][soft]hstack" \
  -frames:v 1 -update 1 "$review/guides.png"
```

## Deliver the decision

- **Clean candidate:** always include a separate full-width preview with no
  rulers, labels, blur or comparison panels. Show it at normal viewing size.
- **Comparison:** pair before and after at the same scale. Include sharp and
  blurred views, with and without guides. Label the versions and units outside
  the UI. State which are mockups and which are native renders.
- **Recommendation:** give measured changes and remaining tradeoffs. For
  example, Switchblade's search mockup used 14 pt pill and 19 pt result marks.
  Moving the result title and badge 3 pt left reduced the gap from 13.5 to
  10.5 pt, matching the left inset. Derive targets from the component under review.
- After implementation, check selected and resting states, light and dark
  themes, long labels, fallbacks and supported display scales. Report any
  untested cases. Add geometry assertions where practical.
