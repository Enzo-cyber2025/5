#!/usr/bin/env python3
"""Screens of the original and of the translated program, checked against the saved frame.

    screens.py <report-dir>

Reads the screenshot bursts left by the CI jobs:
    wine-shot-NN.png            the PC screen while the ORIGINAL x86-64 .exe runs (Wine, Vulkan)
    android-shot-NN.png         the Android emulator (x86_64) running the TRANSLATED program
    arm64-android-shot-NN.png   ARM64 Android running the TRANSLATED program
and the frame the original program saved (original-frame_045.png). The program shows its
640x360 frame enlarged to the largest 16:9 rectangle of its window (nearest pixel), so the
expected screen content is known exactly; every shot is searched for it, pixel by pixel.
Writes tela-*.png, telas-lado-a-lado*.png and screens.json, and removes the bursts.
"""
import glob
import json
import os
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

W, H = 640, 360
PROBE = [60, 200, 230, 300]        # frame rows with a lot of horizontal detail


def load(p):
    return np.asarray(Image.open(p).convert("RGB")).astype(np.int16)


def shown_size(ew, eh):
    """The rectangle the program blits to in a window of ew x eh (same arithmetic as the program)."""
    dw, dh = ew, ew * H // W
    if dh > eh:
        dh, dw = eh, eh * W // H
    return dw, dh


def find_frame(shot, ref, window):
    sh, sw = shot.shape[:2]
    extents = []
    for e in (window, (sw, sh)):
        if e and e not in extents and e[0] <= sw and e[1] <= sh:
            extents.append(e)
    best = None
    for ew, eh in extents:
        dw, dh = shown_size(ew, eh)
        if dw < W // 2 or dh < H // 2:
            continue
        xi = ((2 * np.arange(dw) + 1) * W) // (2 * dw)      # nearest source pixel of each screen pixel
        yi = ((2 * np.arange(dh) + 1) * H) // (2 * dh)
        up = ref[yi][:, xi]
        rows = [min(dh - 1, (2 * r + 1) * dh // (2 * H)) for r in PROBE]
        step = max(1, dw // W)
        want = up[rows][:, ::step]
        place = None
        for oy in range(0, sh - dh + 1):
            strip = shot[[oy + r for r in rows]]
            for ox in range(0, sw - dw + 1):
                same = np.all(strip[:, ox: ox + dw: step] == want, axis=2).mean()
                if place is None or same > place[0]:
                    place = (same, ox, oy)
        _, ox, oy = place
        region = shot[oy: oy + dh, ox: ox + dw]
        diff = np.any(region != up, axis=2)
        n = int(diff.sum())
        res = {"window": "%dx%d" % (ew, eh), "shown_at": {"x": int(ox), "y": int(oy), "width": int(dw), "height": int(dh)},
               "enlargement": round(dw / W, 4), "screen_pixels": int(dw * dh), "different_pixels": n,
               "largest_channel_difference": int(np.abs(region - up).max())}
        if n:
            ys, xs = np.nonzero(diff)
            res["different_area"] = {"x0": int(xs.min()), "y0": int(ys.min()), "x1": int(xs.max()), "y1": int(ys.max()),
                                     "note": "coordinates inside the shown rectangle"}
        if best is None or n / (dw * dh) < best["different_pixels"] / best["screen_pixels"]:
            best = res
    return best


def pick(report, pattern, ref, window):
    results = []
    for p in sorted(glob.glob(os.path.join(report, pattern))):
        try:
            r = find_frame(load(p), ref, window)
        except Exception as e:           # truncated screenshot
            r = None
            print("skip", p, e)
        if r:
            r["file"] = os.path.basename(p)
            results.append((r["different_pixels"] / r["screen_pixels"], p, r))
    results.sort(key=lambda t: t[0])
    return results


def font(size):
    for p in ("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf"):
        if os.path.exists(p):
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def verdict(r):
    return "quadro 045 na tela: %d de %d pixels iguais ao quadro salvo pelo original" % (r["screen_pixels"] - r["different_pixels"], r["screen_pixels"])


def sheet(report, name, panels):
    ph = 540
    imgs = []
    for title, r, im in panels:
        w = round(im.width * ph / im.height)
        imgs.append((title, r, im.resize((w, ph), Image.NEAREST if im.height < ph else Image.LANCZOS)))
    gap, top = 24, 84
    total = sum(i.width for _, _, i in imgs) + gap * (len(imgs) + 1)
    out = Image.new("RGB", (total, ph + top + gap), (18, 20, 26))
    d = ImageDraw.Draw(out)
    x = gap
    for title, r, im in imgs:
        d.text((x, 16), title, fill=(255, 255, 255), font=font(23))
        d.text((x, 50), verdict(r), fill=(120, 220, 140) if r["different_pixels"] == 0 else (240, 200, 90), font=font(16))
        out.paste(im, (x, top))
        x += im.width + gap
    out.save(os.path.join(report, name), optimize=True)


def main():
    report = sys.argv[1]
    refp = os.path.join(report, "original-frame_045.png")
    out = {"reference": "original-frame_045.png (frame saved by the original x86-64 program)"}
    if not os.path.exists(refp):
        out["error"] = "no reference frame"
        json.dump(out, open(os.path.join(report, "screens.json"), "w"), indent=1)
        return 0
    ref = load(refp)
    panels = {}
    for key, pattern, winfile, name, title in (
            ("original_x86_wine", "wine-shot-*.png", None, "tela-original-x86.png", "ORIGINAL  -  .exe Windows x86-64 + Vulkan, no PC (Wine)"),
            ("translated_android_emulator_x86_64", "android-shot-*.png", "android-window.txt", "tela-traduzido-android.png",
             "TRADUZIDO  -  APK Android + Vulkan (emulador x86_64)"),
            ("translated_android_arm64", "arm64-android-shot-*.png", "arm64-android-window.txt", "tela-traduzido-android-arm64.png",
             "TRADUZIDO  -  APK em Android ARM64 + Vulkan")):
        window = (W, H) if winfile is None else None      # on the PC the window is exactly the frame size
        if winfile and os.path.exists(os.path.join(report, winfile)):
            try:
                window = tuple(int(v) for v in open(os.path.join(report, winfile)).read().strip().split("x"))
            except ValueError:
                window = None
        shots = sorted(glob.glob(os.path.join(report, pattern)))
        if not shots:
            continue
        found = pick(report, pattern, ref, window)
        info = {"shots": len(shots), "shots_showing_the_frame_exactly": sum(1 for d, _, _ in found if d == 0)}
        if found:
            _, p, r = found[0]
            info["chosen"] = r
            Image.open(p).convert("RGB").save(os.path.join(report, name), optimize=True)
            info["saved_as"] = name
            panels[key] = (title, r, Image.open(p).convert("RGB"))
            # one more shot from the middle of the animation, to show that it is moving
            moving = [t for t in found if 0.02 < t[0] < 0.6]
            if moving:
                other = name.replace(".png", "-em-movimento.png")
                Image.open(moving[len(moving) // 2][1]).convert("RGB").save(os.path.join(report, other), optimize=True)
                info["moving_shot"] = other
        out[key] = info
        for p in shots:
            os.remove(p)
    for other, name in (("translated_android_emulator_x86_64", "telas-lado-a-lado.png"), ("translated_android_arm64", "telas-lado-a-lado-arm64.png")):
        if "original_x86_wine" in panels and other in panels:
            sheet(report, name, [panels["original_x86_wine"], panels[other]])
            out.setdefault("side_by_side", []).append(name)
    json.dump(out, open(os.path.join(report, "screens.json"), "w"), indent=1)
    print(json.dumps(out, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
