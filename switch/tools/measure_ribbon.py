#!/usr/bin/env python3
"""Measure the Original-background ribbon in a screenshot.

Desktop reference frames and Switch captures are compared by numbers instead of
by eye: band position/thickness, tilt, filament count, band/core colour and the
number of sparkles. Decoding uses ImageMagick (`identify`/`convert`), so no PIL
or numpy is required.

Usage:
    python3 switch/tools/measure_ribbon.py IMAGE [IMAGE ...]

Output is one JSON object per image. All values are image pixels. The analysed
columns sit right of the menu text (x = 52..92 % of the width) and below the
icon row (y >= 40 %), the part of the frame where both the desktop reference
and the Switch captures show only background, ribbon and particles.
"""

import json
import subprocess
import sys

# Analysis window, in fractions of the frame.
X0, X1 = 0.52, 0.92
Y0 = 0.40
COLUMNS = 21


def identify(path):
    out = subprocess.run(
        ["identify", "-format", "%w %h", path],
        check=True, capture_output=True, text=True).stdout.split()
    return int(out[0]), int(out[1])


def load_rgb(path):
    w, h = identify(path)
    raw = subprocess.run(["convert", path, "-depth", "8", "rgb:-"],
                         check=True, capture_output=True).stdout
    if len(raw) != w * h * 3:
        raise SystemExit(f"{path}: expected {w*h*3} bytes, got {len(raw)}")
    return w, h, raw


def luma_at(raw, index):
    return (0.2126 * raw[3 * index] + 0.7152 * raw[3 * index + 1] +
            0.0722 * raw[3 * index + 2])


def smooth3(values):
    out = []
    for i, value in enumerate(values):
        a = values[i - 1] if i > 0 else value
        c = values[i + 1] if i + 1 < len(values) else value
        out.append((a + value + c) / 3.0)
    return out


def smooth_box1d(values, radius):
    """1D box blur with clamped edges (prefix sums)."""
    n = len(values)
    prefix = [0.0] * (n + 1)
    acc = 0.0
    for i, value in enumerate(values):
        acc += value
        prefix[i + 1] = acc
    out = []
    for i in range(n):
        a = i - radius
        if a < 0:
            a = 0
        b = i + radius
        if b > n - 1:
            b = n - 1
        out.append((prefix[b + 1] - prefix[a]) / (b - a + 1))
    return out


def box_blur(w, h, src, radius):
    """Separable box blur with clamped edges (prefix-sum passes)."""
    tmp = [0.0] * (w * h)
    for y in range(h):
        row = y * w
        prefix = [0.0] * (w + 1)
        acc = 0.0
        for x in range(w):
            acc += src[row + x]
            prefix[x + 1] = acc
        for x in range(w):
            x0 = x - radius
            if x0 < 0:
                x0 = 0
            x1 = x + radius
            if x1 > w - 1:
                x1 = w - 1
            tmp[row + x] = (prefix[x1 + 1] - prefix[x0]) / (x1 - x0 + 1)
    out = [0.0] * (w * h)
    for x in range(w):
        prefix = [0.0] * (h + 1)
        acc = 0.0
        for y in range(h):
            acc += tmp[y * w + x]
            prefix[y + 1] = acc
        for y in range(h):
            y0 = y - radius
            if y0 < 0:
                y0 = 0
            y1 = y + radius
            if y1 > h - 1:
                y1 = h - 1
            out[y * w + x] = (prefix[y1 + 1] - prefix[y0]) / (y1 - y0 + 1)
    return out


def local_maxima(profile, floor, prominence, merge=2):
    peaks = []
    for i in range(1, len(profile) - 1):
        value = profile[i]
        if value < floor:
            continue
        if value < profile[i - 1] or value < profile[i + 1]:
            continue
        left = value
        j = i - 1
        while j >= 0 and profile[j] <= value:
            left = min(left, profile[j])
            j -= 1
        right = value
        j = i + 1
        while j < len(profile) and profile[j] <= value:
            right = min(right, profile[j])
            j += 1
        if value - max(left, right) < prominence:
            continue
        if peaks and i - peaks[-1] <= merge:
            if value > profile[peaks[-1]]:
                peaks[-1] = i
            continue
        peaks.append(i)
    return peaks


def analyse(path):
    w, h, raw = load_rgb(path)
    x0 = int(w * X0)
    x1 = int(w * X1)
    y_start = int(h * Y0)
    columns = [x0 + int((x1 - x0) * k / (COLUMNS - 1)) for k in range(COLUMNS)]

    tops = []
    bottoms = []
    centres = []
    centre_xs = []
    peak_rows = []
    heights = []
    filaments = []
    band_pixels = []
    rgb = [0.0, 0.0, 0.0]

    # Per-column moments of (luma - background). The standard deviation is a
    # robust band thickness: unlike a threshold extent it is not thrown off by
    # one faint or one bright filament.
    for x in columns:
        profile = [luma_at(raw, y * w + x) for y in range(y_start, h)]
        profile = smooth3(profile)
        # Vertical high-pass: removes the month gradient so the moments below
        # describe the ribbon only.
        hp_col = [value - blurred for value, blurred in
                  zip(profile, smooth_box1d(profile, 40))]
        peak = max(hp_col)
        if peak < 8.0:
            continue
        threshold = 0.20 * peak
        i = hp_col.index(peak)
        top = i
        while top > 0 and hp_col[top - 1] > threshold:
            top -= 1
        bottom = i
        while bottom < len(hp_col) - 1 and hp_col[bottom + 1] > threshold:
            bottom += 1
        if bottom - top < 3:
            continue
        weight = [max(0.0, value) for value in hp_col[top:bottom + 1]]
        total = sum(weight)
        if total <= 0.0:
            continue
        mean = sum(k * value for k, value in enumerate(weight)) / total
        variance = sum((k - mean) ** 2 * value
                       for k, value in enumerate(weight)) / total
        tops.append(top + y_start)
        bottoms.append(bottom + y_start)
        centres.append(mean + top + y_start)
        centre_xs.append(x)
        peak_rows.append(i + y_start)
        heights.append(variance ** 0.5)
        filaments.append(len(local_maxima(hp_col[top:bottom + 1],
                                          0.35 * peak, 0.05 * peak)))
        for k in range(top, bottom + 1):
            if hp_col[k] > threshold:
                index = (k + y_start) * w + x
                band_pixels.append(index)
                rgb[0] += raw[3 * index]
                rgb[1] += raw[3 * index + 1]
                rgb[2] += raw[3 * index + 2]

    count = max(1, len(band_pixels))

    # Sparkles: small, round, bright blobs. A radius-6 high-pass removes the
    # smooth month gradient and the ribbon's broad glow; the size/aspect filter
    # then rejects the long thin filaments. Identical parameters are applied to
    # the desktop reference and the port captures.
    luma = [luma_at(raw, i) for i in range(w * h)]
    hp = [value - blurred for value, blurred in
          zip(luma, box_blur(w, h, luma, 6))]
    mask = bytearray(w * h)
    for y in range(y_start, h):
        for x in range(x0, x1):
            index = y * w + x
            if hp[index] >= 18.0:
                mask[index] = 1
    seen = bytearray(w * h)
    specks = 0
    speck_pixels = 0
    for start in range(y_start * w, h * w):
        if not mask[start] or seen[start]:
            continue
        stack = [start]
        seen[start] = 1
        size = 0
        min_x = max_x = start % w
        min_y = max_y = start // w
        peak = 0.0
        while stack:
            index = stack.pop()
            size += 1
            peak = max(peak, hp[index])
            px, py = index % w, index // w
            min_x, max_x = min(min_x, px), max(max_x, px)
            min_y, max_y = min(min_y, py), max(max_y, py)
            for neighbour in ((index - 1) if px > x0 else -1,
                              (index + 1) if px + 1 < x1 else -1,
                              index - w if py > y_start else -1,
                              index + w if py + 1 < h else -1):
                if neighbour >= 0 and mask[neighbour] and not seen[neighbour]:
                    seen[neighbour] = 1
                    stack.append(neighbour)
        box_w = max_x - min_x + 1
        box_h = max_y - min_y + 1
        if 2 <= size <= 80 and box_w <= 9 and box_h <= 9 and peak >= 25.0:
            specks += 1
            speck_pixels += size

    # Core colour: the brightest row of each column (the specular crest), not the
    # moment centre, which can fall between two filaments.
    core = [0.0, 0.0, 0.0]
    core_count = 0
    for x, peak_row in zip(centre_xs, peak_rows):
        for y in range(peak_row - 1, peak_row + 2):
            index = y * w + x
            core[0] += raw[3 * index]
            core[1] += raw[3 * index + 1]
            core[2] += raw[3 * index + 2]
            core_count += 1
    core_count = max(1, core_count)

    left = centres[0] if centres else 0.0
    right = centres[-1] if centres else 0.0
    return {
        "image": path,
        "width": w,
        "height": h,
        "columns": len(centres),
        "band_top_y": min(tops) if tops else 0,
        "band_bottom_y": max(bottoms) if bottoms else 0,
        "band_centre_y": round(sum(centres) / len(centres), 1) if centres else 0,
        "band_sigma_px": round(sum(heights) / len(heights), 1) if heights else 0,
        "band_sigma_min": round(min(heights), 1) if heights else 0,
        "band_sigma_max": round(max(heights), 1) if heights else 0,
        "tilt_px": round(right - left, 1),
        "filaments_per_column": round(sum(filaments) / len(filaments), 1)
        if filaments else 0,
        "band_rgb": [round(rgb[0] / count, 1), round(rgb[1] / count, 1),
                     round(rgb[2] / count, 1)],
        "core_rgb": [round(core[0] / core_count, 1),
                     round(core[1] / core_count, 1),
                     round(core[2] / core_count, 1)],
        "band_pixels": len(band_pixels),
        "specks": specks,
        "speck_pixels": speck_pixels,
    }


def summarise(results):
    keys = ["band_sigma_px", "tilt_px", "filaments_per_column",
            "band_centre_y", "band_pixels", "specks"]
    summary = {"images": len(results)}
    for key in keys:
        values = [item[key] for item in results if key in item]
        if not values:
            continue
        summary[key] = {
            "mean": round(sum(values) / len(values), 1),
            "min": min(values),
            "max": max(values),
        }
    cores = [item["core_rgb"] for item in results]
    summary["core_rgb"] = [round(sum(c[i] for c in cores) / len(cores), 1)
                           for i in range(3)]
    return summary


def main(argv):
    if len(argv) < 2:
        raise SystemExit(__doc__)
    if argv[1] == "--summary":
        results = [analyse(path) for path in argv[2:]]
        print(json.dumps(summarise(results), ensure_ascii=False))
        return
    for path in argv[1:]:
        print(json.dumps(analyse(path), ensure_ascii=False))


if __name__ == "__main__":
    main(sys.argv)
