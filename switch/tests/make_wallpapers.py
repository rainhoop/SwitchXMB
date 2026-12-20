#!/usr/bin/env python3
"""Folders as Wallpaper Engine keeps them, made from nothing: make_wallpapers.py DIR"""
import json
import pathlib
import struct
import subprocess
import sys

out = pathlib.Path(sys.argv[1])


def project(name, **what):
    folder = out / name
    folder.mkdir(parents=True, exist_ok=True)
    subprocess.run(["convert", "-size", "192x192", what.pop("look"), str(folder / "preview.gif")], check=True)
    (folder / "project.json").write_text(json.dumps({"preview": "preview.gif", **what}, ensure_ascii=False), "utf-8")
    return folder


def text(value):
    raw = value.encode()
    return struct.pack("<I", len(raw)) + raw


def tex(kind, coded, width, height, data, sheet=None, packed=False, full=0):
    sheet = sheet or (width, height)
    head = b"TEXV0005\0TEXI0001\0" + struct.pack("<7i", kind, 2, *sheet, width, height, 0)
    return head + b"TEXB0003\0" + struct.pack("<iii5i", 1, coded, 1, *sheet, int(packed), full, len(data)) + data


def lz4(data):  # only literals, which is allowed
    size = len(data)
    if size < 15:
        return bytes([size << 4]) + data
    rest = size - 15
    return b"\xf0" + b"\xff" * (rest // 255) + bytes([rest % 255]) + data


def package(files):
    names, body = b"", b""
    for name, data in files.items():
        names += text(name) + struct.pack("<II", len(body), len(data))
        body += data
    return text("PKGV0018") + struct.pack("<I", len(files)) + names + body


film = project("100", look="plasma:#203a70-#80c0ff", title="Облака", type="video", file="clouds (1).mp4")
subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "testsrc2=size=1280x720:rate=60:duration=2",
                "-pix_fmt", "yuv420p", "-c:v", "libx264", str(film / "clouds (1).mp4")], check=True)
big = project("101", look="plasma:#402020-#ffb080", title="Huge", type="video", file="huge.mp4")
subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "lavfi", "-i", "color=c=red:size=3840x2160:rate=1:duration=1",
                "-pix_fmt", "yuv420p", "-c:v", "libx264", str(big / "huge.mp4")], check=True)
project("102", look="plasma:#203020-#a0ffa0", title="Page", type="Web", file="index.html")
project("103", look="plasma:#203020-#a0ffa0", title="Outside", type="video", file="../100/clouds (1).mp4")

scene = project("200", look="plasma:#103020-#f0e080", title="Лес", type="Scene", file="scene.json")
sky = subprocess.run(["convert", "-size", "960x540", "gradient:#1040a0-#f0a060", "png:-"], check=True, capture_output=True).stdout
# A DXT5 block: alpha 255, all pixels of colour 0 (green)
leaf = bytes([255, 255, 0, 0, 0, 0, 0, 0]) + struct.pack("<HHI", 0x07E0, 0x07E0, 0)


def layer(name, shader="genericimage2", blending="translucent", combos=None):
    return {
        f"models/{name}.json": json.dumps({"autosize": True, "material": f"materials/{name}.json"}).encode(),
        f"materials/{name}.json": json.dumps({"passes": [{
            "blending": blending, "combos": combos or {}, "shader": shader, "textures": [name]}]}).encode(),
    }


objects = [
    {"id": 1, "image": "models/sky.json", "origin": "960 540 0", "size": "1920 1080"},
    {"id": 2, "image": "models/leaf.json", "origin": "480 810 0", "size": "200 200"},
    {"id": 3, "image": "models/leaf.json", "origin": "0 -400 0", "size": "200 200", "parent": 2,
     "scale": "0.5 0.5 1", "color": "1 0 0"},
    {"id": 4, "image": "models/leaf.json", "origin": "960 540 0", "size": "900 900", "visible": {"user": "x", "value": False}},
    {"id": 5, "image": "models/leaf.json", "origin": {"script": "x", "value": "960 540 0"}, "size": "900 900"},
    {"id": 6, "name": "sound", "sound": ["a.mp3"]},
]
leaves = leaf * 64
(scene / "scene.pkg").write_bytes(package({
    "scene.json": json.dumps({"general": {"orthogonalprojection": {"width": 1920, "height": 1080},
                                          "clearcolor": "0 0 0"}, "objects": objects}).encode(),
    **layer("sky"), **layer("leaf"),
    "materials/sky.tex": tex(0, 13, 960, 540, sky),
    "materials/leaf.tex": tex(4, -1, 32, 32, lz4(leaves), packed=True, full=len(leaves)),
}))
subprocess.run(["convert", "-size", "1280x720", "gradient:#204030-#a0d0ff", str(out / "meadow.jpg")], check=True)
