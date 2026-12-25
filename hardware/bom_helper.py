#!/usr/bin/env python3
"""One parts-list line per part number, so the assembly house can quote and buy without adding lines up."""

import re
from collections import defaultdict


# Same pins, pads and ratings, checked against the makers' data sheets on 2026-12-24 and 25. The buyer may take these without asking.
ALTERNATES = {
    "SC1510-A4": "SC1510(13)-A4 (the same chip)",
    "AP63200WU-7": "AP63201WU-7. NEVER AP63203 or AP63205: in this circuit they put 5 V on the 3.3 V rail",
    "GRM21BR61C226ME44L": "Samsung CL21A226MOQNNNE or CL21A226MOYNNNE",
    "SN74LVC1G125DBVR": "Nexperia 74LVC1G125GV,125",
    "W25Q128JVSIQ": "W25Q64JVSSIQ. Never a type that ends in SNIQ: its body is too narrow for these pads",
    "WSL1206R2000FEA": "WSL1206R2000FEA18 or Vishay RCWE1206R200FKEA (both 0.2 ohm, 1%, 0.5 W). Never a 0 ohm link",
    "YC164-JR-0768RL": "Bourns CAY16-680J4LF. Never CAY16-681J4LF: that is 680 ohm",
    "YC164-JR-074K7L": "Bourns CAY16-472J4LF",
    "SN74CB3T3245PWR": "SN74CB3T3245PWRG4 (the same chip). NEVER CBT, CBTLV or CB3Q types: they do not limit 5 V to 3.3 V",
    "SN74AHCT1G125DBVR": "Any AHCT1G125 in SOT-23-5 with this pin order. Never AHC, HC or LVC: their inputs do not accept 3.3 V levels at 5 V",
}


# Parts nobody may replace, and why
NOTES = {
    "GRM31CR61A476KE15L": " - No +/-20% substitutes: it has to keep at least 16 uF at 5 V",
    "SN74LV8T574PWR": " - No substitutes without asking: AHCT, VHCT and HCT types need 4.5 V, and these chips can get 4.36 V",
}


def alternates(mpn: str) -> str:
    if mpn in NOTES:
        return NOTES[mpn]
    return f" - Approved alternate: {ALTERNATES[mpn]}" if mpn in ALTERNATES else ""


def _natural(ref: str):
    return [int(s) if s.isdigit() else s for s in re.split(r"(\d+)", ref)]


def _shared_words(descriptions) -> str:
    """The words every description starts with: 'RES 10K 1% 0603 ESP EN PU' and '... SD CS' give 'RES 10K 1% 0603'."""
    out = []
    for words in zip(*(d.split() for d in descriptions)):
        if len(set(words)) != 1:
            break
        out.append(words[0])
    return " ".join(out).rstrip(" (,")


def one_line_per_part(bom_meta: dict) -> list:
    """Rows of (dnp, references, maker, part number, description, footprint). Fitted parts first, mounting holes left out."""
    groups = defaultdict(list)
    for ref, m in bom_meta.items():
        if not ref.startswith("H"):
            groups[(m["dnp"], m["mfg"], m["mpn"], m["footprint"])].append(ref)
    rows = []
    for (dnp, mfg, mpn, footprint), refs in groups.items():
        refs.sort(key=_natural)
        rows.append((dnp, refs, mfg, mpn, _shared_words([bom_meta[r]["desc"] for r in refs]), footprint))
    return sorted(rows, key=lambda r: (r[0], _natural(r[1][0])))
