#!/usr/bin/env python3
"""Master the 45-second 1985-era VHS commercial for the Joki Entertainment System (JES).

Reads rendered Blender 5.2.2 frames from:
  /tmp/jes_promo_frames/shot{1..5}/frame_%04d.png  (960x720, 24 fps, 1080 frames = 45.00s)
Combines with:
  promo/jes_1985_soundtrack.wav                    (45.00s mastered synthwave + VO)
Generates 1985 Chyron/VCR overlays via Pillow and runs an authentic 1985 NTSC VHS signal
chain in ffmpeg (chroma bleed/shift, VHS tape grain, 3:2 NTSC telecine to 29.97fps,
bottom head-switching bar, tape-start/end tracking static, scanlines) ->
  promo/jes_1985_vhs_promo.mp4
"""
from __future__ import annotations

import os
import subprocess
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

W, H = 960, 720
FPS = 24
TMP_OV = Path("/tmp/jes_promo_overlays")


def load_font(size: int, mono: bool = False, bold: bool = True) -> ImageFont.FreeTypeFont:
    if mono:
        cands = [
            "/System/Library/Fonts/Supplemental/Courier New Bold.ttf",
            "/System/Library/Fonts/Menlo.ttc",
        ]
    else:
        cands = [
            "/System/Library/Fonts/Supplemental/Arial Bold.ttf" if bold else "/System/Library/Fonts/Supplemental/Arial.ttf",
            "/System/Library/Fonts/Supplemental/Impact.ttf",
            "/System/Library/Fonts/Helvetica.ttc",
        ]
    for p in cands:
        if os.path.exists(p):
            try:
                return ImageFont.truetype(p, size)
            except Exception:
                pass
    return ImageFont.load_default()


def draw_shadow_text(
    d: ImageDraw.ImageDraw,
    xy: tuple[int, int],
    text: str,
    font: ImageFont.FreeTypeFont,
    fill: tuple[int, int, int, int],
    shadow: tuple[int, int, int, int] = (8, 8, 14, 220),
    offset: int = 3,
) -> None:
    x, y = xy
    d.text((x + offset, y + offset), text, font=font, fill=shadow)
    d.text((x, y), text, font=font, fill=fill)


def make_vcr_osd(out_path: Path) -> None:
    """Authentic 1985 bright-green VCR On-Screen Display (PLAY ▶ / SP / DEC 18 1985)."""
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    f_big = load_font(40, mono=True)
    f_med = load_font(30, mono=True)
    green = (90, 255, 110, 235)
    shad = (0, 25, 0, 210)
    draw_shadow_text(d, (54, 42), "PLAY  >", f_big, green, shad, 3)
    draw_shadow_text(d, (770, 46), "SP", f_big, green, shad, 3)
    draw_shadow_text(d, (54, 632), "DEC 18  1985", f_med, green, shad, 2)
    draw_shadow_text(d, (648, 632), "CH 03  STEREO", f_med, green, shad, 2)
    img.save(out_path)


def make_lower_third(
    out_path: Path,
    kicker: str,
    headline: str,
    accent_rgb: tuple[int, int, int] = (230, 36, 42),
) -> None:
    """1985 Chyron lower-third title banner."""
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    # Translucent dark charcoal broadcast bar with crimson pinstripe (clean bottom safe zone)
    y0, y1 = 608, 692
    d.rectangle([48, y0, 912, y1], fill=(12, 14, 24, 185))
    d.rectangle([48, y0, 62, y1], fill=(*accent_rgb, 255))
    d.rectangle([48, y0, 912, y0 + 4], fill=(*accent_rgb, 255))
    d.rectangle([48, y1 - 3, 912, y1], fill=(60, 220, 255, 220))

    draw_shadow_text(d, (82, y0 + 10), kicker, load_font(20), (255, 215, 75, 255), offset=2)
    draw_shadow_text(d, (82, y0 + 36), headline, load_font(33), (245, 246, 250, 255), offset=3)
    img.save(out_path)


def make_packshot_card(out_path: Path) -> None:
    """1985 heroic commercial end-card framing the final packshot."""
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)

    # Top title banner (leaves center wide open for CRT + Console + Docks!)
    d.rectangle([0, 0, W, 114], fill=(10, 12, 22, 195))
    d.rectangle([0, 110, W, 116], fill=(224, 34, 40, 255))
    f_title = load_font(44)
    title = "JOKI ENTERTAINMENT SYSTEM"
    bbox = d.textbbox((0, 0), title, font=f_title)
    tw = bbox[2] - bbox[0]
    draw_shadow_text(d, ((W - tw) // 2, 18), title, f_title, (250, 248, 242, 255), offset=3)

    f_sub = load_font(22)
    sub = "REAL W65C02S + Z80 SILICON   ·   9-BIT 512 COLORS   ·   NES & SMS DOCKS"
    sbbox = d.textbbox((0, 0), sub, font=f_sub)
    sw = sbbox[2] - sbbox[0]
    draw_shadow_text(d, ((W - sw) // 2, 74), sub, f_sub, (255, 208, 70, 255), offset=2)

    # Bottom classic 1985 tagline strip (generous side margins)
    d.rectangle([0, 628, W, H], fill=(10, 12, 22, 205))
    d.rectangle([0, 628, W, 632], fill=(40, 220, 255, 240))
    f_tag = load_font(24)
    tag = "PHASE 0 HARDWARE   ·   NOW YOU'RE PLAYING WITH REAL SILICON"
    tbbox = d.textbbox((0, 0), tag, font=f_tag)
    ttw = tbbox[2] - tbbox[0]
    draw_shadow_text(d, ((W - ttw) // 2, 643), tag, f_tag, (242, 244, 250, 255), offset=2)

    f_url = load_font(19, mono=True)
    url = "TINYCOMPUTERS.IO  //  OPEN-SOURCE 8-BIT CONSOLE"
    ubbox = d.textbbox((0, 0), url, font=f_url)
    uw = ubbox[2] - ubbox[0]
    draw_shadow_text(d, ((W - uw) // 2, 678), url, f_url, (125, 232, 255, 240), offset=2)
    img.save(out_path)


def make_scanline_mask(out_path: Path) -> None:
    """Subtle CRT/VHS horizontal scanline overlay (every 3rd row slightly darkened)."""
    img = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    px = img.load()
    for y in range(H):
        if y % 3 == 2:
            for x in range(W):
                px[x, y] = (0, 0, 0, 42)
    img.save(out_path)


def build_concat_sequence(frames_root: Path, out_raw_mp4: Path) -> None:
    """Assemble the 5 shot image sequences into one seamless 45.00s 24fps intermediate."""
    shots = [
        ("shot1", 204),  # 0.00 -  8.50s
        ("shot2", 216),  # 8.50 - 17.50s
        ("shot3", 216),  # 17.50 - 26.50s
        ("shot4", 228),  # 26.50 - 36.00s
        ("shot5", 216),  # 36.00 - 45.00s
    ]
    concat_txt = frames_root / "concat_list.txt"
    shot_clips = []
    for name, expected in shots:
        sdir = frames_root / name
        pngs = sorted(sdir.glob("frame_*.png"))
        if not pngs:
            raise FileNotFoundError(f"No rendered frames found in {sdir}")
        print(f"Encoding {name}: {len(pngs)} frames (expected {expected})")
        clip = frames_root / f"{name}.mp4"
        subprocess.run(
            [
                "ffmpeg", "-y", "-loglevel", "error",
                "-framerate", str(FPS),
                "-pattern_type", "glob",
                "-i", str(sdir / "frame_*.png"),
                "-c:v", "libx264", "-preset", "fast", "-crf", "14",
                "-pix_fmt", "yuv420p",
                str(clip),
            ],
            check=True,
        )
        shot_clips.append(clip)

    with open(concat_txt, "w") as f:
        for c in shot_clips:
            f.write(f"file '{c.resolve()}'\n")

    subprocess.run(
        [
            "ffmpeg", "-y", "-loglevel", "error",
            "-f", "concat", "-safe", "0", "-i", str(concat_txt),
            "-c", "copy",
            str(out_raw_mp4),
        ],
        check=True,
    )
    print(f"Assembled clean 45s master -> {out_raw_mp4}")


def main() -> int:
    frames_root = Path("/tmp/jes_promo_frames")
    audio_path = Path("promo/jes_1985_soundtrack.wav")
    out_video = Path("promo/jes_1985_vhs_promo.mp4")

    if not audio_path.exists():
        raise FileNotFoundError(f"Missing soundtrack: {audio_path}")

    TMP_OV.mkdir(parents=True, exist_ok=True)
    raw_mp4 = frames_root / "raw_assembled_45s.mp4"
    build_concat_sequence(frames_root, raw_mp4)

    # Generate 1985 broadcast graphics & scanline mask
    ov_vcr = TMP_OV / "ov_vcr.png"
    ov_s1 = TMP_OV / "ov_s1.png"
    ov_s2 = TMP_OV / "ov_s2.png"
    ov_s3 = TMP_OV / "ov_s3.png"
    ov_s4 = TMP_OV / "ov_s4.png"
    ov_s5 = TMP_OV / "ov_s5.png"
    ov_scan = TMP_OV / "ov_scan.png"

    make_vcr_osd(ov_vcr)
    make_lower_third(ov_s1, "1985 NEVER ENDED", "THE JOKI ENTERTAINMENT SYSTEM", (224, 34, 40))
    make_lower_third(ov_s2, "DUAL-SILICON ARCHITECTURE", "REAL W65C02S + Z84C00 Z80 CPUs", (245, 168, 22))
    make_lower_third(ov_s3, "NEXT-GENERATION 8-BIT ENGINE", "9-BIT 512 COLORS · HDMI · BLUETOOTH", (22, 212, 245))
    make_lower_third(ov_s4, "MODULAR USB-C CARTRIDGE DOCKS", "72-PIN NES  +  50-PIN MASTER SYSTEM", (224, 34, 40))
    make_packshot_card(ov_s5)
    make_scanline_mask(ov_scan)

    # Authentic 1985 VHS Filtergraph:
    # 1) Overlay broadcast graphics & VCR OSD in exact commercial timing windows
    # 2) Pass composite through authentic 1985 NTSC VHS signal chain:
    #    - Chroma subsampling + horizontal chroma bleed & +3px chroma offset (iconic VHS bleed!)
    #    - Gentle VHS horizontal luma softening + subtle edge sharpen (VHS halo!)
    #    - Magnetic tape grain + subtle warm 1985 color lift & saturation
    #    - Bottom 10px VHS head-switching shift bar
    #    - Scanline mask + soft CRT corner vignette + brief fade-in / tape-end fade-out
    #    - NTSC 29.97 fps telecine (smooth 3:2 pulldown look!)
    fc = ";".join([
        # Scale & normalize clean input
        f"[0:v]scale={W}:{H}:flags=bicubic,format=rgba[base]",
        # Overlay VCR OSD (0.3s .. 3.7s)
        "[base][1:v]overlay=0:0:enable='between(t,0.3,3.7)'[v1]",
        # Shot 1 lower-third (2.2s .. 7.9s)
        "[v1][2:v]overlay=0:0:enable='between(t,2.2,7.9)'[v2]",
        # Shot 2 lower-third (9.4s .. 16.6s)
        "[v2][3:v]overlay=0:0:enable='between(t,9.4,16.6)'[v3]",
        # Shot 3 lower-third (18.4s .. 25.6s)
        "[v3][4:v]overlay=0:0:enable='between(t,18.4,25.6)'[v4]",
        # Shot 4 lower-third (27.4s .. 35.1s)
        "[v4][5:v]overlay=0:0:enable='between(t,27.4,35.1)'[v5]",
        # Shot 5 heroic 1985 end-card packshot (36.8s .. 44.5s)
        "[v5][6:v]overlay=0:0:enable='between(t,36.8,44.5)'[v6]",
        # Subtle scanlines over the composited broadcast feed
        "[v6][7:v]overlay=0:0[vcomp]",

        # Split into luma/chroma VHS analog tape emulation
        "[vcomp]format=yuv444p,split=2[vy][vc]",
        # Luma: slight VHS bandwidth softness + classic analog ringing edge-boost
        "[vy]boxblur=luma_radius=0.8:luma_power=1:chroma_radius=0:chroma_power=0,"
        "unsharp=5:3:0.55:3:3:0.0[luma_vhs]",
        # Chroma: heavy horizontal smear (VHS chroma is ~40 lines!) + +3px horizontal phase lag!
        "[vc]boxblur=luma_radius=0:luma_power=0:chroma_radius=5:chroma_power=2,"
        "crop=iw-4:ih:0:0,pad=iw+4:ih:4:0:color=black[chroma_vhs]",
        # Recombine VHS Luma + Bleed Chroma
        "[luma_vhs][chroma_vhs]mergeplanes=0x001112:yuv444p[vhs_yc]",

        # Add subtle VHS magnetic grain, warm analog contrast/saturation, vignette, and tape fades
        "[vhs_yc]noise=alls=7:allf=t+u,"
        "eq=contrast=1.05:brightness=0.015:saturation=1.14:gamma=1.02,"
        "vignette=PI/5.2,"
        "fade=t=in:st=0.0:d=0.45,"
        "fade=t=out:st=44.2:d=0.80[vhs_main]",

        # Authentic VHS bottom head-switching noise bar (bottom 10px shifted 12px horizontally!)
        f"[vhs_main]split=2[vm1][vm2]",
        f"[vm2]crop={W}:10:0:{H-10},scroll=h=0.014,noise=alls=18:allf=t[headbar]",
        f"[vm1][headbar]overlay=0:{H-10}[vhs_bar]",

        # Brief analog tracking-lock snow band during first 0.55s and at 44.3s tape stop
        f"color=c=black:s={W}x{H}:r={FPS}:d=45.0,noise=alls=55:allf=t,format=rgba,"
        "colorchannelmixer=aa=0.28[snow]",
        "[vhs_bar][snow]overlay=0:0:enable='lt(t,0.52)+gt(t,44.35)'[vhs_snow]",

        # Final NTSC 29.97fps telecine + yuv420p broadcast delivery
        "[vhs_snow]fps=30000/1001,format=yuv420p[vout]",
    ])

    cmd = [
        "ffmpeg", "-y", "-loglevel", "warning",
        "-i", str(raw_mp4),
        "-loop", "1", "-t", "45", "-i", str(ov_vcr),
        "-loop", "1", "-t", "45", "-i", str(ov_s1),
        "-loop", "1", "-t", "45", "-i", str(ov_s2),
        "-loop", "1", "-t", "45", "-i", str(ov_s3),
        "-loop", "1", "-t", "45", "-i", str(ov_s4),
        "-loop", "1", "-t", "45", "-i", str(ov_s5),
        "-loop", "1", "-t", "45", "-i", str(ov_scan),
        "-i", str(audio_path),
        "-filter_complex", fc,
        "-map", "[vout]",
        "-map", "8:a",
        "-c:v", "libx264", "-preset", "medium", "-crf", "20",
        "-c:a", "aac", "-b:a", "192k",
        "-movflags", "+faststart",
        "-t", "45.0",
        str(out_video),
    ]
    print("Mastering final 1985 VHS promo with ffmpeg...")
    subprocess.run(cmd, check=True)
    sz_mb = out_video.stat().st_size / (1024 * 1024)
    print(f"DONE! Saved {out_video} ({sz_mb:.2f} MB)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
