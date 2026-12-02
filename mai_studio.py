#!/usr/bin/env python3
"""
mai_studio.py - MAI Core Studio: one file, one local web page.

Open pictures, GIFs, videos and audio, edit them on a live preview of the
128x160 screen (drag to move, wheel to zoom, rotate, flip, colors, dithering...),
then save the converted files on the PC or send them straight to the ESP32.

  pip install pillow requests            (required)
  pip install opencv-python              (optional: video files)
  ffmpeg on the PATH                     (optional: audio files)

  python mai_studio.py                              (opens http://127.0.0.1:8765)
  python mai_studio.py --ip 192.168.1.50            (preset the ESP32 address)
  python mai_studio.py --ip mai-core.local --token SECRET
  python mai_studio.py --port 9000 --no-browser

Output formats (same as MAI Core firmware):
  picture   128x160 RGB565 little-endian (40960 bytes)   -> /media/images
            landscape: 4-byte header + 160x128 (40964)   -> /media/images
  GIF/video frames of 128x160 RGB565, no header          -> /media/gifs
  audio     WAV, 8-bit unsigned mono (16 kHz default)    -> /media/audio

The server only listens on this computer unless you pass --host.
"""
import argparse
import io
import json
import math
import os
import re
import secrets
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import traceback
import urllib.parse
import uuid
import wave
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

try:
    import requests
    from PIL import Image, ImageEnhance, ImageFilter, ImageOps, ImageSequence
except ImportError:
    sys.exit("Needs:  pip install pillow requests")

VERSION = "1.0"
HERE = os.path.dirname(os.path.abspath(__file__))
CFG_PATH = os.path.join(HERE, "mai_studio.json")

W, H = 128, 160
FRAME_BYTES = W * H * 2
AUDIO_EXT = (".mp3", ".wav", ".ogg", ".flac", ".m4a", ".aac", ".wma", ".opus")
VIDEO_EXT = (".mp4", ".mov", ".mkv", ".avi", ".webm", ".m4v")
MAX_DECODE_FRAMES = 1500
MAX_BODY = 400 * 1024 * 1024

cfg = {"ip": "", "token": "", "outdir": os.path.join(HERE, "bin_out"), "save_copy": False}
STUDIO_TOKEN = secrets.token_hex(16)
ITEMS = {}
JOBS = {}
LOCK = threading.Lock()


# ===================================================================
# config
# ===================================================================

def load_cfg():
    try:
        with open(CFG_PATH, "r", encoding="utf-8") as f:
            cfg.update({k: v for k, v in json.load(f).items() if k in cfg})
    except (OSError, ValueError):
        pass


def save_cfg():
    try:
        with open(CFG_PATH, "w", encoding="utf-8") as f:
            json.dump(cfg, f, indent=2)
    except OSError:
        pass


# ===================================================================
# items (opened files)
# ===================================================================

class Item:
    def __init__(self, name):
        self.id = uuid.uuid4().hex[:10]
        self.name = name
        self.kind = "image"          # image | anim | video | audio
        self.img = None              # still: RGBA
        self.frames = []             # anim: list of RGBA
        self.durations = []          # anim: ms per frame
        self.path = None             # video / audio temp file
        self.w = self.h = 0
        self.fps = 0.0
        self.duration = 0.0          # seconds (video / audio)

    def info(self):
        return {"id": self.id, "name": self.name, "kind": self.kind, "w": self.w, "h": self.h,
                "frames": len(self.frames) if self.kind == "anim" else (int(self.duration * self.fps) if self.kind == "video" else 1),
                "fps": round(self.fps, 2), "duration": round(self.duration, 2),
                "totalMs": sum(self.durations) if self.durations else int(self.duration * 1000)}


def _tmp_file(data, suffix):
    f = tempfile.NamedTemporaryFile(suffix=suffix, delete=False)
    f.write(data)
    f.close()
    return f.name


def _ffmpeg_duration(path):
    try:
        r = subprocess.run(["ffmpeg", "-i", path], capture_output=True, text=True)
        m = re.search(r"Duration:\s*(\d+):(\d+):(\d+\.?\d*)", r.stderr)
        if m:
            return int(m.group(1)) * 3600 + int(m.group(2)) * 60 + float(m.group(3))
    except OSError:
        pass
    return 0.0


def load_item(name, data):
    ext = os.path.splitext(name)[1].lower()
    it = Item(name)

    if ext in AUDIO_EXT:
        if not shutil.which("ffmpeg"):
            raise ValueError("Audio needs ffmpeg on your PATH (https://ffmpeg.org)")
        it.kind = "audio"
        it.path = _tmp_file(data, ext)
        it.duration = _ffmpeg_duration(it.path)
        return it

    if ext in VIDEO_EXT:
        try:
            import cv2
        except ImportError:
            raise ValueError("Video needs OpenCV:  pip install opencv-python")
        it.kind = "video"
        it.path = _tmp_file(data, ext)
        cap = cv2.VideoCapture(it.path)
        if not cap.isOpened():
            raise ValueError("cannot open this video (codec not supported?)")
        it.fps = cap.get(cv2.CAP_PROP_FPS) or 30.0
        total = cap.get(cv2.CAP_PROP_FRAME_COUNT) or 0
        it.w = int(cap.get(cv2.CAP_PROP_FRAME_WIDTH))
        it.h = int(cap.get(cv2.CAP_PROP_FRAME_HEIGHT))
        it.duration = total / it.fps if total else 0
        cap.release()
        return it

    try:
        im = Image.open(io.BytesIO(data))
        n = getattr(im, "n_frames", 1)
    except Exception as e:
        raise ValueError(f"cannot read this file as an image ({e})")

    it.w, it.h = im.size

    if n > 1:
        it.kind = "anim"
        n = min(n, MAX_DECODE_FRAMES)
        scale = min(1.0, 640.0 / max(it.w, it.h), math.sqrt(250e6 / (4.0 * n * it.w * it.h)))
        size = (max(16, round(it.w * scale)), max(16, round(it.h * scale)))
        for i in range(n):
            im.seek(i)
            fr = im.convert("RGBA")
            if scale < 1.0:
                fr = fr.resize(size, Image.LANCZOS)
            it.frames.append(fr)
            it.durations.append(max(int(im.info.get("duration", 100) or 100), 10))
        return it

    try:
        im = ImageOps.exif_transpose(im)
    except Exception:
        pass
    im = im.convert("RGBA")
    if max(im.size) > 2400:
        s = 2400.0 / max(im.size)
        im = im.resize((round(im.width * s), round(im.height * s)), Image.LANCZOS)
    it.img = im
    return it


def video_frame(it, t):
    import cv2
    cap = cv2.VideoCapture(it.path)
    cap.set(cv2.CAP_PROP_POS_MSEC, max(0.0, t) * 1000.0)
    ok, bgr = cap.read()
    cap.release()
    if not ok:
        raise ValueError("no video frame at that time")
    return Image.fromarray(bgr[:, :, ::-1]).convert("RGBA")


def source_frame(it, frame=0, t=0.0):
    if it.kind == "image":
        return it.img
    if it.kind == "anim":
        return it.frames[max(0, min(int(frame), len(it.frames) - 1))]
    if it.kind == "video":
        return video_frame(it, t)
    raise ValueError("this item has no picture")


# ===================================================================
# rendering
# ===================================================================

def hex_rgb(s):
    try:
        s = (s or "#000000").lstrip("#")
        return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))
    except ValueError:
        return (0, 0, 0)


def num(P, key, default=0.0):
    try:
        return float(P.get(key, default))
    except (TypeError, ValueError):
        return default


def edit_size(P):
    return (160, 128) if P.get("orient", "portrait") != "portrait" else (W, H)


def adjust(img, P):
    if P.get("autocontrast"):
        img = ImageOps.autocontrast(img)
    b, c, s = num(P, "brightness"), num(P, "contrast"), num(P, "saturation")
    if b:
        img = ImageEnhance.Brightness(img).enhance(max(0.0, 1 + b / 100))
    if c:
        img = ImageEnhance.Contrast(img).enhance(max(0.0, 1 + c / 100))
    if s:
        img = ImageEnhance.Color(img).enhance(max(0.0, 1 + s / 100))
    g = num(P, "gamma", 1.0)
    if abs(g - 1) > 0.01 and g > 0:
        lut = [min(255, round(255 * ((i / 255.0) ** (1.0 / g)))) for i in range(256)]
        img = img.point(lut * 3)
    sh = num(P, "sharpness")
    if sh:
        img = ImageEnhance.Sharpness(img).enhance(max(0.0, 1 + sh))
    bl = num(P, "blur")
    if bl > 0:
        img = img.filter(ImageFilter.GaussianBlur(bl))
    if P.get("gray"):
        img = ImageOps.grayscale(img).convert("RGB")
    if P.get("invert"):
        img = ImageOps.invert(img)
    return img


def render(src, P):
    """source picture + settings -> RGB picture of the edit size (128x160 or 160x128)"""
    tw, th = edit_size(P)
    im = src if src.mode == "RGBA" else src.convert("RGBA")

    if P.get("flipH"):
        im = ImageOps.mirror(im)
    if P.get("flipV"):
        im = ImageOps.flip(im)
    rot = num(P, "rotate") % 360
    if rot:
        im = im.rotate(-rot, expand=True, resample=Image.BICUBIC)

    w, h = im.size
    z = max(0.05, min(num(P, "zoom", 1.0), 20.0))
    fit = P.get("fit", "crop")
    if fit == "stretch":
        sx, sy = tw / w * z, th / h * z
    elif fit == "fit":
        sx = sy = min(tw / w, th / h) * z
    else:
        sx = sy = max(tw / w, th / h) * z
    dw, dh = max(1, round(w * sx)), max(1, round(h * sy))
    if dw * dh > 36_000_000:
        raise ValueError("zoom is too large")
    im = im.resize((dw, dh), Image.LANCZOS)

    canvas = Image.new("RGBA", (tw, th), hex_rgb(P.get("bg")) + (255,))
    x = round(tw / 2 + num(P, "dx") - dw / 2)
    y = round(th / 2 + num(P, "dy") - dh / 2)
    canvas.paste(im, (x, y), im)

    # ---- decorations: border, caption, date stamp, sticker ----
    canvas = decorate(canvas, P)

    return adjust(canvas.convert("RGB"), P)


BAYER = [[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]


def dither_floyd(img):
    w, h = img.size
    src = img.tobytes()
    out = bytearray(len(src))
    step = (8, 4, 8)
    row = [0.0] * ((w + 2) * 3)
    nxt = [0.0] * ((w + 2) * 3)
    for y in range(h):
        for x in range(w):
            i = (y * w + x) * 3
            for c in range(3):
                v = src[i + c] + row[(x + 1) * 3 + c]
                s = step[c]
                q = round(v / s) * s
                q = 0 if q < 0 else (255 if q > 255 else q)
                err = v - q
                out[i + c] = q
                row[(x + 2) * 3 + c] += err * 0.4375
                nxt[x * 3 + c] += err * 0.1875
                nxt[(x + 1) * 3 + c] += err * 0.3125
                nxt[(x + 2) * 3 + c] += err * 0.0625
        row, nxt = nxt, [0.0] * ((w + 2) * 3)
    return Image.frombytes("RGB", (w, h), bytes(out))


def dither_ordered(img):
    w, h = img.size
    src = img.tobytes()
    out = bytearray(len(src))
    step = (8, 4, 8)
    for y in range(h):
        for x in range(w):
            i = (y * w + x) * 3
            t = (BAYER[y & 3][x & 3] + 0.5) / 16.0 - 0.5
            for c in range(3):
                q = round((src[i + c] + t * step[c]) / step[c]) * step[c]
                out[i + c] = 0 if q < 0 else (255 if q > 255 else q)
    return Image.frombytes("RGB", (w, h), bytes(out))



def decorate(img, P):
    """draw border, caption, date stamp and sticker onto the rendered picture"""
    from PIL import ImageDraw, ImageFont, ImageOps, ImageFilter, ImageEnhance
    w, h = img.size
    d = ImageDraw.Draw(img)

    # ---- vignette (darken edges) ----
    if P.get("vignette"):
        v = int(num(P, "vignetteAmount", 30))
        vignette = Image.new("L", (w, h), 255)
        vd = ImageDraw.Draw(vignette)
        cx, cy = w / 2, h / 2
        maxd = (cx * cx + cy * cy) ** 0.5
        for y in range(h):
            for x in range(w):
                dist = ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5
                val = int(min(255, max(0, dist / maxd * v * 2.55)))
                vignette.putpixel((x, y), val)
        vignette = vignette.convert("L")
        img = Image.composite(img, Image.new("RGB", (w, h), (0, 0, 0)), vignette.point(lambda p: p))
        w, h = img.size
        d = ImageDraw.Draw(img)

    # ---- rounded corner mask ----
    br = int(num(P, "borderRadius", 0))
    if br > 0:
        mask = Image.new("L", (w, h), 0)
        md = ImageDraw.Draw(mask)
        md.rounded_rectangle([0, 0, w - 1, h - 1], radius=br, fill=255)
        img.putalpha(mask)
        img = img.convert("RGB")
        w, h = img.size
        d = ImageDraw.Draw(img)

    # ---- border ----
    bw = int(num(P, "border", 0))
    if bw > 0:
        bc = hex_rgb(P.get("borderColor", "#ffffff"))
        # shadow under border
        if P.get("borderShadow"):
            d.rectangle([bw, bw, w - 1 + bw, h - 1 + bw], outline=(60, 60, 60), width=bw)
        # main border
        d.rectangle([0, 0, w - 1, h - 1], outline=bc, width=bw)
        # dash pattern
        if int(num(P, "borderDash", 0)) > 0:
            dash = int(num(P, "borderDash", 0))
            # simple dashed border on top
            d.rectangle([0, 0, w - 1, h - 1], outline=None)
            # draw dashed lines manually
            for i in range(0, w, dash * 2):
                d.line([i, 0, min(i + dash, w - 1), 0], fill=bc, width=bw)
                d.line([i, h - 1, min(i + dash, w - 1), h - 1], fill=bc, width=bw)
            for i in range(0, h, dash * 2):
                d.line([0, i, 0, min(i + dash, h - 1)], fill=bc, width=bw)
                d.line([w - 1, i, w - 1, min(i + dash, h - 1)], fill=bc, width=bw)

    # ---- caption text ----
    caption = P.get("caption", "").strip()
    if caption:
        cx = num(P, "captionX", w / 2)
        cy = num(P, "captionY", h / 2)
        ccolor = hex_rgb(P.get("captionColor", "#ffffff"))
        csize = max(4, int(num(P, "captionSize", 10)))
        try:
            font = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", csize)
        except OSError:
            font = ImageFont.load_default()
        bbox = d.textbbox((0, 0), caption, font=font)
        tw = bbox[2] - bbox[0]
        th = bbox[3] - bbox[1]
        # cx/cy are percentages (0-100) of the canvas
        if P.get("captionAlign") == "left":
            px = int(5)
        elif P.get("captionAlign") == "right":
            px = int(w - tw - 5)
        else:
            px = int(cx / 100.0 * (w - tw))
        py = int(cy / 100.0 * (h - th))
        # caption stroke/outline
        if P.get("captionStroke"):
            for dx_, dy_ in [(-1, -1), (-1, 1), (1, -1), (1, 1)]:
                d.text((px + dx_, py + dy_), caption, font=font, fill=(0, 0, 0))
        d.text((px, py), caption, font=font, fill=ccolor)

    # ---- date stamp ----
    if P.get("dateStamp"):
        import datetime
        datestr = datetime.datetime.now().strftime("%Y-%m-%d")
        dx = int(num(P, "dateX", 5))
        dy = int(num(P, "dateY", 95))
        dcolor = hex_rgb(P.get("dateColor", "#ffffff"))
        dsize = max(4, int(num(P, "dateSize", 8)))
        try:
            dfont = ImageFont.truetype("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", dsize)
        except OSError:
            dfont = ImageFont.load_default()
        d.text((dx, dy), datestr, font=dfont, fill=dcolor)

    # ---- sticker ----
    sticker_b64 = P.get("sticker", "")
    if sticker_b64:
        try:
            import base64
            header, b64data = sticker_b64.split(",", 1)
            sticker_data = base64.b64decode(b64data)
            sticker = Image.open(io.BytesIO(sticker_data)).convert("RGBA")
            sx = num(P, "stickerX", 50)
            sy = num(P, "stickerY", 50)
            sscale = num(P, "stickerScale", 1.0)
            if sscale != 1.0:
                nw = max(1, int(sticker.width * sscale))
                nh = max(1, int(sticker.height * sscale))
                sticker = sticker.resize((nw, nh), Image.LANCZOS)
            px = int(sx / 100.0 * (w - sticker.width))
            py = int(sy / 100.0 * (h - sticker.height))
            img.paste(sticker, (px, py), sticker)
        except Exception:
            pass  # sticker is optional, don't fail the whole render

    return img

def finalize(img, P):
    d = P.get("dither", "none")
    if d == "floyd":
        return dither_floyd(img)
    if d == "ordered":
        return dither_ordered(img)
    return img


LUT5 = [(v & 0xF8) | (v >> 5) for v in range(256)]
LUT6 = [(v & 0xFC) | (v >> 6) for v in range(256)]


def preview565(img):
    r, g, b = img.split()
    return Image.merge("RGB", (r.point(LUT5), g.point(LUT6), b.point(LUT5)))


def pack565(img):
    px = img.tobytes()
    out = bytearray(len(px) // 3 * 2)
    j = 0
    for i in range(0, len(px), 3):
        v = ((px[i] & 0xF8) << 8) | ((px[i + 1] & 0xFC) << 3) | (px[i + 2] >> 3)
        out[j] = v & 255
        out[j + 1] = v >> 8
        j += 2
    return bytes(out)


def picture_bytes(img, P):
    """finished edit-size picture -> 40960 (portrait) or 40964 (landscape) bytes"""
    img = finalize(img, P)
    o = P.get("orient", "portrait")
    if o == "portrait":
        return pack565(img)
    if o == "ccw":
        img = img.transpose(Image.ROTATE_180)       # the device always turns clockwise
    return bytes([160, 0, 128, 0]) + pack565(img)


def gif_frame_bytes(img, P):
    img = finalize(img, P)
    o = P.get("orient", "portrait")
    if o == "cw":
        img = img.transpose(Image.ROTATE_270)
    elif o == "ccw":
        img = img.transpose(Image.ROTATE_90)
    return pack565(img)


# ===================================================================
# frame selection for GIFs and videos
# ===================================================================

def anim_indexes(it, P):
    n = len(it.frames)
    start = int(num(P, "start", 0))
    end = int(num(P, "end", -1))
    end = n - 1 if end < 0 else min(end, n - 1)
    start = max(0, min(start, end))
    skip = int(num(P, "skip", 0))
    idx = []
    if skip > 0:
        idx = list(range(start, end + 1, skip))
    else:
        fm = max(10, int(num(P, "frameMs", 80)))
        t, nxt = 0, 0
        for i in range(start, end + 1):
            if t >= nxt:
                idx.append(i)
                nxt += fm
            t += it.durations[i]
    if P.get("reverse"):
        idx.reverse()
    if P.get("pingpong") and len(idx) > 2:
        idx = idx + idx[-2:0:-1]
    return idx[:max(1, int(num(P, "maxFrames", 600)))]


def video_plan(it, P):
    start = max(0.0, num(P, "vstart"))
    dur = num(P, "vdur")
    end = min(it.duration, start + dur) if dur > 0 else it.duration
    fm = max(10, int(num(P, "frameMs", 80)))
    count = max(1, int(((end - start) * 1000) // fm)) if end > start else 1
    return start, end, fm, min(count, max(1, int(num(P, "maxFrames", 600))))


def plan(it, P):
    """(frame count, byte size) of the converted file"""
    if it.kind == "audio":
        return 0, int(max(num(P, "adur") or max(it.duration - num(P, "astart"), 0), 0) * (num(P, "rate", 16000) or 16000))
    if it.kind == "image" or P.get("as") == "image":
        return 1, 40964 if P.get("orient", "portrait") != "portrait" else 40960
    n = len(anim_indexes(it, P)) if it.kind == "anim" else video_plan(it, P)[3]
    return n, n * FRAME_BYTES


# ===================================================================
# conversion
# ===================================================================

def safe_name(name, ext, fallback="file"):
    base = re.sub(r"[^A-Za-z0-9 _()-]", "_", os.path.splitext(name or "")[0]).strip()[:40].strip()
    return (base or fallback) + ext


def convert_audio(it, P):
    rate = int(num(P, "rate", 16000))
    if not 4000 <= rate <= 48000:
        raise ValueError("audio rate must be 4000-48000")
    filters = []
    if num(P, "gain"):
        filters.append(f"volume={num(P, 'gain')}dB")
    if P.get("normalize"):
        filters.append("dynaudnorm=p=0.9:m=10")
    filters.append("alimiter=limit=0.95")

    out = tempfile.NamedTemporaryFile(suffix=".wav", delete=False)
    out.close()
    try:
        cmd = ["ffmpeg", "-y", "-loglevel", "error"]
        if num(P, "astart"):
            cmd += ["-ss", str(num(P, "astart"))]
        cmd += ["-i", it.path, "-vn", "-ac", "1", "-ar", str(rate), "-af", ",".join(filters), "-acodec", "pcm_u8"]
        if num(P, "adur") > 0:
            cmd += ["-t", str(num(P, "adur"))]
        cmd.append(out.name)
        r = subprocess.run(cmd, capture_output=True, text=True)
        if r.returncode != 0:
            raise ValueError("ffmpeg failed: " + r.stderr.strip()[-300:])
        with open(out.name, "rb") as f:
            data = f.read()
    finally:
        os.unlink(out.name)
    with wave.open(io.BytesIO(data), "rb") as w:
        if w.getnframes() == 0:
            raise ValueError("no audio was read")
    return data


def convert_item(it, P, progress=None):
    """-> (bytes, device folder, file extension)"""
    if it.kind == "audio":
        return convert_audio(it, P), "/media/audio", ".wav"

    as_image = it.kind == "image" or P.get("as") == "image"
    if as_image:
        src = source_frame(it, num(P, "frame"), num(P, "t"))
        return picture_bytes(render(src, P), P), "/media/images", ".bin"

    out = bytearray()
    if it.kind == "anim":
        idx = anim_indexes(it, P)
        for n, i in enumerate(idx):
            out += gif_frame_bytes(render(it.frames[i], P), P)
            if progress and n % 5 == 0:
                progress(f"frame {n + 1}/{len(idx)}")
    else:
        import cv2
        start, end, fm, count = video_plan(it, P)
        cap = cv2.VideoCapture(it.path)
        cap.set(cv2.CAP_PROP_POS_MSEC, start * 1000.0)
        fps = it.fps
        idx, nxt, saved = 0, start * 1000.0, 0
        t0 = start * 1000.0
        frames = []
        while saved < count:
            ok, bgr = cap.read()
            if not ok:
                break
            t = t0 + idx * 1000.0 / fps
            idx += 1
            if t >= end * 1000.0:
                break
            if t >= nxt:
                nxt += fm
                frames.append(gif_frame_bytes(render(Image.fromarray(bgr[:, :, ::-1]).convert("RGBA"), P), P))
                saved += 1
                if progress and saved % 5 == 0:
                    progress(f"frame {saved}/{count}")
        cap.release()
        if P.get("reverse"):
            frames.reverse()
        if P.get("pingpong") and len(frames) > 2:
            frames = frames + frames[-2:0:-1]
        out = bytearray(b"".join(frames))
    if not out:
        raise ValueError("no frames were produced")
    return bytes(out), "/media/gifs", ".bin"


# ===================================================================
# talking to the ESP32
# ===================================================================

def esp_base():
    ip = re.sub(r"^https?://", "", (cfg.get("ip") or "").strip()).rstrip("/")
    if not ip:
        raise ValueError("Set the ESP32 address first (top left)")
    if not re.fullmatch(r"[A-Za-z0-9.\-:\[\]]+", ip):
        raise ValueError("the ESP32 address contains odd characters")
    return "http://" + ip


def esp_headers():
    return {"X-Token": cfg["token"]} if cfg.get("token") else {}


def esp_upload(data, name, folder):
    r = requests.post(esp_base() + "/api/upload", data={"folder": folder},
                      files={"file": (name, data, "application/octet-stream")},
                      headers=esp_headers(), timeout=900)
    try:
        j = r.json()
    except ValueError:
        j = {}
    if r.status_code != 200 or not j.get("ok", True):
        raise ValueError(j.get("error") or f"upload failed (HTTP {r.status_code})")
    return j


def esp_play(path):
    endpoint = "/api/audio/play" if path.startswith("/media/audio/") else "/api/media/play"
    r = requests.get(esp_base() + endpoint, params={"file": path}, headers=esp_headers(), timeout=30)
    if r.status_code != 200:
        try:
            raise ValueError(r.json().get("error", f"HTTP {r.status_code}"))
        except ValueError as e:
            raise ValueError(str(e))


def run_job(job, req):
    opts = req
    try:
        last_path = None
        for spec in req["items"]:
            it = ITEMS.get(spec["id"])
            if not it:
                raise ValueError("a file was closed during the job")
            P = spec.get("params", {})
            job["log"].append(f"{it.name}: converting...")
            data, folder, ext = convert_item(it, P, lambda m, n=it.name: job.__setitem__("status", f"{n}: {m}"))
            fname = safe_name(spec.get("name") or it.name, ext)
            res = {"name": fname, "folder": folder, "size": len(data), "saved": None, "sent": False, "error": None}
            job["results"].append(res)
            res["_data"] = data

            if opts.get("save") or (opts.get("send") and cfg.get("save_copy")):
                os.makedirs(cfg["outdir"], exist_ok=True)
                path = os.path.join(cfg["outdir"], fname)
                with open(path, "wb") as f:
                    f.write(data)
                res["saved"] = path
                job["log"].append(f"saved {path}")

            if opts.get("send"):
                try:
                    job["log"].append(f"uploading {fname} ({len(data) / 1024:.0f} KB) to {folder}...")
                    esp_upload(data, fname, folder)
                    res["sent"] = True
                    last_path = f"{folder}/{fname}"
                    job["log"].append(f"sent {fname}")
                    # per-file GIF speed: upload a .meta sidecar with frameMs
                    if opts.get("send") and folder == "/media/gifs":
                        try:
                            frameMs = int(P.get("frameMs", 80))
                            meta = f"frameMs={frameMs}\n".encode()
                            meta_name = fname.replace(".bin", ".meta")
                            esp_upload(meta, meta_name, folder)
                            job["log"].append(f"sent {meta_name} (frameMs={frameMs})")
                        except Exception as e:
                            job["log"].append(f"meta upload failed: {e}")
                except Exception as e:
                    res["error"] = str(e)
                    job["log"].append(f"upload failed: {e}")
        if opts.get("send") and opts.get("play") and last_path:
            esp_play(last_path)
            job["log"].append("playing on the device")
        job["state"] = "done"
    except Exception as e:
        job["log"].append(f"error: {e}")
        job["state"] = "error"
        job["error"] = str(e)


# ===================================================================
# HTTP server
# ===================================================================

class Handler(BaseHTTPRequestHandler):
    server_version = "MAIStudio/" + VERSION

    def log_message(self, fmt, *args):
        pass

    # ---- helpers ----
    def _send(self, code, body, ctype="application/json", extra=None):
        if isinstance(body, (dict, list)):
            body = json.dumps(body).encode()
        elif isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Connection", "close")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def _err(self, code, msg):
        self._send(code, {"ok": False, "error": str(msg)})

    def _body(self):
        n = int(self.headers.get("Content-Length") or 0)
        if n > MAX_BODY:
            raise ValueError("file is too large")
        return self.rfile.read(n) if n else b""

    def _json(self):
        raw = self._body()
        return json.loads(raw.decode() or "{}")

    def _allowed(self, is_page):
        host = (self.headers.get("Host") or "").lower()
        port = str(self.server.server_address[1])
        local = {f"127.0.0.1:{port}", f"localhost:{port}", f"[::1]:{port}"}
        if not self.server.open_host and host not in local:
            return False
        origin = self.headers.get("Origin")
        if origin and origin.split("://", 1)[-1].lower() != host:
            return False
        if is_page:
            return True
        return secrets.compare_digest(self.headers.get("X-Studio", ""), STUDIO_TOKEN)

    # ---- routing ----
    def do_GET(self):
        self._route("GET")

    def do_POST(self):
        self._route("POST")

    def _route(self, method):
        u = urllib.parse.urlparse(self.path)
        path, q = u.path, urllib.parse.parse_qs(u.query)
        try:
            if method == "GET" and path == "/":
                if not self._allowed(True):
                    return self._err(403, "forbidden")
                with open(os.path.join(os.path.dirname(__file__), "studio.html"), "r", encoding="utf-8") as f:
                    html = f.read()
                return self._send(200, html.replace("__STUDIO_TOKEN__", STUDIO_TOKEN), "text/html; charset=utf-8")
            if not self._allowed(False):
                return self._err(403, "forbidden (reload the page)")

            if path.startswith("/dev/api/") and method == "GET":
                return self._proxy(path[4:], u.query)
            if path == "/dev/api/ota" and method == "POST":
                return self._ota()

            if method == "GET":
                if path == "/api/config":
                    return self._send(200, dict(cfg, version=VERSION, video=_has_cv2(), audio=bool(shutil.which("ffmpeg"))))
                if path == "/api/thumb":
                    return self._thumb(q.get("id", [""])[0])
                if path == "/api/job":
                    return self._job(q.get("id", [""])[0])
                if path == "/api/download":
                    return self._download(q.get("job", [""])[0], int(q.get("i", ["0"])[0]))
            else:
                if path == "/api/live" and method == "POST":
                    return self._live(self._body())
                if path == "/api/config":
                    return self._set_config(self._json())
                if path == "/api/open":
                    return self._open(q.get("name", ["file"])[0], self._body())
                if path == "/api/open_url":
                    return self._open_url(self._json().get("url", ""))
                if path == "/api/close":
                    return self._close(self._json().get("id"))
                if path == "/api/render":
                    return self._render(self._json())
                if path == "/api/convert":
                    return self._convert(self._json())
            self._err(404, "not found")
        except (BrokenPipeError, ConnectionResetError):
            pass
        except ValueError as e:
            self._err(400, e)
        except requests.RequestException as e:
            self._err(502, f"cannot reach the ESP32: {e.__class__.__name__}")
        except Exception as e:
            traceback.print_exc()
            self._err(500, e)

    # ---- handlers ----
    def _proxy(self, path, query):
        r = requests.get(esp_base() + path + ("?" + query if query else ""), headers=esp_headers(), timeout=20)
        self._send(r.status_code, r.content, r.headers.get("Content-Type", "application/json"))

    def _set_config(self, d):
        for k in ("ip", "token", "outdir"):
            if k in d and isinstance(d[k], str):
                cfg[k] = d[k].strip()
        if "save_copy" in d:
            cfg["save_copy"] = bool(d["save_copy"])
        save_cfg()
        self._send(200, {"ok": True})

    def _open(self, name, data):
        if not data:
            raise ValueError("empty file")
        it = load_item(os.path.basename(name), data)
        with LOCK:
            if len(ITEMS) >= 60:
                raise ValueError("too many files open (close some)")
            ITEMS[it.id] = it
        self._send(200, {"ok": True, **it.info()})

    def _open_url(self, url):
        if not re.match(r"^https?://", url or ""):
            raise ValueError("enter an http(s) address")
        r = requests.get(url, timeout=30, stream=True)
        r.raise_for_status()
        data = r.raw.read(200 * 1024 * 1024 + 1, decode_content=True)
        if len(data) > 200 * 1024 * 1024:
            raise ValueError("that file is too large")
        name = os.path.basename(urllib.parse.urlparse(url).path) or "download"
        self._open(name, data)

    def _close(self, iid):
        with LOCK:
            it = ITEMS.pop(iid, None)
        if it and it.path:
            try:
                os.unlink(it.path)
            except OSError:
                pass
        self._send(200, {"ok": True})

    def _item(self, iid):
        it = ITEMS.get(iid)
        if not it:
            raise ValueError("that file is no longer open")
        return it

    def _thumb(self, iid):
        it = self._item(iid)
        if it.kind == "audio":
            raise ValueError("no picture")
        im = source_frame(it, 0, 0).convert("RGB")
        im.thumbnail((96, 96))
        buf = io.BytesIO()
        im.save(buf, "PNG")
        self._send(200, buf.getvalue(), "image/png")

    def _render(self, d):
        it = self._item(d.get("id"))
        P = d.get("params", {})
        if it.kind == "audio":
            raise ValueError("audio has no picture")
        P = dict(P, frame=d.get("frame", 0), t=d.get("t", 0))
        img = render(source_frame(it, d.get("frame", 0), d.get("t", 0)), P)
        img = preview565(finalize(img, P))
        if d.get("live"):
            # Raw RGB565 bytes for live mode on device
            raw = pack565(img)
            self._send(200, raw, "application/octet-stream", {"X-Width": str(img.width), "X-Height": str(img.height)})
            return
        buf = io.BytesIO()
        img.save(buf, "PNG")
        frames, size = plan(it, P)
        self._send(200, buf.getvalue(), "image/png", {"X-Frames": str(frames), "X-Bytes": str(size),
                                                      "X-Width": str(img.width), "X-Height": str(img.height)})

    def _convert(self, d):
        items = d.get("items") or []
        if not items:
            raise ValueError("nothing to convert")
        if d.get("send"):
            esp_base()
        for spec in items:
            self._item(spec.get("id"))
        jid = uuid.uuid4().hex[:8]
        job = {"id": jid, "state": "running", "log": [], "results": [], "status": "", "error": None}
        with LOCK:
            JOBS[jid] = job
            for old in list(JOBS)[:-6]:
                JOBS.pop(old, None)
        threading.Thread(target=run_job, args=(job, d), daemon=True).start()
        self._send(200, {"ok": True, "id": jid})

    def _live(self, data):
        """proxy a live frame to the ESP32 /api/live endpoint"""
        try:
            j = json.loads(data.decode() or "{}")
        except ValueError:
            j = {}
        frame_b64 = j.get("frame", "")
        if not frame_b64:
            raise ValueError("no frame data")
        import base64
        try:
            frame_bytes = base64.b64decode(frame_b64)
        except Exception:
            raise ValueError("invalid frame data")
        r = requests.post(esp_base() + "/api/live", data=frame_bytes,
                          headers=esp_headers(), timeout=30)
        try:
            resp = r.json()
        except ValueError:
            resp = {}
        if r.status_code != 200:
            raise ValueError(resp.get("error") or f"live frame failed (HTTP {r.status_code})")
        self._send(200, resp)

    def _ota(self):
        """proxy a firmware .bin upload to the ESP32 /api/ota endpoint"""
        content_type = self.headers.get("Content-Type", "")
        body = self._body()
        r = requests.post(esp_base() + "/api/ota", data=body,
                          headers={"Content-Type": content_type, **esp_headers()}, timeout=900)
        try:
            resp = r.json()
        except ValueError:
            resp = {}
        if r.status_code != 200:
            raise ValueError(resp.get("error") or f"OTA upload failed (HTTP {r.status_code})")
        self._send(200, resp)

    def _job(self, jid):
        job = JOBS.get(jid)
        if not job:
            raise ValueError("unknown job")
        self._send(200, {"ok": True, "state": job["state"], "status": job["status"], "log": job["log"], "error": job["error"],
                         "results": [{k: v for k, v in r.items() if not k.startswith("_")} for r in job["results"]]})

    def _download(self, jid, i):
        job = JOBS.get(jid)
        if not job or i >= len(job["results"]):
            raise ValueError("nothing to download")
        r = job["results"][i]
        self._send(200, r["_data"], "application/octet-stream",
                   {"Content-Disposition": f'attachment; filename="{r["name"]}"'})


def _has_cv2():
    try:
        import cv2  # noqa: F401
        return True
    except ImportError:
        return False


class Server(ThreadingHTTPServer):
    daemon_threads = True
    open_host = False


# ===================================================================
# the web page
# ===================================================================

PAGE = r'''<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MAI Studio</title>
<style>
:root{--bg:#0f0a1f;--bg2:#150f2b;--card:#1b1436;--card2:#241a49;--line:#34285f;--ac:#8b5cf6;--ac2:#c084fc;--tx:#ece6ff;--dim:#9b90c6;--ok:#34d399;--err:#fb7185}
*{box-sizing:border-box}html{color-scheme:dark}
body{margin:0;background:radial-gradient(900px 500px at 85% -10%,rgba(139,92,246,.2),transparent),var(--bg);color:var(--tx);font:14px/1.45 system-ui,Segoe UI,Roboto,sans-serif;min-height:100vh}
button,input,select{font:inherit;color:var(--tx)}
header{display:flex;gap:10px;align-items:center;flex-wrap:wrap;padding:10px 16px;border-bottom:1px solid var(--line);background:rgba(15,10,31,.8);position:sticky;top:0;z-index:5;backdrop-filter:blur(10px)}
.logo{font-weight:700;letter-spacing:.3px}.logo i{font-style:normal;color:var(--ac2)}
input[type=text],input[type=number],input[type=url],select{background:var(--bg2);border:1px solid var(--line);border-radius:9px;padding:7px 10px;min-width:0}
input:focus,select:focus{outline:2px solid var(--ac)}
.btn{background:var(--card2);border:1px solid var(--line);border-radius:9px;padding:7px 13px;cursor:pointer}
.btn:hover{border-color:var(--ac)}.btn.p{background:linear-gradient(135deg,var(--ac),#7c3aed);border-color:transparent;font-weight:600}
.btn.sm{padding:3px 9px;font-size:12px}.btn[disabled]{opacity:.45;cursor:default}
.chip{padding:3px 11px;border-radius:99px;border:1px solid var(--line);color:var(--dim);font-size:12px;background:var(--card)}
.chip.ok{color:var(--ok);border-color:var(--ok)}.chip.err{color:var(--err);border-color:var(--err)}
.sp{flex:1}
nav{display:flex;gap:4px;margin-left:8px}nav button{border:0;background:transparent;border-radius:8px;padding:6px 14px;cursor:pointer;color:var(--dim)}
nav button.on{background:var(--ac);color:#fff}
main{display:grid;grid-template-columns:230px minmax(340px,1fr) 320px;gap:14px;padding:14px;max-width:1500px;margin:0 auto}
.card{background:var(--card);border:1px solid var(--line);border-radius:14px;padding:12px}
h3{margin:0 0 8px;font-size:12px;text-transform:uppercase;letter-spacing:1px;color:var(--ac2)}
.drop{border:2px dashed var(--line);border-radius:12px;padding:14px;text-align:center;color:var(--dim);cursor:pointer}
.drop.over,.drop:hover{border-color:var(--ac);background:rgba(139,92,246,.12)}
.q{display:grid;gap:6px;margin-top:10px;max-height:60vh;overflow:auto}
.qi{display:flex;gap:8px;align-items:center;padding:6px;border:1px solid var(--line);border-radius:10px;cursor:pointer;background:var(--bg2)}
.qi.on{border-color:var(--ac);background:rgba(139,92,246,.18)}.qi img{width:38px;height:38px;object-fit:cover;border-radius:6px;background:#000}
.qi .n{flex:1;min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}.qi small{color:var(--dim);display:block}
.stagebox{display:grid;gap:10px;justify-items:center}
#stage{position:relative;touch-action:none;cursor:grab;background:#000;border:1px solid var(--line);border-radius:6px;overflow:hidden}
#stage.drag{cursor:grabbing}#prev{display:block;image-rendering:pixelated;width:100%;height:100%;user-select:none;-webkit-user-drag:none}
#stage .g{position:absolute;inset:0;pointer-events:none;background:linear-gradient(rgba(255,255,255,.18),rgba(255,255,255,.18)) center/1px 100% no-repeat,linear-gradient(rgba(255,255,255,.18),rgba(255,255,255,.18)) center/100% 1px no-repeat;display:none}
#stage.guides .g{display:block}
.row{display:flex;gap:8px;flex-wrap:wrap;align-items:center}.row.c{justify-content:center}
.dim{color:var(--dim);font-size:12px}
.dev{display:flex;gap:10px;align-items:center}#devbox{width:40px;height:60px;display:grid;place-items:center}
#prevDev{image-rendering:pixelated;max-width:52px;max-height:52px;border:1px solid var(--line);transform-origin:center}
.ctl{display:grid;grid-template-columns:96px 1fr 46px;gap:6px;align-items:center;margin:5px 0}
.ctl label{color:var(--dim);font-size:12px}.ctl output{font-size:12px;text-align:right;color:var(--dim)}
.ctl.w{grid-template-columns:96px 1fr}
input[type=range]{width:100%;accent-color:var(--ac)}input[type=color]{width:100%;height:28px;background:none;border:1px solid var(--line);border-radius:7px;padding:1px}
details{border-top:1px solid var(--line);padding:6px 0}details:first-of-type{border-top:0}summary{cursor:pointer;color:var(--ac2);font-weight:600;padding:3px 0}
.log{font:12px ui-monospace,Consolas,monospace;background:var(--bg2);border:1px solid var(--line);border-radius:9px;padding:8px;max-height:130px;overflow:auto;white-space:pre-wrap;display:none}
.pane{display:none}.pane.on{display:block}
.files{display:grid;gap:6px;max-height:50vh;overflow:auto}.f{display:flex;gap:8px;align-items:center;padding:6px 10px;background:var(--bg2);border:1px solid var(--line);border-radius:10px}.f .n{flex:1;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.stats{display:grid;grid-template-columns:repeat(auto-fit,minmax(150px,1fr));gap:8px;margin-bottom:10px}.stat{background:var(--bg2);border:1px solid var(--line);border-radius:10px;padding:8px 10px}.stat b{display:block;font-size:16px}
@media(max-width:1100px){main{grid-template-columns:1fr}}
.toast{position:fixed;right:14px;bottom:14px;background:var(--card2);border:1px solid var(--line);border-left:4px solid var(--ac);border-radius:10px;padding:9px 14px;max-width:360px;z-index:20}
.toast.err{border-left-color:var(--err)}.toast.ok{border-left-color:var(--ok)}
</style></head><body>
<header>
  <span class="logo"><i>&#9670;</i> MAI Studio</span>
  <nav><button id="navEd" class="on">Editor</button><button id="navDev">Device</button></nav>
  <span class="sp"></span>
  <input type="text" id="ip" placeholder="ESP32 IP or mai-core.local" size="24" spellcheck="false">
  <button class="btn" id="btnConn">Connect</button>
  <span class="chip" id="chip">not connected</span>
  <details style="border:0;padding:0"><summary class="btn sm">Settings</summary>
    <div class="card" style="position:absolute;right:16px;margin-top:6px;display:grid;gap:8px;width:300px;z-index:6">
      <label class="dim">API token (if the device needs one)<input type="text" id="token" style="width:100%"></label>
      <label class="dim">Save copies to this folder<input type="text" id="outdir" style="width:100%"></label>
      <label class="dim"><input type="checkbox" id="saveCopy"> also keep a copy on the PC when sending</label>
      <button class="btn p" id="btnSaveCfg">Save settings</button>
    </div></details>
</header>

<main id="pEditor">
  <section class="card">
    <h3>Files</h3>
    <div class="drop" id="drop">Drop files here, click to choose, or paste an image (Ctrl+V)<br><span class="dim">pictures, GIFs, videos, audio</span>
      <input type="file" id="file" multiple hidden></div>
    <div class="row" style="margin-top:8px"><input type="url" id="url" placeholder="or paste an image address" style="flex:1"><button class="btn sm" id="btnUrl">Open</button></div>
    <div class="q" id="queue"></div>
  </section>

  <section class="card stagebox" id="center">
    <div class="dim" id="empty">Open a file to start.</div>
    <div id="work" style="display:none;width:100%;justify-items:center;display:none">
      <div id="stage"><img id="prev" alt=""><div class="g"></div></div>
      <div class="row c dim" id="info" style="margin-top:6px"></div>
      <div class="row c" id="animBar" style="display:none;width:100%;margin-top:6px">
        <button class="btn sm" id="btnPlay">&#9654; Play</button>
        <input type="range" id="frame" min="0" max="0" value="0" step="1" style="flex:1;min-width:150px"><span class="dim" id="frameLbl"></span>
      </div>
      <div class="row c" style="margin-top:8px">
        <label class="dim"><input type="checkbox" id="guides"> guides</label>
        <label class="dim"><input type="range" id="view" min="1" max="6" step="1" value="3" style="width:90px"> preview size</label>
        <span class="dev dim"><span id="devbox"><img id="prevDev" alt=""></span> on the device</span>
      </div>
      <div class="row c" style="margin-top:10px">
        <button class="btn" id="btnDl">Download file</button>
        <button class="btn" id="btnSave">Save to PC folder</button>
        <button class="btn p" id="btnSend">Send to ESP32</button>
        <button class="btn p" id="btnSendPlay">Send &amp; show</button>
        <button class="btn" id="btnLive" hidden>&#128247; Live on device</button>
      </div>
      <div class="row c" style="margin-top:6px"><button class="btn sm" id="btnAll">Apply these settings to all files</button><button class="btn sm" id="btnSendAll">Send all files</button><button class="btn sm" id="btnClose">Close this file</button></div>
      <div class="log" id="log" style="width:100%;margin-top:10px"></div>
    </div>
  </section>

  <section class="card" id="controls"><div class="dim">Settings appear when a file is open.</div></section>
</main>

<main id="pDevice" style="display:none;grid-template-columns:1fr">
  <section class="card">
    <h3>Device</h3>
    <div class="stats" id="devStats"><div class="dim">Not connected. Enter the ESP32 address and press Connect.</div></div>
    <div class="row">
      <button class="btn" id="dStop">&#9209; Stop</button>
      <select id="ssType"><option value="images">Images</option><option value="gifs">GIFs</option></select>
      <input type="number" id="ssSec" value="6" min="2" max="3600" style="width:70px"> s
      <label class="dim"><input type="checkbox" id="ssShuf"> shuffle</label>
      <button class="btn" id="dSlide">&#9654; Slideshow</button>
      <button class="btn" id="dLed">LED</button>
      <button class="btn" id="dRestart">Restart</button>
      <button class="btn" id="dRefresh">&#8635; Refresh</button>
    </div>
    <div class="row">
      <label>Firmware OTA</label>
      <input type="file" id="dOtaFile" accept=".bin" hidden>
      <button class="btn" id="dOta">&#8618; Upload .bin firmware</button>
      <span class="dim" id="dOtaMsg"></span>
    </div>
  </section>
  <section class="card">
    <div class="row"><h3 style="margin:0">Files on the device</h3>
      <select id="dFolder"><option value="images">Images</option><option value="gifs">GIFs</option><option value="audio">Audio</option></select></div>
    <div class="files" id="dFiles" style="margin-top:8px"></div>
  </section>
</main>
<div class="toast" id="toast" style="display:none"></div>

<script>
'use strict';
const TOKEN='__STUDIO_TOKEN__';
const $=s=>document.querySelector(s);
const H={'X-Studio':TOKEN,'Content-Type':'application/json'};
const DEF={orient:'portrait',fit:'crop',zoom:1,rotate:0,flipH:false,flipV:false,dx:0,dy:0,bg:'#000000',
 brightness:0,contrast:0,saturation:0,gamma:1,sharpness:0,blur:0,autocontrast:false,gray:false,invert:false,dither:'none',
 border:0,borderColor:'#ffffff',borderRadius:0,borderDash:0,borderShadow:false,caption:'',captionX:50,captionY:50,captionColor:'#ffffff',captionSize:10,captionStroke:false,captionAlign:'center',
 dateStamp:false,dateX:5,dateY:95,dateColor:'#ffffff',dateSize:8,
 sticker:'',stickerX:50,stickerY:50,stickerScale:1,
 vignette:false,vignetteAmount:30,
 as:'auto',frameMs:80,skip:0,start:0,end:-1,reverse:false,pingpong:false,maxFrames:600,vstart:0,vdur:0,
 rate:16000,gain:0,normalize:false,astart:0,adur:0};
const S={items:[],cur:null,cfg:{},connected:false};
let toastT;
function toast(m,k){const t=$('#toast');t.textContent=m;t.className='toast '+(k||'');t.style.display='block';clearTimeout(toastT);toastT=setTimeout(()=>t.style.display='none',k==='err'?6000:2800)}
async function api(path,body,raw){
  const o=body===undefined?{headers:{'X-Studio':TOKEN}}:{method:'POST',headers:raw?{'X-Studio':TOKEN}:H,body:raw?body:JSON.stringify(body)};
  const r=await fetch(path,o);
  if(raw==='blob'){return r}
  const ct=r.headers.get('Content-Type')||'';
  const d=ct.includes('json')?await r.json():await r.blob();
  if(!r.ok||(d&&d.ok===false))throw new Error((d&&d.error)||('HTTP '+r.status));
  return d}
const fmtKB=n=>n>=1048576?(n/1048576).toFixed(2)+' MB':Math.round(n/1024)+' KB';

/* ---------- controls ---------- */
const G=[
 ['Layout','image anim video',[
  ['orient','select','Orientation',[['portrait','Portrait 128x160'],['cw','Landscape, device turns it clockwise'],['ccw','Landscape, turns it counter-clockwise']]],
  ['fit','select','Fit',[['crop','Crop (fill)'],['fit','Fit (bars)'],['stretch','Stretch']]],
  ['bg','color','Background']]],
 ['Move, zoom, rotate','image anim video',[
  ['zoom','range','Zoom',0.1,6,0.01],['rotate','range','Rotate',-180,180,1],['dx','range','Move X',-200,200,1],['dy','range','Move Y',-200,200,1],
  ['_btns']]],
 ['Colors','image anim video',[
  ['brightness','range','Brightness',-100,100,1],['contrast','range','Contrast',-100,100,1],['saturation','range','Saturation',-100,200,1],
  ['gamma','range','Gamma',0.3,3,0.01],['sharpness','range','Sharpen',0,3,0.1],['blur','range','Blur',0,4,0.1],
  ['autocontrast','check','Auto contrast'],['gray','check','Black and white'],['invert','check','Invert'],
  ['dither','select','Dithering',[['none','None'],['floyd','Floyd-Steinberg (slower)'],['ordered','Ordered']]]]],
 ['Animation','anim video',[
  ['frameMs','range','ms per frame',20,500,5],['skip','range','Keep every Nth',0,10,1],['maxFrames','range','Max frames',1,1500,1],
  ['start','range','First frame',0,1500,1],['end','range','Last frame (-1 = end)',-1,1500,1],
  ['vstart','range','Start (s)',0,600,0.5],['vdur','range','Length (s, 0 = all)',0,600,0.5],
  ['reverse','check','Reverse'],['pingpong','check','Ping-pong'],
  ['as','select','Save as',[['auto','Animation (GIF)'],['image','Single picture (this frame)']]]]],
 ['Audio','audio',[
  ['rate','range','Sample rate',4000,48000,1000],['gain','range','Gain dB',-30,20,1],['astart','range','Start (s)',0,600,0.5],['adur','range','Length (s, 0 = all)',0,600,0.5],
  ['normalize','check','Even out loudness']]],
 ['Output name','image anim video audio',[['_name']]],
 ['Decorations','image anim video',[
  ['border','range','Border width',0,20,1],['borderColor','color','Border color'],['borderRadius','range','Corner radius',0,40,1],['borderDash','range','Border dash',0,20,1],['borderShadow','check','Border drop shadow'],
  ['caption','text','Caption text'],['captionX','range','Caption X %',0,100,1],['captionY','range','Caption Y %',0,100,1],
  ['captionColor','color','Caption color'],['captionSize','range','Caption size',4,24,1],['captionStroke','check','Caption outline'],['captionAlign','select','Caption align',[['center','Center'],['left','Left'],['right','Right']]],
  ['dateStamp','check','Date stamp'],['dateX','range','Date X px',0,200,1],['dateY','range','Date Y px',0,200,1],
  ['dateColor','color','Date color'],['dateSize','range','Date size',4,24,1],
  ['sticker','color','Sticker (emoji/color)'],['stickerX','range','Sticker X %',0,100,1],['stickerY','range','Sticker Y %',0,100,1],
  ['stickerScale','range','Sticker scale',0.1,3,0.1],
  ['vignette','check','Vignette edges'],['vignetteAmount','range','Vignette strength',10,100,1]]]];
function buildControls(){
  const box=$('#controls');box.innerHTML='<h3>Settings</h3>';
  for(const [title,kinds,items] of G){
    const d=document.createElement('details');d.dataset.kinds=kinds;d.open=title!=='Output name'&&title!=='Colors';
    d.innerHTML='<summary>'+title+'</summary>';
    for(const it of items){
      const [k,t,label,a,b,c]=it;const row=document.createElement('div');
      if(k==='_btns'){row.className='row';row.innerHTML='<button class="btn sm" data-a="r-90">&#8630; 90</button><button class="btn sm" data-a="r90">90 &#8631;</button><button class="btn sm" data-a="fh">Flip &harr;</button><button class="btn sm" data-a="fv">Flip &varr;</button><button class="btn sm" data-a="reset">Reset</button>';d.append(row);continue}
      if(k==='_name'){row.className='ctl w';row.innerHTML='<label>File name</label><input type="text" id="oname" maxlength="40">';d.append(row);continue}
      row.className='ctl'+(t==='range'?'':' w');
      let inner='<label>'+label+'</label>';
      if(t==='range')inner+='<input type="range" data-p="'+k+'" min="'+a+'" max="'+b+'" step="'+c+'"><output></output>';
      else if(t==='select')inner+='<select data-p="'+k+'">'+a.map(o=>'<option value="'+o[0]+'">'+o[1]+'</option>').join('')+'</select>';
      else if(t==='check')inner+='<label style="color:var(--tx)"><input type="checkbox" data-p="'+k+'"> on</label>';
      else if(t==='color')inner+='<input type="color" data-p="'+k+'">';
      else if(t==='text')inner+='<input type="text" data-p="'+k+'">';
      row.innerHTML=inner;d.append(row)}
    box.append(d)}
  box.querySelectorAll('[data-p]').forEach(el=>{
    el.addEventListener('input',()=>{if(!S.cur)return;const k=el.dataset.p;
      S.cur.p[k]=el.type==='checkbox'?el.checked:(el.type==='range'||el.type==='number'?Number(el.value):el.value);
      outs();if(k==='frameMs')restartPlay();schedule()})});
  box.querySelectorAll('[data-a]').forEach(b=>b.addEventListener('click',()=>{if(!S.cur)return;const p=S.cur.p,a=b.dataset.a;
    if(a==='r90')p.rotate=norm(p.rotate+90);if(a==='r-90')p.rotate=norm(p.rotate-90);
    if(a==='fh')p.flipH=!p.flipH;if(a==='fv')p.flipV=!p.flipV;
    if(a==='reset'){Object.assign(p,{zoom:1,rotate:0,dx:0,dy:0,flipH:false,flipV:false})}
    sync();schedule()}));
  $('#oname').addEventListener('input',e=>{if(S.cur)S.cur.outName=e.target.value})}
const norm=a=>{a=((a%360)+360)%360;return a>180?a-360:a};
function outs(){document.querySelectorAll('#controls .ctl').forEach(r=>{const i=r.querySelector('input[type=range]'),o=r.querySelector('output');if(i&&o)o.textContent=(+i.value%1?(+i.value).toFixed(2):i.value)})}
function sync(){const it=S.cur;if(!it)return;
  document.querySelectorAll('#controls [data-p]').forEach(el=>{const v=it.p[el.dataset.p];if(el.type==='checkbox')el.checked=!!v;else el.value=v});
  document.querySelectorAll('#controls details').forEach(d=>d.style.display=d.dataset.kinds.split(' ').includes(it.info.kind)?'':'none');
  if(it.info.kind==='anim'){const n=it.info.frames;['start','end','maxFrames'].forEach(k=>{const e=document.querySelector('[data-p='+k+']');e.max=Math.max(1,n-1)+(k==='maxFrames'?1:0)})}
  if(it.info.kind==='video'){['vstart','vdur'].forEach(k=>{document.querySelector('[data-p='+k+']').max=Math.max(1,Math.ceil(it.info.duration))})}
  if(it.info.kind==='audio'){['astart','adur'].forEach(k=>{document.querySelector('[data-p='+k+']').max=Math.max(1,Math.ceil(it.info.duration))})}
  $('#oname').value=it.outName;outs()}

/* ---------- preview ---------- */
let busy=false,dirty=false,prevURL=null,liveTimer=null;
function schedule(){dirty=true;if(!busy)pump()}
async function pump(){
  const it=S.cur;if(!it||it.info.kind==='audio'){updInfo();return}
  busy=true;dirty=false;
  try{const r=await fetch('/api/render',{method:'POST',headers:H,body:JSON.stringify({id:it.id,params:it.p,frame:it.frame,t:it.t})});
    if(!r.ok){const e=await r.json().catch(()=>({}));throw new Error(e.error||('HTTP '+r.status))}
    it.frames=+r.headers.get('X-Frames');it.bytes=+r.headers.get('X-Bytes');it.ew=+r.headers.get('X-Width');it.eh=+r.headers.get('X-Height');
    const url=URL.createObjectURL(await r.blob());$('#prev').src=url;$('#prevDev').src=url;if(prevURL)URL.revokeObjectURL(prevURL);prevURL=url;
    layout();updInfo()}catch(e){$('#info').textContent=e.message}
  busy=false;if(dirty)pump()
  if(S.connected)sendLive()
}
async function sendLive(){
  const it=S.cur;if(!it||!S.connected)return;
  clearTimeout(liveTimer);
  liveTimer=setTimeout(async()=>{
    liveTimer=null;
    try{
      const r=await fetch('/api/render',{method:'POST',headers:H,body:JSON.stringify({id:it.id,params:it.p,frame:it.frame,t:it.t,live:1})});
      if(!r.ok)return;
      const ab=await r.arrayBuffer();
      const b64=btoa(String.fromCharCode(...new Uint8Array(ab)));
      await api('/api/live',{frame:b64});
    }catch(e){}
  },150);
}
function layout(){const it=S.cur;if(!it||!it.ew)return;const k=+$('#view').value;
  const st=$('#stage');st.style.width=it.ew*k+'px';st.style.height=it.eh*k+'px';
  const o=it.p.orient,pd=$('#prevDev');pd.style.transform=o==='cw'?'rotate(90deg)':o==='ccw'?'rotate(-90deg)':'none'}
function updInfo(){const it=S.cur;if(!it)return;const i=it.info;let s=i.name+' - '+i.kind;
  if(i.w)s+=' - '+i.w+'x'+i.h;if(i.kind==='anim'||i.kind==='video')s+=' - '+i.frames+' source frames';
  if(i.kind==='audio')s=i.name+' - audio - '+i.duration+' s';
  if(it.bytes!=null&&i.kind!=='audio')s+=' | result: '+(it.frames>1?it.frames+' frames, ':'')+fmtKB(it.bytes);
  $('#info').textContent=s}
$('#view').addEventListener('input',layout);
$('#guides').addEventListener('change',e=>$('#stage').classList.toggle('guides',e.target.checked));

/* drag to move, wheel to zoom */
(function(){const st=$('#stage');let d=null;
  st.addEventListener('pointerdown',e=>{if(!S.cur)return;d={x:e.clientX,y:e.clientY};st.setPointerCapture(e.pointerId);st.classList.add('drag')});
  st.addEventListener('pointermove',e=>{if(!d||!S.cur)return;const k=+$('#view').value,p=S.cur.p;
    p.dx=Math.round(p.dx+(e.clientX-d.x)/k);p.dy=Math.round(p.dy+(e.clientY-d.y)/k);d.x=e.clientX;d.y=e.clientY;sync();schedule()});
  const end=()=>{d=null;st.classList.remove('drag')};st.addEventListener('pointerup',end);st.addEventListener('pointercancel',end);
  st.addEventListener('wheel',e=>{if(!S.cur)return;e.preventDefault();const p=S.cur.p,r=st.getBoundingClientRect(),k=+$('#view').value;
    const cx=(e.clientX-r.left)/k-S.cur.ew/2,cy=(e.clientY-r.top)/k-S.cur.eh/2;
    const z2=Math.min(6,Math.max(0.1,p.zoom*Math.exp(-e.deltaY*0.0015))),f=z2/p.zoom;
    p.dx=Math.round(cx+(p.dx-cx)*f);p.dy=Math.round(cy+(p.dy-cy)*f);p.zoom=Math.round(z2*100)/100;sync();schedule()},{passive:false})})();

/* ---------- animation scrubber ---------- */
let playT=null;
function setFrameUI(){const it=S.cur;if(!it)return;const bar=$('#animBar'),a=it.info.kind==='anim',v=it.info.kind==='video';
  bar.style.display=(a||v)?'flex':'none';if(!(a||v))return;const f=$('#frame');
  if(a){f.max=it.info.frames-1;f.step=1;f.value=it.frame;$('#frameLbl').textContent='frame '+(it.frame+1)+'/'+it.info.frames}
  else{f.max=it.info.duration;f.step=0.1;f.value=it.t;$('#frameLbl').textContent=it.t.toFixed(1)+' s'}}
$('#frame').addEventListener('input',e=>{const it=S.cur;if(!it)return;if(it.info.kind==='anim')it.frame=+e.target.value;else it.t=+e.target.value;setFrameUI();schedule()});
function restartPlay(){if(playT){stopPlay();startPlay()}}
function startPlay(){const it=S.cur;if(!it)return;$('#btnPlay').textContent='\u23F8 Pause';
  playT=setInterval(()=>{const c=S.cur;if(!c)return stopPlay();if(busy)return;
    if(c.info.kind==='anim'){c.frame=(c.frame+1)%c.info.frames}else{c.t=(c.t+Math.max(0.05,c.p.frameMs/1000))%Math.max(0.1,c.info.duration)}
    setFrameUI();schedule()},Math.max(60,S.cur.p.frameMs))}
function stopPlay(){clearInterval(playT);playT=null;$('#btnPlay').textContent='\u25B6 Play'}
$('#btnPlay').addEventListener('click',()=>playT?stopPlay():startPlay());

/* ---------- files ---------- */
async function openFile(file){
  try{const d=await api('/api/open?name='+encodeURIComponent(file.name),file,'raw');
    const it={id:d.id,info:d,p:Object.assign({},DEF),frame:0,t:0,outName:d.name.replace(/\.[^.]+$/,'').replace(/[^A-Za-z0-9 _()-]/g,'_').slice(0,40)};
    if(d.kind==='audio'&&!(S.dev&&S.dev.features.audio)&&S.connected)toast('Note: the device firmware has audio turned off','');
    S.items.push(it);renderQueue();select(it)}catch(e){toast(file.name+': '+e.message,'err')}}
async function openList(files){for(const f of files)await openFile(f)}
function renderQueue(){const q=$('#queue');q.innerHTML='';
  for(const it of S.items){const el=document.createElement('div');el.className='qi'+(it===S.cur?' on':'');
    const img=document.createElement('img');img.alt='';
    if(it.info.kind==='audio'){img.src='data:image/svg+xml,'+encodeURIComponent('<svg xmlns="http://www.w3.org/2000/svg" width="38" height="38"><rect width="38" height="38" fill="#241a49"/><text x="19" y="26" font-size="20" text-anchor="middle" fill="#c084fc">&#9835;</text></svg>')}
    else fetch('/api/thumb?id='+it.id,{headers:{'X-Studio':TOKEN}}).then(r=>r.ok?r.blob():null).then(b=>{if(b)img.src=URL.createObjectURL(b)});
    const n=document.createElement('div');n.className='n';n.innerHTML='<span></span><small></small>';n.firstChild.textContent=it.info.name;n.lastChild.textContent=it.info.kind;
    el.append(img,n);el.addEventListener('click',()=>select(it));q.append(el)}}
function select(it){stopPlay();S.cur=it;$('#empty').style.display='none';$('#work').style.display='grid';
  renderQueue();sync();setFrameUI();it.bytes=null;layout();schedule();
  $('#stage').style.display=it.info.kind==='audio'?'none':'block'}
async function closeCur(){const it=S.cur;if(!it)return;stopPlay();await api('/api/close',{id:it.id}).catch(()=>{});
  S.items=S.items.filter(x=>x!==it);S.cur=null;renderQueue();
  if(S.items.length)select(S.items[S.items.length-1]);else{$('#work').style.display='none';$('#empty').style.display='block'}}
$('#btnClose').addEventListener('click',closeCur);
const drop=$('#drop'),inp=$('#file');
drop.addEventListener('click',()=>inp.click());
inp.addEventListener('change',()=>{openList([...inp.files]);inp.value=''});
['dragenter','dragover'].forEach(v=>drop.addEventListener(v,e=>{e.preventDefault();drop.classList.add('over')}));
['dragleave','drop'].forEach(v=>drop.addEventListener(v,e=>{e.preventDefault();drop.classList.remove('over')}));
drop.addEventListener('drop',e=>openList([...e.dataTransfer.files]));
document.addEventListener('dragover',e=>e.preventDefault());document.addEventListener('drop',e=>{e.preventDefault();if(e.dataTransfer.files.length)openList([...e.dataTransfer.files])});
document.addEventListener('paste',e=>{const fs=[...(e.clipboardData?e.clipboardData.files:[])];if(fs.length){e.preventDefault();openList(fs.map((f,i)=>f.name&&f.name!=='image.png'?f:new File([f],'pasted'+(i||'')+'.png',{type:f.type})))}});
$('#btnUrl').addEventListener('click',async()=>{const u=$('#url').value.trim();if(!u)return;
  try{const d=await api('/api/open_url',{url:u});const it={id:d.id,info:d,p:Object.assign({},DEF),frame:0,t:0,outName:d.name.replace(/\.[^.]+$/,'').replace(/[^A-Za-z0-9 _()-]/g,'_').slice(0,40)};
    S.items.push(it);renderQueue();select(it);$('#url').value=''}catch(e){toast(e.message,'err')}});

/* ---------- convert / send ---------- */
const logEl=$('#log');
function specFor(it){const p=Object.assign({},it.p,{frame:it.frame,t:it.t});return{id:it.id,params:p,name:it.outName||it.info.name}}
async function runJob(items,o){
  logEl.style.display='block';logEl.textContent='';
  try{const j=await api('/api/convert',Object.assign({items:items.map(specFor)},o));
    while(true){await new Promise(r=>setTimeout(r,350));const s=await api('/api/job?id='+j.id);
      logEl.textContent=s.log.join('\n')+(s.state==='running'&&s.status?'\n... '+s.status:'');logEl.scrollTop=1e9;
      if(s.state!=='running'){
        if(s.state==='error')throw new Error(s.error);
        const bad=s.results.filter(r=>r.error);
        if(o.download){for(let i=0;i<s.results.length;i++){const r=await api('/api/download?job='+j.id+'&i='+i,undefined,'blob');const b=await r.blob();
          const a=document.createElement('a');a.href=URL.createObjectURL(b);a.download=s.results[i].name;a.click();setTimeout(()=>URL.revokeObjectURL(a.href),4000)}}
        toast(bad.length?bad[0].error:(o.send?'Sent to the ESP32':o.save?'Saved on the PC':'Done'),bad.length?'err':'ok');
        if(o.send)devRefresh();return}}}catch(e){toast(e.message,'err');logEl.textContent+='\n'+e.message}}
$('#btnDl').addEventListener('click',()=>S.cur&&runJob([S.cur],{download:true}));
$('#btnSave').addEventListener('click',()=>S.cur&&runJob([S.cur],{save:true}));
$('#btnSend').addEventListener('click',()=>S.cur&&runJob([S.cur],{send:true}));
$('#btnSendPlay').addEventListener('click',()=>S.cur&&runJob([S.cur],{send:true,play:true}));
$('#btnLive').addEventListener('click',async()=>{
  const it=S.cur;if(!it)return;
  try{
    const r=await fetch('/api/render',{method:'POST',headers:H,body:JSON.stringify({id:it.id,params:it.p,frame:it.frame,t:it.t,live:1})});
    if(!r.ok)throw new Error('render failed');
    const blob=await r.blob();
    const arrayBuffer=await blob.arrayBuffer();
    const base64=btoa(String.fromCharCode(...new Uint8Array(arrayBuffer)));
    await api('/api/live',{frame:base64});
    toast('Live frame sent to device','ok');
  }catch(e){toast(e.message,'err')};});
$('#btnSendAll').addEventListener('click',()=>S.items.length&&runJob(S.items,{send:true}));
$('#btnAll').addEventListener('click',()=>{if(!S.cur)return;const keep=['start','end','vstart','vdur','as','astart','adur'];
  for(const it of S.items){if(it===S.cur)continue;const k=it.info.kind;if(k==='audio'||S.cur.info.kind==='audio')continue;
    const mine=Object.assign({},S.cur.p);for(const x of keep)mine[x]=it.p[x];it.p=mine}toast('Settings copied to the other pictures','ok')});

/* ---------- connection and device ---------- */
async function loadCfg(){S.cfg=await api('/api/config');$('#ip').value=S.cfg.ip||'';$('#token').value=S.cfg.token||'';$('#outdir').value=S.cfg.outdir||'';$('#saveCopy').checked=!!S.cfg.save_copy}
async function saveCfg(){await api('/api/config',{ip:$('#ip').value,token:$('#token').value,outdir:$('#outdir').value,save_copy:$('#saveCopy').checked})}
function chip(t,k){const c=$('#chip');c.textContent=t;c.className='chip '+(k||'')}
async function connect(){chip('connecting...','');try{await saveCfg();const d=await api('/dev/api/status');S.dev=d;S.connected=true;
  chip(d.name+' v'+d.version+' - '+d.wifi.ip,'ok');renderDevStats();devFiles();
    $('#btnLive').hidden=!S.connected;}catch(e){S.connected=false;S.dev=null;chip('not connected','err');toast(e.message,'err')}}
$('#btnConn').addEventListener('click',connect);$('#ip').addEventListener('keydown',e=>{if(e.key==='Enter')connect()});
$('#btnSaveCfg').addEventListener('click',async()=>{await saveCfg();toast('Saved','ok')});
function renderDevStats(){const d=S.dev,b=$('#devStats');if(!d){b.innerHTML='<div class="dim">Not connected.</div>';return}
  const sd=d.sd.ready?fmtKB(d.sd.free)+' free of '+fmtKB(d.sd.total):'no card';
  const cells=[['Device',d.name+' v'+d.version],['Wi-Fi',d.wifi.connected?d.wifi.ssid+' ('+d.wifi.rssi+' dBm)':'hotspot only'],['Address',d.wifi.ip+' / '+d.wifi.host],['SD card',sd],
   ['Memory',Math.round(d.heap.free/1024)+' KB free'],['Screen',d.screen+(d.slideshow.active?' ('+d.slideshow.type+')':'')],['Audio',d.features.audio?'on':'off in firmware']];
  b.innerHTML=cells.map(c=>'<div class="stat"><span class="dim">'+c[0]+'</span><b></b></div>').join('');
  [...b.querySelectorAll('b')].forEach((e,i)=>e.textContent=cells[i][1])}
async function devRefresh(){if(!S.connected)return;try{S.dev=await api('/dev/api/status');renderDevStats();devFiles()}catch(e){}}
async function devFiles(){if(!S.connected)return;const box=$('#dFiles');
  try{const d=await api('/dev/api/files?folder='+$('#dFolder').value+'&limit=200');box.innerHTML='';
    if(!d.items.length){box.innerHTML='<div class="dim">No files.</div>';return}
    d.items.sort((a,b)=>a.name.localeCompare(b.name,undefined,{numeric:true}));
    for(const f of d.items){const r=document.createElement('div');r.className='f';const n=document.createElement('span');n.className='n';n.textContent=f.name;
      const s=document.createElement('span');s.className='dim';s.textContent=fmtKB(f.size);
      const p=document.createElement('button');p.className='btn sm';p.textContent='Show';
      p.onclick=()=>dcall((f.type==='audio'?'/dev/api/audio/play?file=':'/dev/api/media/play?file=')+encodeURIComponent(f.path));
      const x=document.createElement('button');x.className='btn sm';x.textContent='Delete';
      x.onclick=async()=>{if(confirm('Delete '+f.name+'?')){await dcall('/dev/api/delete?file='+encodeURIComponent(f.path));devFiles()}};
      r.append(n,s,p,x);box.append(r)}}catch(e){box.innerHTML='<div class="dim"></div>';box.firstChild.textContent=e.message}}
async function dcall(u){try{await api(u);toast('Done','ok');setTimeout(devRefresh,700)}catch(e){toast(e.message,'err')}}
$('#dFolder').addEventListener('change',devFiles);$('#dRefresh').addEventListener('click',devRefresh);
$('#dStop').addEventListener('click',()=>dcall('/dev/api/media/stop'));
$('#dSlide').addEventListener('click',()=>dcall('/dev/api/slideshow/start?type='+$('#ssType').value+'&interval='+$('#ssSec').value+'&shuffle='+($('#ssShuf').checked?1:0)));
$('#dLed').addEventListener('click',()=>dcall('/dev/api/led?state=toggle'));
$('#dRestart').addEventListener('click',()=>{if(confirm('Restart the device?'))dcall('/dev/api/restart')});
$('#dOta').addEventListener('click',()=>$('#dOtaFile').click());
$('#dOtaFile').addEventListener('change',async()=>{
  const f=$('#dOtaFile').files[0];if(!f)return;
  if(!f.name.toLowerCase().endsWith('.bin')){toast('Select a .bin firmware file','err');return;}
  if(!confirm('Flash '+f.name+' to the device? A bad flash can brick it until USB reflash.'))return;
  try{
    const msg=$('#dOtaMsg');msg.textContent='Uploading...';
    const fd=new FormData();fd.append('file',f);
    const r=await fetch('/dev/api/ota',{method:'POST',headers:{'X-Studio':TOKEN},body:fd});
    const d=await r.json().catch(()=>({}));
    if(!r.ok||d.ok===false)throw new Error(d.error||('HTTP '+r.status));
    msg.textContent='Flashed OK - device restarting';
    toast('OTA uploaded, device rebooting','ok');
    setTimeout(devRefresh,3000);
  }catch(e){$('#dOtaMsg').textContent='';toast(e.message,'err')};
  $('#dOtaFile').value='';
});
function tab(ed){$('#pEditor').style.display=ed?'':'none';$('#pDevice').style.display=ed?'none':'grid';$('#navEd').classList.toggle('on',ed);$('#navDev').classList.toggle('on',!ed);if(!ed)devRefresh()}
$('#navEd').addEventListener('click',()=>tab(true));$('#navDev').addEventListener('click',()=>tab(false));

buildControls();
loadCfg().then(()=>{if(S.cfg.ip)connect()}).catch(e=>toast(e.message,'err'));
</script></body></html>
'''


# ===================================================================
# main
# ===================================================================

def main():
    ap = argparse.ArgumentParser(description="MAI Core Studio: convert and send pictures, GIFs, video and audio")
    ap.add_argument("--ip", help="ESP32 address (saved)")
    ap.add_argument("--token", help="API token of the device (saved)")
    ap.add_argument("--outdir", help="folder for saved copies (saved)")
    ap.add_argument("--host", default="127.0.0.1", help="address to listen on (default: this computer only)")
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--no-browser", action="store_true")
    a = ap.parse_args()

    load_cfg()
    for k in ("ip", "token", "outdir"):
        if getattr(a, k):
            cfg[k] = getattr(a, k)
    save_cfg()

    srv = Server((a.host, a.port), Handler)
    srv.open_host = a.host not in ("127.0.0.1", "localhost", "::1")
    url = f"http://127.0.0.1:{a.port}/" if not srv.open_host else f"http://{a.host}:{a.port}/"
    print(f"MAI Studio {VERSION} running at {url}   (Ctrl+C to stop)")
    print(f"  video: {'yes' if _has_cv2() else 'no (pip install opencv-python)'}   "
          f"audio: {'yes' if shutil.which('ffmpeg') else 'no (install ffmpeg)'}")
    if srv.open_host:
        print("  WARNING: listening on the network. Anyone who can open this page can send files to your ESP32.")
    if not a.no_browser:
        threading.Timer(0.6, lambda: webbrowser.open(url)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("\nbye")


if __name__ == "__main__":
    main()
