#!/usr/bin/env python3
"""
One 1920x1080 video showing every logged parameter: the gauge cluster and GPS
map from render_overlay.py, plus a data panel (wheel speeds, GPS speed,
heading, altitude, satellites, HDOP, position, local time) and an altitude
profile. Columns that are missing from the CSV show "--".

  python render_all.py --csv drive.csv --out renders/drive_all.mp4 --tz-offset -6
  python render_all.py --csv drive.csv --preview 600 --preview-out frame.png
"""

import argparse
import csv
import json
import math
import multiprocessing as mp
import os
import shutil
import subprocess
import sys
from datetime import datetime, timedelta

import numpy as np
from PIL import Image, ImageDraw

import render_overlay as ro

W, H = 1920, 1080
HERE = os.path.dirname(os.path.abspath(__file__))
PANEL = (16, 19, 26, 255)
DIM = (150, 160, 178, 255)
WHITE = (255, 255, 255, 255)
AMBER = (255, 196, 0, 255)
COMPASS = ("N", "NE", "E", "SE", "S", "SW", "W", "NW")


class Scene:
    def __init__(self, csv_path, tz_offset):
        with open(os.path.join(HERE, "configs", "cluster_1080p.json")) as f:
            cfg = ro.deep_merge(ro.DEFAULT_CONFIG, json.load(f))
        cfg["map"] = dict(cfg["map"], enabled=True, size=520, panel_opacity=1.0)
        ro.MapOverlay.SS = 2                      # 4x is very slow at this map size

        self.tz = tz_offset
        self.log = ro.Log(csv_path, cfg)          # also sorts and stitches the timeline
        self.hud, self.hx, self.hy = ro.build_hud(cfg, W, H, cfg.get("font"))
        self.map = ro.MapOverlay(cfg, self.log, H)

        with open(csv_path, newline="") as f:
            rows = list(csv.DictReader(f))
        self.utc = [r.get("utc", "") for r in rows]

        def col(name):
            out = []
            for r in rows:
                try:
                    out.append(float(r[name]))
                except (KeyError, ValueError, TypeError):
                    out.append(np.nan)
            return np.array(out)

        self.data = {n: col(n) for n in (
            "wheel_fl", "wheel_fr", "wheel_rl", "wheel_rr", "gps_speed", "gps_heading",
            "gps_alt_ft", "gps_sats", "gps_hdop", "gps_lat", "gps_lon")}

        self.f_big = ro.load_font(None, 40)
        self.f_mid = ro.load_font(None, 28)
        self.f_lbl = ro.load_font(None, 18)
        self.base = self._build_base()

    # altitude profile: static line, only the position marker moves
    PROFILE = (1400, 620, 1880, 800)

    def _build_base(self):
        img = Image.new("RGBA", (W, H), (0, 0, 0, 255))
        d = ImageDraw.Draw(img)
        d.rounded_rectangle([40, 40, 560, 660], radius=16, fill=PANEL)
        x0, y0, x1, y1 = self.PROFILE
        d.rounded_rectangle([x0, y0, x1, y1], radius=16, fill=PANEL)
        d.text((x0 + 18, y0 + 12), "ALTITUDE (ft)", font=self.f_lbl, fill=DIM)
        alt = self.data["gps_alt_ft"]
        ok = ~np.isnan(alt)
        self.profile_pts = None
        if ok.sum() > 1:
            t = self.log.t
            lo, hi = float(alt[ok].min()), float(alt[ok].max())
            span = max(hi - lo, 1.0)
            px = x0 + 20 + (t[ok] - t[0]) / max(t[-1] - t[0], 1e-9) * (x1 - x0 - 40)
            py = y1 - 18 - (alt[ok] - lo) / span * (y1 - y0 - 70)
            d.line(list(zip(px, py)), fill=(120, 170, 255, 255), width=2)
            d.text((x1 - 18, y0 + 12), f"low {lo:.0f}  high {hi:.0f}", font=self.f_lbl, fill=DIM, anchor="ra")
            self.profile_pts = (t[ok], px, py)
        return img

    def _at(self, name, i):
        v = self.data[name][i]
        return None if np.isnan(v) else float(v)

    def frame(self, t, flash_on):
        log = self.log
        img = self.base.copy()
        d = ImageDraw.Draw(img)
        i = min(max(int(np.searchsorted(log.t, t, side="right")) - 1, 0), len(log.t) - 1)

        def fmt(v, spec, unit=""):
            return "--" if v is None else format(v, spec) + unit

        def field(x, y, label, value, font=None):
            d.text((x, y), label, font=self.f_lbl, fill=DIM)
            d.text((x, y + 24), value, font=font or self.f_big, fill=WHITE)

        clock = "--"
        if i < len(self.utc) and self.utc[i]:
            u = datetime.fromisoformat(self.utc[i].replace("Z", "+00:00"))
            u += timedelta(hours=self.tz, seconds=t - log.t[i])
            clock = u.strftime("%I:%M:%S.") + str(u.microsecond // 100000) + u.strftime(" %p")
        el = max(t - log.t0, 0)
        field(70, 62, "LOCAL TIME", clock)
        field(400, 62, "ELAPSED", f"{int(el // 60):02d}:{int(el % 60):02d}")

        d.text((70, 148), "WHEEL SPEEDS (mph)", font=self.f_lbl, fill=AMBER)
        for name, label, x, y in (("wheel_fl", "FRONT LEFT", 70, 180), ("wheel_fr", "FRONT RIGHT", 320, 180),
                                  ("wheel_rl", "REAR LEFT", 70, 260), ("wheel_rr", "REAR RIGHT", 320, 260)):
            field(x, y, label, fmt(self._at(name, i), ".1f"))

        d.text((70, 354), "GPS", font=self.f_lbl, fill=AMBER)
        hdg = self._at("gps_heading", i)
        hdg_s = "--" if hdg is None else f"{hdg:.0f}° {COMPASS[int((hdg + 22.5) // 45) % 8]}"
        field(70, 386, "GPS SPEED (mph)", fmt(self._at("gps_speed", i), ".1f"))
        field(320, 386, "HEADING", hdg_s)
        field(70, 466, "ALTITUDE", fmt(self._at("gps_alt_ft", i), ".0f", " ft"))
        field(320, 466, "SATELLITES / HDOP",
              f"{fmt(self._at('gps_sats', i), '.0f')} / {fmt(self._at('gps_hdop', i), '.2f')}")
        lat, lon = self._at("gps_lat", i), self._at("gps_lon", i)
        field(70, 546, "LATITUDE", fmt(lat, ".6f"), self.f_mid)
        field(320, 546, "LONGITUDE", fmt(lon, ".6f"), self.f_mid)

        brake = log.value("brake", t)
        thr = log.value("throttle", t)
        steer = log.value("steering", t)
        rpm = log.value("rpm", t)
        d.text((70, 618), f"RPM {fmt(rpm, '.0f')}    Throttle {fmt(thr, '.0f', '%')}    Brake {fmt(brake, '.0f')}    "
                          f"Steering {fmt(steer, '+.0f', '°')}", font=self.f_lbl, fill=WHITE)

        img.alpha_composite(self.map.draw(t), (W - 40 - self.map.W, 40))
        if not self.map.have_gps:
            d = ImageDraw.Draw(img)
            d.text((W - 40 - self.map.W // 2, 40 + self.map.H // 2), "NO GPS DATA",
                   font=self.f_mid, fill=DIM, anchor="mm")
        if self.profile_pts:
            pt, px, py = self.profile_pts
            x, y = float(np.interp(t, pt, px)), float(np.interp(t, pt, py))
            d.ellipse([x - 7, y - 7, x + 7, y + 7], fill=AMBER)

        v = {k: log.value(k, t) for k in ("throttle", "brake", "steering", "speed", "rpm")}
        v["gear"] = log.value("gear", t, step=True)
        v["abs"] = log.abs_on(t)
        v["shift"] = log.last_shift(t)
        img.alpha_composite(self.hud.draw(v, flash_on), (self.hx, self.hy))
        return img


_W = {}


def _init(csv_path, tz, start, fps):
    _W.update(scene=Scene(csv_path, tz), start=start, fps=fps)


def _frame(i):
    t = _W["start"] + i / _W["fps"]
    flash = (i // max(1, int(_W["fps"] / 8))) % 2 == 0
    return _W["scene"].frame(t, flash).convert("RGB").tobytes()


def main():
    ap = argparse.ArgumentParser(description="Render every logged parameter into one 1080p video.")
    ap.add_argument("--csv", required=True)
    ap.add_argument("--out", default="all.mp4")
    ap.add_argument("--fps", type=int, default=30)
    ap.add_argument("--start", type=float, default=0.0, help="seconds after log start")
    ap.add_argument("--duration", type=float, help="seconds to render (default: to end of log)")
    ap.add_argument("--tz-offset", type=float, default=-6.0, help="hours added to UTC for the clock")
    ap.add_argument("--workers", type=int, default=os.cpu_count() or 4)
    ap.add_argument("--preview", type=float, help="write one frame at this many seconds and exit")
    ap.add_argument("--preview-out", default="all_preview.png")
    args = ap.parse_args()

    scene = Scene(args.csv, args.tz_offset)
    start = scene.log.t0 + args.start
    if args.preview is not None:
        scene.frame(scene.log.t0 + args.preview, True).convert("RGB").save(args.preview_out)
        print(f"preview written: {args.preview_out}")
        return

    if not shutil.which("ffmpeg"):
        sys.exit("ffmpeg not found on PATH")
    end = scene.log.t[-1] if args.duration is None else start + args.duration
    n = int(math.floor((end - start) * args.fps)) + 1
    cmd = ["ffmpeg", "-y", "-loglevel", "error", "-f", "rawvideo", "-pix_fmt", "rgb24",
           "-s", f"{W}x{H}", "-r", str(args.fps), "-i", "-",
           "-c:v", "libx264", "-preset", "veryfast", "-crf", "21", "-pix_fmt", "yuv420p",
           "-movflags", "+faststart", args.out]
    proc = subprocess.Popen(cmd, stdin=subprocess.PIPE)
    try:
        with mp.Pool(args.workers, initializer=_init,
                     initargs=(args.csv, args.tz_offset, start, args.fps)) as pool:
            for i, data in enumerate(pool.imap(_frame, range(n), chunksize=8)):
                proc.stdin.write(data)
                if i % (args.fps * 60) == 0:
                    print(f"  {i / args.fps:6.0f} s / {n / args.fps:.0f} s", flush=True)
    finally:
        proc.stdin.close()
        rc = proc.wait()
    if rc:
        sys.exit(f"ffmpeg failed ({rc})")
    print(f"done: {args.out}")


if __name__ == "__main__":
    main()
