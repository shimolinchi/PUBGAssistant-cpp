"""Train a MobileNetV3-Small HUD classifier from the local project's icon templates."""
import argparse
from importlib.util import find_spec
import json
import sys
from pathlib import Path
import numpy as np
import cv2
import torch
from torch import nn
project = Path(__file__).resolve().parents[2]
if not __package__:
    sys.path.insert(0, str(project))
if find_spec("torchvision") is None:
    sys.path.append(str(project / "assets/icon_methods/vendor"))
from torchvision.models import mobilenet_v3_small
from train.weapon_icons.train_weapon_icons import dataset


def model_for(classes):
    model = mobilenet_v3_small(num_classes=classes)
    # The HUD features are monochrome. Keep the MobileNetV3-Small blocks and head.
    model.features[0][0] = nn.Conv2d(1, 16, 3, 1, 1, bias=False)
    return model


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("templates", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    torch.manual_seed(517)
    torch.set_num_threads(3)
    cv2.setNumThreads(1)
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    names, groups = ["unknown"], [[]]
    for folder in sorted(args.templates.iterdir()):
        if not folder.is_dir():
            continue
        icons = []
        for path in sorted(folder.glob("*.png")):
            raw = path.read_bytes()
            im = cv2.imdecode(np.frombuffer(raw, np.uint8), cv2.IMREAD_GRAYSCALE) if raw else None
            if im is None or im.max() == 0:
                raise ValueError(path)
            icons.append(cv2.resize(im.astype("float32") / im.max(), (160, 50)))
        if icons:
            names.append(folder.name)
            groups.append(icons)
    if len(names) < 2:
        raise ValueError("No weapon classes found")
    x, y = dataset(np.random.default_rng(517), groups, 210)
    x, y = x.reshape(-1, 1, 20, 64).to(device), y.to(device)
    net = model_for(len(names)).to(device)
    opt = torch.optim.AdamW(net.parameters(), lr=.002)
    for epoch in range(18):
        net.train()
        for idx in torch.randperm(len(y)).to(device).split(192):
            if len(idx) < 2:
                continue
            opt.zero_grad()
            nn.functional.cross_entropy(net(x[idx]), y[idx]).backward()
            opt.step()
        if epoch == 12:
            for group in opt.param_groups:
                group["lr"] = .0005
    net.eval()
    vx, vy = dataset(np.random.default_rng(1159), groups, 24)
    with torch.inference_mode():
        pred = torch.cat([net(b.reshape(-1,1,20,64).to(device)).cpu() for b in vx.split(128)])
        conf, ids = pred.softmax(1).max(1)
        ids[conf < .80] = 0
        print("synthetic correct / total:", int((ids==vy).sum()), len(vy), flush=True)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    tmp_out = args.output.with_name(f"{args.output.name}.tmp")
    with tmp_out.open("wb") as stream:
        torch.jit.trace(net.cpu(), torch.zeros(1,1,20,64)).save(
            stream, _extra_files={"labels.txt": "\n".join(names), "input_size.json": json.dumps([64, 20])})
    tmp_out.replace(args.output)


if __name__ == "__main__":
    main()
