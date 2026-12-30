"""Train the optional CPU HUD icon classifier. Uses only installed icon PNGs."""
import argparse
import gzip
from pathlib import Path

import cv2
import numpy as np
import torch
from torch import nn

WIDTH, HEIGHT = 64, 20
REJECT = 0.80


def feature(image, size=(WIDTH, HEIGHT)):
    small = cv2.resize(image, size, interpolation=cv2.INTER_AREA).astype(np.float32)
    detail = small - cv2.GaussianBlur(small, (9, 9), 0)
    return np.clip(detail / max(8.0, float(detail.std())), -4, 4).ravel()


def background(rng):
    h, w = 50, 160
    coarse = rng.integers(0, 185, (rng.integers(2, 12), rng.integers(3, 20)), np.uint8)
    base = cv2.resize(coarse, (w, h), interpolation=cv2.INTER_LINEAR).astype(np.float32)
    for _ in range(rng.integers(0, 8)):
        points = rng.integers((0, 0), (w, h), size=(2, 2))
        cv2.line(base, tuple(points[0]), tuple(points[1]), float(rng.integers(0, 200)), int(rng.integers(1, 4)))
    # Bright grass, skyline/structure edges and HUD bars also occur with no icon.
    if rng.random() < .52:
        level = rng.uniform(50, 230)
        base = level + (base - 92) * rng.uniform(.15, .70)
        for _ in range(rng.integers(16, 65)):
            x, y = rng.integers([-8, 0], [w, h + 25])
            tilt = int(rng.integers(-12, 13))
            cv2.line(base, (x, y), (x + tilt, y - int(rng.integers(4, 38))),
                     float(np.clip(level + rng.uniform(-88, 80), 0, 255)), 1, cv2.LINE_AA)
    if rng.random() < .35:
        y = int(rng.integers(h - 7, h))
        base[y:] *= rng.uniform(.1, .8)
    return base + rng.normal(0, rng.uniform(0, 12), (h, w)).astype(np.float32)


def sample(rng, icons, size=(WIDTH, HEIGHT)):
    bg = background(rng)
    if icons:
        if rng.random() < .18:
            bg.fill(rng.uniform(0, 75))
        mask = icons[rng.integers(len(icons))]
        scale = rng.uniform(.86, 1.09)
        matrix = cv2.getRotationMatrix2D((80, 25), 0, scale)
        matrix[:, 2] += rng.uniform([-6, -3], [6, 3])
        if rng.random() < .45:
            # A wide crop can contain only a small, off-centre weapon silhouette.
            matrix[0, 0] *= rng.uniform(.52, 1.10)
            matrix[1, 1] *= rng.uniform(.70, 1.16)
            matrix[:, 2] = ((1 - matrix[0, 0]) * 80 + rng.uniform(-8, 8),
                            (1 - matrix[1, 1]) * 25 + rng.uniform(-5, 5))
        alpha = cv2.warpAffine(mask, matrix, (160, 50)) * rng.uniform(.55, 1)
        ink = rng.uniform(210, 255) if rng.random() < .8 else rng.uniform(145, 230)
        bg = bg * (1 - alpha) + alpha * ink
    img = np.clip(bg, 0, 255).astype(np.uint8)
    ratio = rng.choice([.5, .67, 1., 1.25])
    return feature(cv2.resize(img, None, fx=ratio, fy=ratio, interpolation=cv2.INTER_AREA), size)


def dataset(rng, groups, count, size=(WIDTH, HEIGHT)):
    xs, ys = [], []
    for i, icons in enumerate(groups):
        n = count if icons else count * 4
        xs.extend(sample(rng, icons, size) for _ in range(n))
        ys.extend([i] * n)
    return torch.from_numpy(np.stack(xs)), torch.tensor(ys)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("templates", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    cv2.setNumThreads(1)
    torch.set_num_threads(3)
    torch.manual_seed(29)
    labels, groups = ["unknown"], [[]]
    for directory in sorted(args.templates.iterdir()):
        if not directory.is_dir():
            continue
        group = []
        for file in sorted(directory.glob("*.png")):
            raw = file.read_bytes()
            gray = cv2.imdecode(np.frombuffer(raw, np.uint8), cv2.IMREAD_GRAYSCALE) if raw else None
            if gray is None or gray.max() == 0:
                raise ValueError(file)
            group.append(cv2.resize(gray.astype(np.float32) / gray.max(), (160, 50)))
        if group:
            labels.append(directory.name)
            groups.append(group)
    if len(labels) < 2:
        raise ValueError("No weapon classes found")
    train_x, train_y = dataset(np.random.default_rng(29), groups, 700)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    train_x, train_y = train_x.to(device), train_y.to(device)
    model = nn.Sequential(nn.Unflatten(1, (1, HEIGHT, WIDTH)), nn.Conv2d(1, 24, 5, padding=2),
                          nn.ReLU(), nn.MaxPool2d(4), nn.Flatten(),
                          nn.Linear(24 * (HEIGHT // 4) * (WIDTH // 4), 192),
                          nn.ReLU(), nn.Linear(192, len(labels))).to(device)
    optimizer = torch.optim.AdamW(model.parameters(), lr=.001)
    for _ in range(50):
        for ids in torch.randperm(len(train_y)).to(device).split(192):
            optimizer.zero_grad()
            loss = nn.functional.cross_entropy(model(train_x[ids]), train_y[ids])
            loss.backward()
            optimizer.step()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    fs = cv2.FileStorage(".xml", cv2.FILE_STORAGE_WRITE | cv2.FILE_STORAGE_MEMORY)
    try:
        fs.write("version", 2)
        fs.write("filters", model[1].weight.detach().cpu().numpy().reshape(24, 25))
        fs.write("offsets", model[1].bias.detach().cpu().numpy().reshape(1, 24))
        fs.write("labels", " ".join(labels))
        for i, layer in enumerate((model[5], model[7])):
            fs.write(f"weight{i}", layer.weight.detach().cpu().numpy())
            fs.write(f"bias{i}", layer.bias.detach().cpu().numpy().reshape(1, -1))
        xml_bytes = fs.releaseAndGetString().encode("utf-8")
    finally:
        if fs.isOpened():
            fs.release()
    payload = gzip.compress(xml_bytes) if args.output.name.lower().endswith(".gz") else xml_bytes
    tmp_out = args.output.with_name(f"{args.output.name}.tmp")
    tmp_out.write_bytes(payload)
    tmp_out.replace(args.output)
    test_x, test_y = dataset(np.random.default_rng(757), groups, 70)
    with torch.no_grad():
        confidence, pred = model(test_x.to(device)).cpu().softmax(1).max(1)
        pred[confidence < REJECT] = 0
    pos = test_y != 0
    for name, flag in [("correct", pred == test_y), ("wrong weapon", (pred != test_y) & (pred != 0)),
                       ("rejected", pred == 0)]:
        print(f"Synthetic positives {name}: {int((pos & flag).sum())}/{int(pos.sum())}")
    print(f"Synthetic empty rejected: {int(((~pos) & (pred == 0)).sum())}/{int((~pos).sum())}")
    print(f"Classes: {len(labels)-1}; original PNGs: {sum(map(len, groups))}")


if __name__ == "__main__":
    main()
