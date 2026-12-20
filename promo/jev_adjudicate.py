#!/usr/bin/env python3
"""TypeSafe.ai Jev Model & Scene Adjudicator for the JES 1985 VHS Commercial.

Evaluates Blender 3D hardware renders and 1985 commercial studio shots for:
  - Hardware & model fidelity (stepped 1985 JES console, visible twin DIP-40 65C02+Z80 window,
    front Amber/Cyan/Blue LEDs, NES 72-pin & SMS 50-pin USB-C cartridge docks with seated carts)
  - 1985 commercial aesthetic (NES-001 / Sega Master System Mk1 product photography, glowing CRT TV,
    rich warm tungsten + subtle 80s neon rim lighting, zero floating/clipping geometry)

Usage (requires the `typesafe` client package and TYPESAFE_API_KEY in the environment
or in a git-ignored `.env.local` at the repository root):
  python3 promo/jev_adjudicate.py \
      promo/previews/hero_shot.png \
      --asset-name "JES 1985 Hero Commercial Scene" \
      --brief "..." \
      --out promo/jev_reports/hero_shot.json
"""
from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path
from typing import Any

from PIL import Image as PILImage
from typesafe_sdk import Choice, Image, Noul, Score, TypeSafeClient

MAX_JEV_IMAGE_DIM = 1280
DEFAULT_MODEL = os.environ.get("TYPESAFE_DEFAULT_MODEL", "jev-latest")

JES_1985_ART_DIRECTION = (
    "Target production: 1985-era television commercial & VHS promo for the Joki Entertainment System (JES), "
    "an authentic open-hardware 8-bit dual-CPU console (real W65C02S + Z84C00 Z80 DIP-40 chips, 9-bit 512-color video, "
    "modular NES 72-pin and Sega Master System 50-pin USB-C Cartridge Reader Docks). "
    "Required look and feel: iconic mid-1980s Nintendo NES-001 / Sega Master System / Sony Trinitron studio "
    "commercial cinematography — rich tactile injection-molded warm retro-gray & charcoal ABS plastics, glossy crimson "
    "pinstripe trim, glowing amber/cyan/blue/green/red front-fascia optical LED lenses, crystal-clear acrylic window "
    "revealing twin 40-pin DIP silicon chips on a dark green & gold PCB, realistic NES gray & SMS black-grid game "
    "cartridges seated snugly in vertical desktop docks, a curved woodgrain 1985 CRT television displaying crisp retro "
    "pixel-art gameplay, and dramatic 1985 commercial lighting (warm tungsten key light, cool magenta/cyan neon rim "
    "highlights, clean glossy reflections on a dark wood/slate studio table). "
    "CRITICAL MODEL & SCENE CORRECTNESS REQUIREMENTS: "
    "1) Every hardware piece must sit solidly grounded on the tabletop with zero floating, sinking, or mesh interpenetration. "
    "2) Console, docks, cartridges, controller, and CRT TV must have realistic, cohesive relative scale and crisp bevels/materials. "
    "3) Lighting must make the console silhouette, crimson stripes, glowing front LEDs, DIP-40 window, and CRT screen pop "
    "unmistakably — never pitch-black/underexposed, washed-out/overexposed, or sterile flat untextured Blender default gray."
)


def load_typesafe_key() -> None:
    if os.environ.get("TYPESAFE_API_KEY"):
        return
    candidates = [
        Path(__file__).resolve().parent.parent / ".env.local",
    ]
    for env_file in candidates:
        if not env_file.exists():
            continue
        for raw in env_file.read_text(encoding="utf-8").splitlines():
            line = raw.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            k = k.strip()
            v = v.strip().strip('"').strip("'")
            if k in ("TYPESAFE_API_KEY", "TYPESAFE_DEFAULT_MODEL", "TYPESAFE_BASE_URL") and v:
                os.environ.setdefault(k, v)
        if os.environ.get("TYPESAFE_API_KEY"):
            return


def build_questions(asset_name: str, brief: str) -> dict[str, Any]:
    return {
        "grounded_and_defect_free": Noul(
            instructions=(
                f"Inspect this Blender 3D render of '{asset_name}' against the brief: {brief}. "
                "Are all hardware models (console, cartridge docks, cartridges, CRT TV, gamepad, cables) "
                "structurally clean, properly assembled, and solidly grounded on the table without floating parts, "
                "bad clipping/interpenetration, inside-out meshes, or broken geometry?"
            ),
            criteria={
                "true": "All models are solidly grounded, cleanly assembled, well-proportioned, and free of mesh or clipping defects.",
                "false": "Visible floating objects, awkward interpenetration/clipping, broken geometry, missing key elements, or misaligned parts.",
            },
        ),
        "hardware_craft_and_materials": Score(
            instructions=(
                "Rate the physical hardware realism and material craft: injection-molded 1985 ABS plastics "
                "(warm gray, charcoal, matte black, glossy crimson stripe), glowing front LEDs, visible twin DIP-40 "
                "silicon chips through the top window, cartridges, and woodgrain/glass CRT TV."
            ),
            criteria=[
                "1 - Flat untextured primitives, broken shaders, or unrecognizable hardware",
                "2 - Basic plastic blocks with flat lighting or rough/unconvincing surfaces",
                "3 - Recognizable retro console & accessories with decent materials",
                "4 - Tactile, convincing 1985 consumer electronics with realistic plastics, glowing LEDs, and crisp details",
                "5 - Studio commercial product-photography realism; looks like genuine physical 1985 hardware on set",
            ],
        ),
        "aesthetic_1985_commercial": Score(
            instructions=(
                "Rate how authentically this frame captures a 1985-era video game console TV commercial / VHS promo "
                "(dramatic key + 80s neon rim lighting, composition, CRT phosphor glow, nostalgic retro-futuristic mood)."
            ),
            criteria=[
                "1 - Looks like a sterile default 3D viewport or dark unreadable scene",
                "2 - Weak staging, dull flat lighting, or uninspired framing",
                "3 - Pleasant retro setup with serviceable lighting and framing",
                "4 - Strong 1985 commercial staging, rich warm/neon lighting, compelling hero framing and CRT glow",
                "5 - Iconic 1985 Nintendo/Sega broadcast commercial cinematography; immediately evocative and exciting",
            ],
        ),
        "composition_and_readability": Score(
            instructions=(
                "Rate camera composition, framing, and focal clarity: are the hero JES console, front LEDs, "
                "twin CPU window / docks, and CRT screen clearly framed without awkward cropping or visual clutter?"
            ),
            criteria=[
                "1 - Awkwardly cropped, off-center, obstructed, or unreadable",
                "2 - Cramped framing or competing clutter hiding key hardware details",
                "3 - Clear readable shot with minor framing/balance room to improve",
                "4 - Strong rule-of-thirds commercial framing; hero hardware and CRT read effortlessly",
                "5 - Magazine/broadcast-grade composition with effortless eye flow and balanced negative space for 1985 titles",
            ],
        ),
        "gate_verdict": Choice(
            instructions="As Commercial Director & 3D Art Director for the JES 1985 VHS Promo, assign the gate verdict.",
            criteria={
                "SHIP": "Ready for final animation rendering — authentic 1985 commercial quality, grounded models, strong lighting.",
                "REFINE": "Solid foundation, but needs targeted lighting, framing, material, or prop adjustments before final render.",
                "REBUILD": "Major geometry/scale defects, broken framing, or flat unconvincing 3D viewport look.",
            },
        ),
        "top_refinement": Choice(
            instructions="Identify the single highest-impact refinement needed (or confirm ship-ready).",
            criteria={
                "already_ship_ready": "No major flaw — ready for final animation rendering as shown",
                "improve_lighting_and_atmosphere": "Needs richer 1985 commercial lighting, rim highlights, exposure, or CRT glow",
                "improve_camera_framing": "Camera angle, distance, focal length, or subject staging needs adjustment",
                "improve_materials_and_leds": "Plastics, woodgrain, metallic pins, CRT glass, or front LEDs need better shaders/emissive pop",
                "fix_model_placement_or_scale": "Some object is floating, clipping, misaligned, or awkwardly scaled relative to neighbors",
                "add_1985_props_or_backdrop": "Scene feels too empty/sterile and needs stronger 1985 set dressing/backdrop depth",
            },
        ),
        "has_visual_glitches": Noul(
            instructions="Are there obvious visual errors such as floating meshes, severe clipping, blown-out white highlights, pitch-black silhouettes, or z-fighting?"
        ),
    }


def evaluate(image_path: Path, asset_name: str, brief: str, model: str, art_direction: str | None = None) -> dict[str, Any]:
    if not image_path.exists():
        raise FileNotFoundError(f"Missing render: {image_path}")
    with PILImage.open(image_path) as pil_im:
        rgb = pil_im.convert("RGB")
        if max(rgb.size) > MAX_JEV_IMAGE_DIM:
            rgb.thumbnail((MAX_JEV_IMAGE_DIM, MAX_JEV_IMAGE_DIM), PILImage.Resampling.LANCZOS)
            img = Image.from_pil(rgb, format="png")
        else:
            img = Image(image_path)

    api_key = os.environ.get("TYPESAFE_API_KEY")
    if not api_key:
        raise RuntimeError("TYPESAFE_API_KEY not found in environment or .env.local")

    state = {
        "art_direction": art_direction or JES_1985_ART_DIRECTION,
        "asset_name": asset_name,
        "asset_brief": brief,
        "render": img,
    }
    questions = build_questions(asset_name, brief)

    with TypeSafeClient(api_key=api_key, timeout=60.0) as client:
        resp = client.system_one(
            state=state,
            questions=questions,
            model=model,
            extra_headers={"TypeSafe-Danger-Zone-Images": "true"},
        )

    def norm(ans: Any) -> float:
        keys = sorted(ans.legend.keys()) if getattr(ans, "legend", None) else [0, 4]
        lo, hi = keys[0], keys[-1]
        return 1.0 if hi <= lo else (float(ans.score) - lo) / (hi - lo)

    verdict = resp.answers["gate_verdict"].choice
    top_ref = resp.answers["top_refinement"].choice
    grounded = resp.answers["grounded_and_defect_free"].noul
    craft = resp.answers["hardware_craft_and_materials"]
    retro = resp.answers["aesthetic_1985_commercial"]
    comp = resp.answers["composition_and_readability"]
    glitches = resp.answers["has_visual_glitches"].noul

    passed = (
        verdict == "SHIP"
        and grounded >= 0.78
        and norm(craft) >= 0.72
        and norm(retro) >= 0.72
        and norm(comp) >= 0.72
        and glitches < 0.45
    )

    return {
        "model": resp.model,
        "image": str(image_path),
        "asset_name": asset_name,
        "passed_gate": passed,
        "summary": {
            "gate_verdict": verdict,
            "grounded_prob": round(grounded, 4),
            "hardware_craft_score": round(craft.score, 3),
            "hardware_craft_norm": round(norm(craft), 3),
            "aesthetic_1985_score": round(retro.score, 3),
            "aesthetic_1985_norm": round(norm(retro), 3),
            "composition_score": round(comp.score, 3),
            "composition_norm": round(norm(comp), 3),
            "has_visual_glitches_prob": round(glitches, 4),
            "top_refinement": top_ref,
        },
        "answers": {q: a.model_dump() for q, a in resp.answers.items()},
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("image", type=Path)
    ap.add_argument("--asset-name", required=True)
    ap.add_argument("--brief", required=True)
    ap.add_argument("--art-direction", default=None)
    ap.add_argument("--model", default=DEFAULT_MODEL)
    ap.add_argument("--out", type=Path, default=None)
    args = ap.parse_args()

    load_typesafe_key()
    report = evaluate(args.image, args.asset_name, args.brief, args.model, art_direction=args.art_direction)
    txt = json.dumps(report, indent=2)
    print(txt)
    if args.out:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(txt + "\n", encoding="utf-8")
    return 0 if report["passed_gate"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
