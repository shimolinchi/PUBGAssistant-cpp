"""Generate ten seeded lighting/degradation variants per original, retaining its split."""
import argparse
import csv
import hashlib
from datetime import datetime
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import cv2
import numpy as np

DATA_ROOT = Path(__file__).resolve().parents[2] / "datasets" / "weapon-icons"


def capture_rows(source):
    rows = []
    seen = {}
    for session in sorted(source.glob("*/*")):
        for path in sorted(session.glob("*.png")):
            raw = path.read_bytes()
            image = cv2.imdecode(np.frombuffer(raw, np.uint8), cv2.IMREAD_COLOR) if raw else None
            if image is None:
                raise ValueError(f"Unreadable capture: {path}")
            digest = hashlib.sha256(image.tobytes()).hexdigest()
            label = session.parent.name
            if label.casefold() == "empty":
                label = "unknown"
            if digest in seen:
                if seen[digest] != label:
                    raise ValueError(f"Identical pixels assigned different labels: {path}")
                continue
            seen[digest] = label
            rows.append(dict(path=str(path.resolve()), label=label, session=session.name,
                             split="train", pixel_sha256=digest))
    if not rows:
        raise ValueError(f"No captured PNGs in {source}/<label>/<session>")
    return rows


def generate(row, output):
    original = Path(row["path"])
    raw = original.read_bytes()
    image = cv2.imdecode(np.frombuffer(raw, np.uint8), cv2.IMREAD_COLOR) if raw else None
    key = row["pixel_sha256"]
    if image is None or hashlib.sha256(image.tobytes()).hexdigest() != key:
        raise ValueError(original)
    h, w = image.shape[:2]
    x = np.linspace(-1, 1, w, dtype=np.float32)
    y = np.linspace(-1, 1, h, dtype=np.float32)[:, None]
    levels = np.arange(256, dtype=np.float32)[:, None] / 255
    folder = output / "augmented" / row["label"] / row["session"]
    folder.mkdir(parents=True, exist_ok=True)
    result = [row]
    seen = {key}
    for index in range(10):
        seed = int(hashlib.sha256(f"strong10-v2/{key}/{index}".encode()).hexdigest()[:16], 16)
        rng = np.random.default_rng(seed)
        # Alternate light and dark; retain mild examples alongside the strongest.
        strength = .5 + .5 * ((index // 2) / 4)
        sign = 1 if index % 2 else -1
        ev = sign * rng.uniform(.55, 1.35) * strength
        gamma = 2 ** (-ev * .70)
        warmth = rng.uniform(-.50, .50) * strength
        tint = rng.uniform(-.22, .22) * strength
        gains = np.exp(np.array([-warmth, tint, warmth], np.float32))
        lut = np.uint8(np.clip(255 * levels ** gamma * gains, 0, 255)).reshape(256, 1, 3)
        altered = cv2.LUT(image, lut)
        hsv = cv2.cvtColor(altered.astype(np.float32) / 255, cv2.COLOR_BGR2HSV)
        hsv[:, :, 0] = (hsv[:, :, 0] + rng.uniform(-40, 40) * strength) % 360
        saturation = rng.uniform(1 - .85 * strength, 1 + 1.1 * strength)
        hsv[:, :, 1] = np.clip(hsv[:, :, 1] * saturation, 0, 1)
        altered = cv2.cvtColor(hsv, cv2.COLOR_HSV2BGR) * 255
        contrast = rng.uniform(1 - .45 * strength, 1 + .65 * strength)
        pivot = cv2.cvtColor(altered, cv2.COLOR_BGR2GRAY).mean()
        altered = pivot + (altered - pivot) * contrast
        angle = rng.uniform(-np.pi, np.pi)
        shading = 1 + rng.uniform(.08, .38) * strength * (np.cos(angle) * x + np.sin(angle) * y)
        altered *= shading[:, :, None]
        haze = rng.uniform(.03, .25) * strength
        altered = altered * (1 - haze) + haze * rng.uniform(25, 220)
        if index in (3, 6, 9):
            ratio = rng.uniform(.56, .84)
            reduced = cv2.resize(altered, (max(1,round(w*ratio)),max(1,round(h*ratio))), interpolation=cv2.INTER_AREA)
            altered = cv2.resize(reduced, (w,h), interpolation=cv2.INTER_LINEAR)
        noise = rng.uniform(8, 28) * strength
        altered += noise * rng.standard_normal(altered.shape, dtype=np.float32)
        # Luminance grain at classifier resolution also survives area downsampling.
        grain = rng.standard_normal((min(h, 20), min(w, 64)), dtype=np.float32)
        grain = cv2.resize(grain, (w, h), interpolation=cv2.INTER_LINEAR)
        altered += (rng.uniform(4, 16) * strength * grain)[:, :, None]
        variant = np.uint8(np.clip(np.rint(altered), 0, 255))
        digest = hashlib.sha256(variant.tobytes()).hexdigest()
        if digest in seen: raise ValueError(f"Duplicate variant of {original}")
        seen.add(digest)
        dest = folder / f"{original.stem}_a{index+1:02}.png"
        ok, data = cv2.imencode(".png", variant, [cv2.IMWRITE_PNG_COMPRESSION, 1])
        if not ok: raise ValueError(dest)
        tmp_dest = dest.with_name(f"{dest.name}.tmp")
        tmp_dest.write_bytes(data.tobytes())
        tmp_dest.replace(dest)
        result.append(dict(path=str(dest.resolve()), label=row["label"], session=row["session"],
                           split=row["split"]+"_aug", pixel_sha256=digest))
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("split", type=Path, nargs="?", help="Existing frozen manifest (default: read project captures)")
    parser.add_argument("output", type=Path, nargs="?", help="Default: a dated folder under datasets/weapon-icons/generated")
    args = parser.parse_args()
    cv2.setNumThreads(1)
    if args.split:
        with args.split.open(encoding="utf-8-sig", newline="") as stream:
            rows = [r for r in csv.DictReader(stream) if not r["split"].endswith("_aug")]
        if not rows:
            parser.error(f"No non-augmented original rows found in {args.split}")
    else:
        rows = capture_rows(DATA_ROOT / "raw")
    if args.output is None:
        args.output = DATA_ROOT / "generated" / datetime.now().strftime("strong10-%Y%m%d-%H%M%S-%f")
    print(f"Dataset output: {args.output.resolve()}", flush=True)
    args.output.mkdir(parents=True, exist_ok=True)
    path = args.output / "split-strong10.csv"
    if path.exists():
        parser.error(f"Dataset already exists at {path}; choose a new output directory")
    tmp = path.with_suffix(".partial")
    all_aug = set()
    originals = {r["pixel_sha256"] for r in rows}
    with tmp.open("w", encoding="utf-8-sig", newline="") as stream, ThreadPoolExecutor(max_workers=5) as pool:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        for n, group in enumerate(pool.map(lambda r: generate(r, args.output), rows), 1):
            for aug in group[1:]:
                h = aug["pixel_sha256"]
                if h in originals or h in all_aug: raise ValueError("Duplicate across manifest")
                all_aug.add(h)
            writer.writerows(group)
            if n % 200 == 0: print(f"{n}/{len(rows)} originals",flush=True)
    tmp.replace(path)
    print(f"{len(rows)} originals; {len(all_aug)} distinct PNG variants", flush=True)


if __name__ == "__main__":
    main()
