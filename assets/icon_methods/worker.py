"""Line based HUD crop inference. One backend per process, stdout is protocol only."""
import base64
import json
import math
import sys
import os
from pathlib import Path
import cv2
import numpy as np

ROOT = Path(__file__).resolve().parent
cv2.setNumThreads(1)


def _imread_gray(path: Path):
    try:
        data = path.read_bytes()
    except OSError:
        return None
    if not data:
        return None
    return cv2.imdecode(np.frombuffer(data, dtype=np.uint8), cv2.IMREAD_GRAYSCALE)


def gray(image):
    return cv2.cvtColor(image, cv2.COLOR_BGR2GRAY)


def gradients(image):
    image = cv2.GaussianBlur(image, (3, 3), 0)
    x = cv2.Sobel(image, cv2.CV_32F, 1, 0)
    y = cv2.Sobel(image, cv2.CV_32F, 0, 1)
    norm = np.maximum(22, cv2.magnitude(x, y))
    return np.dstack((x / norm, y / norm))


class Contours:
    def __init__(self):
        self.templates = []
        for path in sorted((ROOT / "official").glob("*.png")):
            alpha = _imread_gray(path)
            if alpha is None or alpha.size == 0:
                continue
            x, y, w, h = cv2.boundingRect((alpha > 64).astype("uint8"))
            if w <= 0 or h <= 0:
                continue
            scale = min(140 / w, 39 / h)
            icon = cv2.resize(alpha[y:y+h,x:x+w], None, fx=scale, fy=scale, interpolation=cv2.INTER_AREA)
            img = cv2.copyMakeBorder(icon,3,3,3,3,cv2.BORDER_CONSTANT)
            t = gradients(img)
            mask = (t*t).sum(axis=2) > .6
            n = int(mask.sum())
            if n > 0:
                self.templates.append((path.stem, t * mask[:, :, None], n))
        if not self.templates:
            raise ValueError("No official icons")

    def __call__(self, image):
        scores = {}
        g = gray(image)
        if g.shape[0] < 3 or g.shape[1] < 3:
            return "", 0.0
        seen_sizes = set()
        for ratio in (.38,.44,.50,.56,.62,.68,.74,.80,.86,.92):
            scale = len(g) * ratio / 50
            if scale <= 0:
                continue
            tw = round(g.shape[1] / scale)
            th = round(g.shape[0] / scale)
            if tw < 3 or th < 3 or (tw, th) in seen_sizes:
                continue
            seen_sizes.add((tw, th))
            patch = gradients(cv2.resize(g, (tw, th), interpolation=cv2.INTER_AREA))
            for name,t,n in self.templates:
                if patch.shape[0]<t.shape[0] or patch.shape[1]<t.shape[1]:
                    continue
                score = float(cv2.matchTemplate(patch,t,cv2.TM_CCORR).max()/n)
                if math.isfinite(score):
                    scores[name] = max(scores.get(name,-1), score)
        ranks = sorted(scores, key=scores.get, reverse=True)
        if len(ranks)<2:
            return "", 0.0
        best = scores[ranks[0]]
        return (ranks[0] if best>=.52 and best-scores[ranks[1]]>=.06 else ""), best


class Mobile:
    def __init__(self):
        import torch
        self.torch = torch
        torch.set_num_threads(1)
        extra = {"labels.txt":"", "input_size.json":""}
        with (ROOT / "mobile.pt").open("rb") as stream:
            self.net = torch.jit.load(stream, map_location="cpu", _extra_files=extra).eval()
        labels_raw = extra["labels.txt"]
        self.labels = (labels_raw.decode("utf-8") if isinstance(labels_raw, (bytes, bytearray)) else str(labels_raw)).splitlines()
        self.size = tuple(json.loads(extra["input_size.json"] or b"[64,20]"))

    def __call__(self,image):
        x=cv2.resize(gray(image),self.size,interpolation=cv2.INTER_AREA).astype("float32")
        x-=cv2.GaussianBlur(x,(9,9),0)
        x*=1.0/max(8.0,float(x.std()))
        np.clip(x,-4.0,4.0,out=x)
        with self.torch.inference_mode():
            conf,idx=self.net(self.torch.from_numpy(x)[None,None]).softmax(1)[0].max(0)
        idx_i = int(idx)
        conf_f = float(conf)
        return (self.labels[idx_i] if 0 < idx_i < len(self.labels) and conf_f >= 0.75 else ""), conf_f


class Parser:
    _MEAN = np.array([.485, .456, .406], dtype=np.float32)
    _INV_STD = (1.0 / np.array([.229, .224, .225], dtype=np.float32))

    def __init__(self):
        if (ROOT / "vendor").is_dir():
            sys.path.insert(0, str(ROOT / "vendor"))
        import torch
        from torchvision.models import resnet34
        self.torch=torch
        torch.set_num_threads(1)
        self.labels=(ROOT/"parser-labels.txt").read_text(encoding="utf-8").splitlines()
        self.net=resnet34(num_classes=len(self.labels))
        with (ROOT / "weapon_classifierv1.0.pth").open("rb") as stream:
            self.net.load_state_dict(torch.load(stream, map_location="cpu", weights_only=True))
        self.net.eval()

    def __call__(self,image):
        rgb=cv2.cvtColor(cv2.resize(image,(224,224)),cv2.COLOR_BGR2RGB).astype(np.float32)*(1.0/255.0)
        x=((rgb - self._MEAN) * self._INV_STD).transpose(2,0,1)
        with self.torch.inference_mode():
            conf,idx=self.net(self.torch.from_numpy(x)[None]).softmax(1)[0].max(0)
        idx_i = int(idx)
        conf_f = float(conf)
        return (self.labels[idx_i] if 0 <= idx_i < len(self.labels) and conf_f >= .8 else ""), conf_f


class Hosted:
    def __init__(self):
        import requests
        self.requests = requests
        self.session=requests.Session()
        self.key=os.environ["ROBOFLOW_API_KEY"]

    def __call__(self,image):
        ok,png=cv2.imencode(".png",image)
        if not ok:
            return "", 0.0
        body={"model_id":"pubg-weapon/1","image":{"type":"base64","value":base64.b64encode(png).decode()}}
        try:
            r=self.session.post("https://serverless.roboflow.com/infer/classification",json=body,
                                headers={"Authorization":"Bearer "+self.key},timeout=(1.0,1.2), allow_redirects=False)
            r.raise_for_status()
            result=r.json()
            if isinstance(result,list):
                result=result[0]
            conf = float(result["confidence"])
            return (str(result["top"]) if conf>=.8 else ""), conf
        except (self.requests.RequestException, KeyError, ValueError, IndexError, TypeError):
            return "", 0.0


def _read_exact(stream, count: int) -> bytes:
    if count <= 0:
        return b""
    first = stream.read(count)
    if not first or len(first) == count:
        return first or b""
    buf = bytearray(first)
    while len(buf) < count:
        chunk = stream.read(count - len(buf))
        if not chunk:
            return b""
        buf.extend(chunk)
    return bytes(buf)


def main():
    backends = {"official":Contours,"mobile":Mobile,"parser":Parser,"hosted":Hosted}
    if len(sys.argv) < 2 or sys.argv[1] not in backends:
        raise SystemExit("Usage: worker.py <official|mobile|parser|hosted>")
    backend = backends[sys.argv[1]]()
    weapons_dir = ROOT.parent / "templates/weapons"
    labels = {p.name.lower(): p.name for p in weapons_dir.iterdir() if p.is_dir()} if weapons_dir.is_dir() else {}
    aliases={"mk47_mutant":"mk47","aug_a3":"aug","frag_nade":"grenade","beryl_m762":"m762",
             "k98k":"kar98k","lynx_amr":"lynxamr","micro_uzi":"uzi","mini_14":"mini14","mk14_ebr":"mk14",
             "panzerfaust":"rocket","scar_l":"scarl","ump45":"ump","vss_vintorez":"vss"}
    print("READY",flush=True)
    stdin = sys.stdin.buffer
    while True:
        line = stdin.readline()
        if not line:
            break
        header = line.strip()
        if not header:
            continue
        frame = None
        if header.startswith(b"RAW "):
            parts = header.split()
            if len(parts) == 3:
                try:
                    w, h = int(parts[1]), int(parts[2])
                except ValueError:
                    w = h = 0
                if 0 < w <= 4096 and 0 < h <= 4096:
                    payload = _read_exact(stdin, w * h * 3)
                    if len(payload) == w * h * 3:
                        frame = np.frombuffer(payload, dtype=np.uint8).reshape((h, w, 3))
                    else:
                        break
        else:
            try:
                decoded = base64.b64decode(header, validate=False)
                if decoded:
                    frame = cv2.imdecode(np.frombuffer(decoded, np.uint8), cv2.IMREAD_COLOR)
            except Exception:
                frame = None
        if frame is None or frame.size == 0 or frame.ndim != 3 or frame.shape[2] != 3:
            print('["", 0.0]', flush=True)
            continue
        name, score = backend(frame)
        score = float(score) if math.isfinite(float(score)) else 0.0
        key = name.lower()
        print(json.dumps([labels.get(aliases.get(key, key), ""), score], allow_nan=False), flush=True)

if __name__=="__main__":
    main()
