#!/bin/bash
# Builds Resources/Starter: the few sounds compiled into the plugin so it plays
# before the generator has made anything. Rebuild the plugin afterwards.
#
#   generator/make_starter_kit.sh                 make 12 one-shots, 6 beds and 8 calls with Stable Audio Open Small
#   generator/make_starter_kit.sh --from DIR      pack existing WAVs from DIR/{oneshots,beds,calls}
#   ONESHOTS=16 BEDS=6 CALLS=8 generator/make_starter_kit.sh
#
# File names carry what the plugin needs: the pool (prefix), and for tonal sounds the measured
# pitch ("-pitch-2840"), so the starter calls are tuned to your key like generated ones.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="$(dirname "$HERE")"
OUT="$REPO/Resources/Starter"
PY="$HOME/Library/Application Support/Overgrow/Generator/venv/bin/python"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

if [ "${1:-}" = "--from" ]; then
    SRC="$2"
else
    "$PY" "$HERE/overgrow_gen.py" --make "$WORK/made" --oneshots "${ONESHOTS:-12}" --beds "${BEDS:-6}" --calls "${CALLS:-8}"
    SRC="$WORK/made"
fi

rm -f "$OUT"/*.m4a
mkdir -p "$OUT"
# AAC in an .m4a: ~10x smaller than WAV; JUCE decodes it on macOS through Core Audio.
for pool in oneshots beds calls; do
    case "$pool" in beds) prefix=bed ;; calls) prefix=call ;; *) prefix=oneshot ;; esac
    i=0
    for f in "$SRC/$pool"/*.wav; do
        [ -e "$f" ] || continue
        i=$((i + 1))
        # The full name is in the .json next to a generated sound (file names are shortened);
        # otherwise strip the generator's <time>-<random>- prefix from the file name.
        meta="${f%.wav}.json"
        if [ -f "$meta" ]; then
            name="$(/usr/bin/python3 -c 'import json,re,sys; m=json.load(open(sys.argv[1])); n=re.sub(r"[^a-z0-9]+", "-", m["name"].lower()).strip("-"); p=float(m.get("pitchHz") or 0); print(n + ("-pitch-%d" % round(p) if p > 0 else ""))' "$meta")"
        else
            name="$(basename "$f" .wav | sed -E 's/^[0-9]+-[0-9a-f]{4}-//')"
        fi
        afconvert -f m4af -d aac -b 128000 "$f" "$OUT/$prefix-$(printf '%02d' $i)-$name.m4a"
    done
done
ls -la "$OUT"
du -sh "$OUT"
