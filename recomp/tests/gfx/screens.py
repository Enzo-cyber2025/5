#!/usr/bin/env python3
"""Screens of the original and of the translated program, checked against the saved frame.

    screens.py <report-dir>

Reads the screenshot bursts left by the CI jobs:
    wine-shot-NN.png      the PC screen while the ORIGINAL x86-64 .exe runs (Wine, Vulkan)
    android-shot-NN.png   the Android screen while the TRANSLATED program runs (APK, Vulkan)
and the frame the original program saved (original-frame_045.png). Every shot is searched
for that frame, pixel by pixel. Writes tela-original-x86.png, tela-traduzido-android.png,
telas-lado-a-lado.png and screens.json, and removes the bursts.
"""
import glob
import json
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

W, H = 640, 360


def load(p):
    return np.asarray(Image.open(p).convert("RGB")).astype(np.int16)


def find_frame(shot, ref):
    """Best placement of ref (W x H) inside shot at an integer scale. Returns a dict or None."""
    sh, sw = shot.shape[:2]
    scale = min(sw // W, sh // H)
    if scale < 1:
        return None
    dw, dh = W * scale, H * scale
    half = scale // 2
    best = None
    probe_rows = [60, 200, 230, 300]          # rows with a lot of horizontal detail
    for oy in range(0, sh - dh + 1):
        ys = [oy + r * scale + half for r in probe_rows]
        strip = shot[ys, :, :]                # rows of the shot that would hold the probe rows
        for ox in range(0, sw - dw + 1):
            cand = strip[:, ox + half: ox + dw: scale, :]
            same = np.all(cand == ref[probe_rows], axis=2).mean()
            if best is None or same > best[0]:
                best = (same, ox, oy)
    same, ox, oy = best
    region = shot[oy + half: oy + dh: scale, ox + half: ox + dw: scale, :]
    diff = np.any(region != ref, axis=2)
    n = int(diff.sum())
    res = {"scale": scale, "x": int(ox), "y": int(oy), "pixels": W * H, "different_pixels": n,
           "largest_channel_difference": int(np.abs(region - ref).max())}
    if n:
        ys, xs = np.nonzero(diff)
        res["different_area_in_frame"] = {"x0": int(xs.min()), "y0": int(ys.min()), "x1": int(xs.max()), "y1": int(ys.max())}
    return res


def pick(report, pattern, ref):
    results = []
    for p in sorted(glob.glob(os.path.join(report, pattern))):
        try:
            r = find_frame(load(p), ref)
        except Exception as e:           # truncated screenshot
            r = None
            print("skip", p, e)
        if r:
            r["file"] = os.path.basename(p)
            results.append((r["different_pixels"], p, r))
    results.sort(key=lambda t: t[0])
    return results


def font(size):
    for p in ("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"):
        if os.path.exists(p):
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def verdict(r):
    if r is None:
        return "quadro 045 nao encontrado na tela"
    if r["different_pixels"] == 0:
        return "quadro 045: %d de %d pixels iguais ao quadro salvo pelo original" % (r["pixels"], r["pixels"])
    return "quadro 045: %d de %d pixels iguais ao quadro salvo pelo original" % (r["pixels"] - r["different_pixels"], r["pixels"])


def main():
    report = sys.argv[1]
    refp = os.path.join(report, "original-frame_045.png")
    out = {"reference": "original-frame_045.png (frame saved by the original x86-64 program)"}
    if not os.path.exists(refp):
        out["error"] = "no reference frame"
        json.dump(out, open(os.path.join(report, "screens.json"), "w"), indent=1)
        return 0
    ref = load(refp)
    panels = []
    for key, pattern, name, title in (
            ("original_x86_wine", "wine-shot-*.png", "tela-original-x86.png", "ORIGINAL  -  .exe Windows x86-64 + Vulkan, no PC (Wine)"),
            ("translated_android", "android-shot-*.png", "tela-traduzido-android.png", "TRADUZIDO  -  APK Android + Vulkan (emulador)")):
        found = pick(report, pattern, ref)
        shots = sorted(glob.glob(os.path.join(report, pattern)))
        info = {"shots": len(shots), "shots_showing_the_frame_exactly": sum(1 for d, _, _ in found if d == 0)}
        if found:
            _, p, r = found[0]
            info["chosen"] = r
            Image.open(p).convert("RGB").save(os.path.join(report, name), optimize=True)
            info["saved_as"] = name
            panels.append((title, verdict(r), Image.open(p).convert("RGB")))
            # one more shot from the middle of the animation, to show that it is moving
            moving = [t for t in found if W * H // 50 < t[0] < W * H * 6 // 10]
            if moving:
                other = name.replace(".png", "-em-movimento.png")
                Image.open(moving[len(moving) // 2][1]).convert("RGB").save(os.path.join(report, other), optimize=True)
                info["moving_shot"] = other
        out[key] = info
        for p in shots:
            os.remove(p)
    if len(panels) == 2:
        ph = 540
        imgs = []
        for title, sub, im in panels:
            w = round(im.width * ph / im.height)
            imgs.append((title, sub, im.resize((w, ph), Image.NEAREST if im.height < ph else Image.LANCZOS)))
        gap, top = 24, 84
        total = sum(i.width for _, _, i in imgs) + gap * 3
        sheet = Image.new("RGB", (total, ph + top + gap), (18, 20, 26))
        d = ImageDraw.Draw(sheet)
        x = gap
        for title, sub, im in imgs:
            d.text((x, 16), title, fill=(255, 255, 255), font=font(24))
            d.text((x, 50), sub, fill=(120, 220, 140) if "%d de %d" % (W * H, W * H) in sub else (240, 200, 90), font=font(17))
            sheet.paste(im, (x, top))
            x += im.width + gap
        sheet.save(os.path.join(report, "telas-lado-a-lado.png"), optimize=True)
        out["side_by_side"] = "telas-lado-a-lado.png"
    json.dump(out, open(os.path.join(report, "screens.json"), "w"), indent=1)
    print(json.dumps(out, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
