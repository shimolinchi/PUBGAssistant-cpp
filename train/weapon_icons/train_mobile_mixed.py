"""Fine-tune MobileNetV3-Small on augmented game HUD templates and a frozen real split."""
import argparse
import copy
import csv
import hashlib
import json
import sys
import time
from pathlib import Path

import cv2
import numpy as np
import torch
from torch import nn
if not __package__:
    sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from train.weapon_icons.train_mobile import model_for
from train.weapon_icons.train_weapon_icons import dataset, feature, sample


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def real_samples(manifest, allowed_splits, labels, size):
    label_ids = {name: idx for idx, name in enumerate(labels)}
    with manifest.open(encoding="utf-8-sig", newline="") as stream:
        for row in csv.DictReader(stream):
            if row["split"] not in allowed_splits:
                continue
            raw = Path(row["path"]).read_bytes()
            image = cv2.imdecode(np.frombuffer(raw, np.uint8), cv2.IMREAD_COLOR) if raw else None
            if image is None or hashlib.sha256(image.tobytes()).hexdigest() != row["pixel_sha256"]:
                raise ValueError("Frozen sample changed: " + row["path"])
            if row["label"] not in label_ids:
                raise ValueError("Unknown label in manifest: " + row["label"])
            yield feature(cv2.cvtColor(image, cv2.COLOR_BGR2GRAY), size), label_ids[row["label"]]


def real_rows(manifest, allowed_splits, labels, size=(64, 20)):
    items = list(real_samples(manifest, allowed_splits, labels, size))
    if not items:
        raise ValueError(f"No samples found in {manifest} for splits {sorted(allowed_splits)}")
    features, targets = zip(*items)
    return torch.from_numpy(np.stack(features)), torch.tensor(targets)


def cached_training(path, manifest, labels, size, groups, count, seed):
    """Build a disk-backed feature matrix so larger runs fit alongside the game."""
    with manifest.open(encoding="utf-8-sig", newline="") as stream:
        real_count = sum(r["split"] in {"train", "train_aug"} for r in csv.DictReader(stream))
    synthetic_count = sum(count if masks else 4 * count for masks in groups)
    total = real_count + synthetic_count
    path.parent.mkdir(parents=True, exist_ok=True)
    features = np.lib.format.open_memmap(path, mode="w+", dtype=np.float16,
                                         shape=(total, 1, size[1], size[0]))
    targets = np.empty(total, np.int64)
    index = 0
    for values, label in real_samples(manifest, {"train", "train_aug"}, labels, size):
        features[index, 0] = values.reshape(size[1], size[0])
        targets[index] = label
        index += 1
    rng = np.random.default_rng(seed)
    for label, masks in enumerate(groups):
        for _ in range(count if masks else 4 * count):
            features[index, 0] = sample(rng, masks, size).reshape(size[1], size[0])
            targets[index] = label
            index += 1
    if index != total:
        raise ValueError("Training manifest changed while building the feature cache")
    features.flush()
    return torch.from_numpy(features), torch.from_numpy(targets), real_count, synthetic_count


def synthetic_groups(root, labels):
    groups = [[]]
    for label in labels[1:]:
        masks = []
        for path in sorted((root / label).glob("*.png")):
            raw = path.read_bytes()
            image = cv2.imdecode(np.frombuffer(raw, np.uint8), cv2.IMREAD_GRAYSCALE) if raw else None
            if image is None or image.max() == 0:
                raise ValueError(path)
            masks.append(cv2.resize(image.astype(np.float32) / image.max(), (160, 50)))
        if not masks:
            raise ValueError(label)
        groups.append(masks)
    return groups


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ["prior", "templates", "split", "output"]:
        parser.add_argument(name, type=Path)
    parser.add_argument("--epochs", type=int, default=20)
    parser.add_argument("--synthetic-per-class", type=int, default=260)
    parser.add_argument("--seed", type=int, default=12104)
    parser.add_argument("--learning-rate", type=float, default=.00065)
    parser.add_argument("--batch-size", type=int, default=160)
    parser.add_argument("--size", type=int, nargs=2, default=(64, 20), metavar=("WIDTH", "HEIGHT"))
    parser.add_argument("--threshold", type=float, default=.80)
    parser.add_argument("--patience", type=int, default=0)
    parser.add_argument("--bf16", action="store_true")
    parser.add_argument("--feature-cache", type=Path, help="Create a new disk-backed FP16 training matrix and transfer one batch at a time")
    args = parser.parse_args()
    if args.epochs < 1 or args.synthetic_per_class < 1 or args.batch_size < 2 or args.learning_rate <= 0:
        parser.error("Expected positive training sizes/rate and batch size >= 2")
    args.output.parent.mkdir(parents=True, exist_ok=True)
    if min(args.size) < 1 or not 0 < args.threshold <= 1 or args.patience < 0:
        parser.error("Invalid input size, threshold, or patience")
    size = tuple(args.size)
    seed = args.seed
    torch.manual_seed(seed)
    torch.set_num_threads(2)
    cv2.setNumThreads(1)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    extra = {"labels.txt": ""}
    with args.prior.open("rb") as prior_stream:
        prior = torch.jit.load(prior_stream, map_location="cpu", _extra_files=extra)
    labels_raw = extra["labels.txt"]
    labels = (labels_raw.decode("utf-8") if isinstance(labels_raw, (bytes, bytearray)) else str(labels_raw)).splitlines()
    if len(labels) < 2 or labels[0] != "unknown" or len(set(labels)) != len(labels):
        raise ValueError("Expected a full-vocabulary source checkpoint")
    groups = synthetic_groups(args.templates, labels)
    def on_device(x):
        return x.reshape(-1, 1, size[1], size[0]).to(device, dtype=torch.float32, memory_format=torch.channels_last)
    if args.feature_cache:
        if args.feature_cache.exists():
            parser.error("Choose a new feature cache path")
        x, y, real_count, synthetic_count = cached_training(
            args.feature_cache, args.split, labels, size, groups, args.synthetic_per_class, seed)
    else:
        rx, ry = real_rows(args.split, {"train", "train_aug"}, labels, size)
        sx, sy = dataset(np.random.default_rng(seed), groups, args.synthetic_per_class, size)
        real_count, synthetic_count = len(ry), len(sy)
        x, y = torch.cat([on_device(rx), on_device(sx)]), torch.cat([ry, sy]).to(device)
        del rx, sx
    with args.split.open(encoding="utf-8-sig", newline="") as stream:
        splits = {row["split"] for row in csv.DictReader(stream)}
    validations = []
    if "validation" in splits:
        vx, vy = real_rows(args.split, {"validation"}, labels, size)
        ax, ay = dataset(np.random.default_rng(12105), groups, 30, size)
        validations = [(on_device(vx), vy.to(device)), (on_device(ax), ay.to(device))]
    elif splits != {"train", "train_aug"} and splits != {"train"}:
        parser.error("Expected a validation split or a manifest containing training samples only")
    elif args.patience:
        parser.error("Early stopping needs validation data")
    val_counts = [len(truth) for _, truth in validations] or [0, 0]
    net = model_for(len(labels))
    net.load_state_dict(prior.state_dict())
    net.to(device, memory_format=torch.channels_last)
    opt = torch.optim.AdamW(net.parameters(), lr=args.learning_rate, weight_decay=.008)
    epochs = args.epochs
    schedule = torch.optim.lr_scheduler.CosineAnnealingLR(opt, epochs, eta_min=.000045)
    print(f"device={device} real_train={real_count} synthetic_train={synthetic_count} real_val={val_counts[0]} synthetic_val={val_counts[1]}", flush=True)
    best = float("-inf")
    best_epoch = 0
    best_weights = copy.deepcopy(net.state_dict()) if validations else None
    use_cache = bool(args.feature_cache)
    for epoch in range(1, epochs + 1):
        start = time.monotonic()
        loss_sum = torch.zeros((), device=device)
        seen_samples = 0
        net.train()
        for ids in torch.randperm(len(y), device=y.device).split(args.batch_size):
            if len(ids) < 2:
                continue
            opt.zero_grad(set_to_none=True)
            batch_x = on_device(x[ids]) if use_cache else x[ids]
            batch_y = y[ids].to(device) if use_cache else y[ids]
            with torch.autocast(device.type, dtype=torch.bfloat16, enabled=args.bf16):
                loss = nn.functional.cross_entropy(net(batch_x), batch_y, label_smoothing=.015)
            loss_sum += loss.detach() * len(ids)
            seen_samples += len(ids)
            loss.backward()
            opt.step()
        schedule.step()
        net.eval()
        mean_loss = float(loss_sum) / max(1, seen_samples)
        if not validations:
            print(f"epoch={epoch} loss={mean_loss:.5f} seconds={time.monotonic()-start:.2f}", flush=True)
            continue
        scores = []
        with torch.inference_mode():
            for inputs, truth in validations:
                logits = torch.cat([net(batch) for batch in inputs.split(160)])
                conf, pred = logits.softmax(1).max(1)
                pred[conf < args.threshold] = 0
                right = (pred == truth).float().mean().item()
                wrong = ((pred != truth) & (pred != 0)).float().mean().item()
                scores.append(right - wrong)
        score = sum(scores) / len(scores)
        if score > best + 1e-7:
            best, best_epoch = score, epoch
            best_weights = copy.deepcopy(net.state_dict())
            candidate = args.output.with_suffix(".best.tmp")
            torch.save(dict(epoch=epoch, weights=best_weights, validation=scores), candidate)
            candidate.replace(args.output.with_suffix(".best.pth"))
        print(f"epoch={epoch} validation(real,synthetic)={scores} selected={best_epoch}", flush=True)
        print(f"loss={mean_loss:.5f} seconds={time.monotonic()-start:.2f}", flush=True)
        if args.patience and epoch - best_epoch >= args.patience:
            break
    if validations:
        net.load_state_dict(best_weights)
    else:
        best_epoch = epoch
    net = net.cpu().to(memory_format=torch.contiguous_format).eval()
    exported = torch.jit.trace(net, torch.zeros(1,1,size[1],size[0]))
    tmp_pt = args.output.with_name(f"{args.output.name}.tmp")
    with tmp_pt.open("wb") as out_stream:
        exported.save(out_stream, _extra_files={"labels.txt": "\n".join(labels), "input_size.json": json.dumps(size)})
    tmp_pt.replace(args.output)
    meta_path = args.output.with_suffix(".json")
    tmp_meta = meta_path.with_name(f"{meta_path.name}.tmp")
    tmp_meta.write_text(json.dumps(dict(seed=seed, selected_epoch=best_epoch, epochs=epoch, max_epochs=epochs, patience=args.patience, size=size, bf16=args.bf16, learning_rate=args.learning_rate, batch_size=args.batch_size,
        synthetic_per_class=args.synthetic_per_class,
        real_train=real_count, synthetic_train=synthetic_count, real_validation=val_counts[0], synthetic_validation=val_counts[1],
        selection="validation" if validations else "final_epoch",
        labels=labels, threshold=args.threshold, prior_sha256=_sha256_file(args.prior),
        split_sha256=_sha256_file(args.split),
        sha256=_sha256_file(args.output)), indent=2), encoding="utf-8")
    tmp_meta.replace(meta_path)


if __name__ == "__main__":
    main()
