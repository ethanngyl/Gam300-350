# `splat/SplatColorBake.h` / `SplatColorBake.cpp`

Gives the splats a mesh export turns into ellipsoids the colour the Gaussian splat **actually shows** at their position. Used by [SplatExporter](SplatExporter.md) when `ExportOptions::bakeColors` is on.

**Why:** the viewer draws an alpha blend of many overlapping splats, and training only makes that blend match the photos. A single splat's own colour can be far off: a dark splat and a bright one may average to the right red. A mesh can't blend, so ellipsoids coloured by their own splat show that spread as a blotchy patchwork. On the Clean sample, baking raised the match to the splat render from new angles from 21.9 dB to 27.7 dB PSNR (about 3.5× less colour error), and the export took 3.7 s instead of 1 s for 108k ellipsoids.

## `void BakeSplatColors(const std::vector<SplatVertex>& scene, std::vector<SplatVertex>& targets, const std::vector<float>& reach)`
- `scene`: every splat, faint ones included, so the render matches the viewport.
- `targets`: the splats that become ellipsoids. Their `color` is overwritten where they are seen.
- `reach[i]`: target *i*'s ellipsoid radius.

Steps:
1. **`ModelBounds`**: the per-axis median of the opaque (alpha > 0.5) splats' positions is the centre, and the 98th percentile of their distance from it is the radius.
2. **`BakeViews`**: 48 cameras looking at the centre from 2.6 radii away: 16 azimuths on each of three rings at −20°, 10° and 40° elevation, 640×640 pixels with a 50° field of view.
3. **`RenderView`** for each camera: EWA projection of every splat's 3D covariance (`R·S²·Rᵀ`) with a 0.3 px² low-pass, a 3σ footprint (splats wider than 48 px are skipped as haze), a depth sort, then **front-to-back** blending per pixel (alpha capped at 0.99, contributions under 1/255 skipped, a pixel finishes once its transmittance falls below 0.001). It keeps coverage-weighted colour and depth plus the coverage. Base colour only; view-dependent colour averages out over the views anyway.
4. For each target in each view: project its centre. It counts as **visible** when the pixel's coverage is at least 0.5 and the target lies within `max(2.5 · reach, 0.004 · radius)` of the rendered depth there. The rendered colour (colour ÷ coverage) is added with weight `0.2 + |normal · view direction|`, the normal being the rotation column of the target's smallest scale, so views facing its flat side count more.
5. Each target seen at least once gets its weighted average colour. Targets never seen (inside the model) keep their own.

**Threads:** views are split across up to 8 threads. Each has its own image buffers and colour sums, all allocated before any thread starts, so running out of memory throws `std::bad_alloc` to the export's handler instead of ending the program. If a thread can't be started, the calling thread renders its views.
