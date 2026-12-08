#!/usr/bin/env python3
"""Generate foreground masks for a job's photos (optional background removal).

Turntable captures keep the camera and the room still while the object spins.
COLMAP then matches the static background across every photo, decides the
camera never moved, and the trained splat comes out flat. Masking the
background out leaves only the object's features, so the object's rotation
reads as the camera orbiting it.

The photos themselves are never modified (COLMAP's single shared camera needs
every image at the same size). Instead two mask sets are written, white =
object (keep), black = background (ignore):

  --colmap-out  <name>.<ext>.png   COLMAP's --ImageReader.mask_path naming
  --brush-out   <stem>.png         Brush picks up <dataset>/masks/<stem>.png
                                   and ignores masked pixels in training

Segmentation uses rembg (pip install -r tools/requirements.txt). The model
(~170 MB) is downloaded to ~/.u2net on first use. It runs on an NVIDIA GPU
when onnxruntime-gpu is installed (packages/start.bat picks it), else on the
CPU.

Progress / errors go to stderr for pipeline.js to parse:
    "PROGRESS mask <0..1>" and "ERROR: <message>"

Usage:
    python make_masks.py <images_dir> --colmap-out <dir> --brush-out <dir>
        [--model isnet-general-use] [--dilate 0.01] [--brush-erode 1]
"""

from __future__ import annotations

import argparse
import os
import sys

IMAGE_EXTS = (".jpg", ".jpeg", ".png")

# A mask covering less than this fraction of the photo almost certainly means
# segmentation missed the object; that photo is left unmasked instead.
MIN_COVERAGE = 0.01

# rembg's models look at the photo squashed to at most 1024x1024. Shrinking it
# that far ourselves (with a fast filter) and scaling the mask back up skips
# rembg's slow LANCZOS resizes of the full photo, which take longer than the
# model itself on a GPU.
MODEL_SIZE = 1024

# Pixels Brush's mask is shrunk by (see clean_mask): enough to drop the edge
# pixels that blend the object with the background, little enough to keep thin
# parts such as antennas.
BRUSH_ERODE_PX = 1
# Holes in the object's mask smaller than this fraction of the photo are filled
# in Brush's mask (segmentation slips); larger ones are left as background.
BRUSH_MAX_HOLE = 0.0005


def eprint(*args: object) -> None:
    print(*args, file=sys.stderr, flush=True)


def fail(message: str) -> None:
    eprint(f"ERROR: {message}")
    sys.exit(1)


def progress(fraction: float) -> None:
    eprint(f"PROGRESS mask {max(0.0, min(1.0, fraction)):.3f}")


def require_deps():
    try:
        import cv2  # noqa: F401
        import numpy  # noqa: F401
        from PIL import Image  # noqa: F401
        from rembg import new_session, remove  # noqa: F401
    except ImportError as err:
        if (err.name or "").startswith("onnxruntime"):
            fail(
                "Background removal needs onnxruntime. Run: pip install onnxruntime "
                '(or on an NVIDIA GPU: pip install "onnxruntime-gpu[cuda,cudnn]")'
            )
        fail(
            f"Background removal needs extra Python packages ({err.name} missing). "
            "Run: pip install -r tools/requirements.txt"
        )


def load_session(model: str):
    """A rembg session on the GPU when onnxruntime-gpu can use it, else the CPU."""
    import onnxruntime as ort
    from rembg import new_session

    if "CUDAExecutionProvider" in ort.get_available_providers():
        # Load the CUDA / cuDNN DLLs from the nvidia-* pip packages
        # (onnxruntime-gpu[cuda,cudnn]). Harmless if they're installed system-wide.
        try:
            ort.preload_dlls()
        except Exception as err:
            eprint(f"Could not preload the CUDA libraries ({err}); trying anyway.")
        providers = ["CUDAExecutionProvider", "CPUExecutionProvider"]
    else:
        providers = ["CPUExecutionProvider"]
    session = new_session(model, providers=providers)
    # onnxruntime quietly falls back to the CPU if CUDA fails to start.
    used = session.inner_session.get_providers()[0]
    eprint("Segmenting on the " + ("GPU (CUDA)" if used == "CUDAExecutionProvider" else "CPU"))
    return session


def clean_mask(alpha, dilate_frac: float, brush_erode_px: int):
    """Threshold rembg's soft alpha, keep the main object, and return
    (colmap_mask, brush_mask).

    Small specks (stray background bits rembg kept) are dropped by keeping only
    connected components at least 10% the size of the largest one. Holes are
    filled so texture inside the object is never masked.

    COLMAP's mask is grown a little, which keeps the silhouette edge, where many
    good features sit, inside it. Brush's mask is NOT grown: Brush trains every
    pixel inside it as part of the object (--alpha-mode transparent), so a grown
    mask bakes a band of floor / wall colour around the object into the splat,
    seen as a pale cloudy outline. It is shrunk by brush_erode_px instead, to
    leave out the edge pixels that blend object and background. For the same
    reason Brush's mask only fills small holes (segmentation slips inside the
    object): large ones are background seen through a gap in the object (between
    legs, inside a handle), which would otherwise train into a cloud of floor.
    """
    import cv2
    import numpy as np

    binary = (alpha >= 128).astype(np.uint8)
    count, labels, stats, _ = cv2.connectedComponentsWithStats(binary, connectivity=8)
    if count > 1:
        areas = stats[1:, cv2.CC_STAT_AREA]
        keep = 1 + np.flatnonzero(areas >= 0.1 * areas.max())
        binary = np.isin(labels, keep).astype(np.uint8)

    contours, _ = cv2.findContours(binary, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
    filled = np.zeros_like(binary)
    cv2.drawContours(filled, contours, -1, 1, thickness=cv2.FILLED)

    radius = max(1, round(dilate_frac * min(filled.shape)))
    kernel = cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (2 * radius + 1, 2 * radius + 1))
    colmap_mask = cv2.dilate(filled, kernel) * 255

    # Holes = what filling added. Only the small ones go into Brush's mask.
    brush_mask = binary.copy()
    hole_count, hole_labels, hole_stats, _ = cv2.connectedComponentsWithStats(filled - binary, connectivity=4)
    if hole_count > 1:
        small = 1 + np.flatnonzero(hole_stats[1:, cv2.CC_STAT_AREA] < BRUSH_MAX_HOLE * filled.size)
        brush_mask[np.isin(hole_labels, small)] = 1
    if brush_erode_px > 0:
        size = 2 * brush_erode_px + 1
        brush_mask = cv2.erode(brush_mask, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (size, size)))
    return colmap_mask, brush_mask * 255


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("images_dir")
    parser.add_argument("--colmap-out", required=True)
    parser.add_argument("--brush-out", required=True)
    parser.add_argument("--model", default="isnet-general-use")
    parser.add_argument(
        "--dilate", type=float, default=0.01,
        help="grow COLMAP's mask by this fraction of the shorter image side",
    )
    parser.add_argument(
        "--brush-erode", type=int, default=BRUSH_ERODE_PX,
        help="shrink Brush's mask by this many pixels (0 = rembg's own edge)",
    )
    args = parser.parse_args()

    require_deps()
    import numpy as np
    from PIL import Image, ImageOps
    from rembg import remove

    names = sorted(n for n in os.listdir(args.images_dir) if n.lower().endswith(IMAGE_EXTS))
    if not names:
        fail(f"No images found in {args.images_dir}")
    os.makedirs(args.colmap_out, exist_ok=True)
    os.makedirs(args.brush_out, exist_ok=True)

    eprint(f"Loading segmentation model {args.model} (downloads on first use)...")
    try:
        session = load_session(args.model)
    except Exception as err:  # network / model download problems
        fail(f"Could not load background-removal model {args.model}: {err}")
    progress(0)

    unmasked = 0
    for i, name in enumerate(names):
        # exif_transpose: phone photos are often stored sideways with an EXIF
        # rotation. COLMAP reads the raw pixel grid, so the mask must match
        # the raw (un-rotated) size -- segment the upright view, then undo it.
        with Image.open(os.path.join(args.images_dir, name)) as raw:
            raw_size = raw.size
            upright = ImageOps.exif_transpose(raw).convert("RGB")
            orientation = raw.getexif().get(0x0112, 1)

        small = upright
        if max(upright.size) > MODEL_SIZE:
            small = upright.resize(
                (min(upright.width, MODEL_SIZE), min(upright.height, MODEL_SIZE)),
                Image.BILINEAR, reducing_gap=2.0,
            )
        alpha = remove(small, session=session, only_mask=True).convert("L")
        alpha = np.asarray(alpha.resize(upright.size, Image.BILINEAR))
        colmap_mask, brush_mask = clean_mask(alpha, args.dilate, args.brush_erode)
        if colmap_mask.mean() / 255 < MIN_COVERAGE:
            eprint(f"WARNING: no object found in {name}; leaving it unmasked")
            colmap_mask[:] = 255
            brush_mask[:] = 255
            unmasked += 1

        # Undo the EXIF rotation so the masks line up with the stored pixels.
        undo = {3: Image.Transpose.ROTATE_180, 6: Image.Transpose.ROTATE_90,
                8: Image.Transpose.ROTATE_270}.get(orientation)

        def to_stored(mask, undo=undo, raw_size=raw_size):
            out = Image.fromarray(mask.astype(np.uint8), mode="L")
            if undo is not None:
                out = out.transpose(undo)
            if out.size != raw_size:
                out = out.resize(raw_size, Image.NEAREST)
            return out

        to_stored(colmap_mask).save(os.path.join(args.colmap_out, f"{name}.png"))
        to_stored(brush_mask).save(os.path.join(args.brush_out, f"{os.path.splitext(name)[0]}.png"))
        progress((i + 1) / len(names))

    if unmasked == len(names):
        fail("Background removal could not find the object in any photo.")
    eprint(f"Masked {len(names) - unmasked}/{len(names)} images")


if __name__ == "__main__":
    main()
