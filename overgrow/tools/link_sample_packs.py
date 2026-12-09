#!/usr/bin/env python3
"""
Curate the sample packs sitting next to the source tree into Overgrow's pools,
using relative symlinks (nothing is copied, moved or modified):

    Sounds/oneshots/packs/<name>  ->  short organic hits (bubbles, glass, ice, soft clicks)
    Sounds/beds/packs/<name>      ->  calm nature ambiences (sea, wind, brook, birds, dripping)

Re-run any time; it rebuilds Sounds/*/packs from the table below and skips
sources that are missing. Edit PICKS to change the selection.

Usage: python3 tools/link_sample_packs.py
"""

import glob
import os
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOUNDS = ROOT / "Sounds"

BOT = "[BOTANICA]Alexander Panos "
AFTER = "[BOTANICA]Alexander Panos Afterimage"
FF2 = "[FOLEY] Field and Foley SFX Volume 2"
FF3 = "[FOLEY] Field and Foley Essential SFX Vol. 3"

# (pool, link name, source folder, optional list of filename globs)
# Without globs the whole folder is linked; with globs only matching files are.
PICKS = [
    # --- One-shots: soft, organic, botanica-coloured ----------------------------------------
    # Kept to one coherent sound world (bubbles, glass, water, ice, soft clicks). Squeaky or
    # comedic foley (styrofoam, paper cup, soda fizz, bottle slides...) made v1 sound random.
    ("oneshots", "botanica-perc", f"{BOT}/one_shots/perc_one_shots", None),
    ("oneshots", "botanica-textures", f"{AFTER}/one_shots/texture_one_shots/textures",
        ["*chandelier*", "*cloudghast*", "*phase_plop*", "*some_lake_gloop*", "*spectral_ice*",
         "*thirsty_cactus*", "*tri_eco_cymbal*", "*melodica_overblow*"]),
    ("oneshots", "foley-glass-mallet", f"{FF3}/perc", ["*glass_mallet*.wav"]),
    ("oneshots", "foley-ice-cubes", f"{FF2}/one_shots/generalfoley/icecubes", None),

    # --- Beds: calm, continuous nature ambiences ----------------------------------------------
    # No harbours, farms, thunder or fire: those read as "a place", not as an atmosphere.
    ("beds", "foley-beach", f"{FF3}/ambience/beach", None),
    ("beds", "foley-sea", f"{FF3}/ambience/sea", None),
    ("beds", "foley-nature", f"{FF3}/ambience/misc",
        ["*babbling_brook*", "*mellow_sea*", "*night_frogs*", "*woods_woodpecker*"]),
    ("beds", "foley-countryside", f"{FF3}/ambience/country", ["*ambience_countryside.wav"]),
    ("beds", "foley-wind", f"{FF2}/one_shots/ambiences/wind", None),
    ("beds", "foley-birds", f"{FF2}/one_shots/ambiences/miscnature", None),
    ("beds", "foley-water-dripping", f"{FF2}/one_shots/generalfoley/waterdripping", None),
    ("beds", "botanica-nature", f"{BOT}/one_shots/texture_one_shots/systems_and_improvisations",
        ["*whistling_bird_calls*", "*swimming*"]),
    ("beds", "botanica-afterimage-nature", f"{AFTER}/one_shots/tonal_one_shots/atmospheres",
        ["*frozen_tapwater_noise*"]),
    ("beds", "botanica-nightforest", f"{AFTER}/one_shots/texture_one_shots/textural_phrases",
        ["*nightforest_mouth_birds*"]),
]


def count_wavs(path: Path) -> int:
    return sum(1 for p in path.rglob("*") if p.suffix.lower() == ".wav" and not p.name.startswith("."))


def main() -> None:
    totals = {"oneshots": 0, "beds": 0}

    for pool in totals:
        packs = SOUNDS / pool / "packs"
        if packs.is_symlink() or packs.is_file():
            packs.unlink()
        elif packs.exists():
            shutil.rmtree(packs)  # only ever contains links made by this script
        packs.mkdir(parents=True)

    for pool, name, source, patterns in PICKS:
        src = ROOT / source
        packs = SOUNDS / pool / "packs"
        if not src.is_dir():
            print(f"  skip  {pool}/{name}: {source} not found")
            continue

        if patterns is None:
            link = packs / name
            link.symlink_to(os.path.relpath(src, packs), target_is_directory=True)
            n = count_wavs(src)
        else:
            folder = packs / name
            folder.mkdir()
            n = 0
            for pattern in patterns:
                # Escape the folder: pack names contain [brackets], which glob treats as patterns.
                for match in sorted(glob.glob(os.path.join(glob.escape(str(src)), pattern))):
                    path = Path(match)
                    if path.suffix.lower() != ".wav":
                        continue
                    link = folder / path.name
                    if not link.exists():
                        link.symlink_to(os.path.relpath(path, folder))
                        n += 1

        totals[pool] += n
        print(f"  link  {pool}/{name}: {n} files")

    print(f"\nLinked {totals['oneshots']} one-shots and {totals['beds']} beds into {SOUNDS}")


if __name__ == "__main__":
    main()
