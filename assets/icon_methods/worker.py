"""Line based HUD crop inference. One backend per process, stdout is protocol only."""
import base64
import json
import sys
import os
from pathlib import Path
import cv2
import numpy as np

ROOT = Path(__file__).resolve().parent
cv2.setNumThreads(1)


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
            alpha = cv2.imread(str(path), 0)
            x, y, w, h = cv2.boundingRect((alpha > 64).astype("uint8"))
            scale = min(140 / w, 39 / h)
            icon = cv2.resize(alpha[y:y+h,x:x+w], None, fx=scale, fy=scale, interpolation=cv2.INTER_AREA)
            img = cv2.copyMakeBorder(icon,3,3,3,3,cv2.BORDER_CONSTANT)
            t = gradients(img)
            mask = (t*t).sum(axis=2) > .6
            self.templates.append((path.stem,t*mask[:,:,None],int(mask.sum())))
        if not self.templates:
            raise ValueError("No official icons")

    def __call__(self, image):
        scores = {}
        g = gray(image)
        for ratio in (.38,.44,.50,.56,.62,.68,.74,.80,.86,.92):
            scale = len(g) * ratio / 50
            patch = gradients(cv2.resize(g,None,fx=1/scale,fy=1/scale,interpolation=cv2.INTER_AREA))
            for name,t,n in self.templates:
                if patch.shape[0]<t.shape[0] or patch.shape[1]<t.shape[1]:
                    continue
                score = float(cv2.matchTemplate(patch,t,cv2.TM_CCORR).max()/n)
                scores[name] = max(scores.get(name,-1), score)
        ranks = sorted(scores, key=scores.get, reverse=True)
        if len(ranks)<2:
            return "",0
        best = scores[ranks[0]]
        return (ranks[0] if best>=.52 and best-scores[ranks[1]]>=.06 else ""), best


class Mobile:
    def __init__(self):
        import torch
        self.torch = torch
        torch.set_num_threads(1)
        extra = {"labels.txt":"", "input_size.json":""}
        self.net = torch.jit.load(str(ROOT/"mobile.pt"), map_location="cpu", _extra_files=extra).eval()
        self.labels = extra["labels.txt"].decode().splitlines()
        self.size = tuple(json.loads(extra["input_size.json"] or b"[64,20]"))

    def __call__(self,image):
        x=cv2.resize(gray(image),self.size,interpolation=cv2.INTER_AREA).astype("float32")
        x-=cv2.GaussianBlur(x,(9,9),0)
        x=np.clip(x/max(8.,float(x.std())), -4,4)
        with self.torch.inference_mode():
            conf,idx=self.net(self.torch.from_numpy(x)[None,None]).softmax(1)[0].max(0)
        return (self.labels[int(idx)] if int(idx) and conf >= 0.75 else ""),float(conf)


class Parser:
    def __init__(self):
        if (ROOT / "vendor").is_dir():
            sys.path.insert(0, str(ROOT / "vendor"))
        import torch
        from torchvision.models import resnet34
        self.torch=torch
        torch.set_num_threads(1)
        self.labels=(ROOT/"parser-labels.txt").read_text().splitlines()
        self.net=resnet34(num_classes=len(self.labels))
        self.net.load_state_dict(torch.load(ROOT/"weapon_classifierv1.0.pth",map_location="cpu",weights_only=True))
        self.net.eval()

    def __call__(self,image):
        rgb=cv2.cvtColor(cv2.resize(image,(224,224)),cv2.COLOR_BGR2RGB)/255.
        x=((rgb-np.array([.485,.456,.406]))/np.array([.229,.224,.225])).astype("float32").transpose(2,0,1)
        with self.torch.inference_mode():
            conf,idx=self.net(self.torch.from_numpy(x)[None]).softmax(1)[0].max(0)
        return (self.labels[int(idx)] if conf>=.8 else ""),float(conf)


class Hosted:
    def __init__(self):
        import requests
        self.session=requests.Session()
        self.key=os.environ["ROBOFLOW_API_KEY"]

    def __call__(self,image):
        ok,png=cv2.imencode(".png",image)
        if not ok:
            raise ValueError("encode")
        body={"model_id":"pubg-weapon/1","image":{"type":"base64","value":base64.b64encode(png).decode()}}
        r=self.session.post("https://serverless.roboflow.com/infer/classification",json=body,
                            headers={"Authorization":"Bearer "+self.key},timeout=(3,4), allow_redirects=False)
        r.raise_for_status()
        result=r.json()
        if isinstance(result,list):
            result=result[0]
        return result["top"] if float(result["confidence"])>=.8 else "",float(result["confidence"])


def main():
    backend={"official":Contours,"mobile":Mobile,"parser":Parser,"hosted":Hosted}[sys.argv[1]]()
    labels={p.name.lower():p.name for p in (ROOT.parent/"templates/weapons").iterdir() if p.is_dir()}
    aliases={"mk47_mutant":"mk47","aug_a3":"aug","frag_nade":"grenade","beryl_m762":"m762",
             "k98k":"kar98k","lynx_amr":"lynxamr","micro_uzi":"uzi","mini_14":"mini14","mk14_ebr":"mk14",
             "panzerfaust":"rocket","scar_l":"scarl","ump45":"ump","vss_vintorez":"vss"}
    print("READY",flush=True)
    for line in sys.stdin.buffer:
        frame=cv2.imdecode(np.frombuffer(base64.b64decode(line),np.uint8),cv2.IMREAD_COLOR)
        name,score=backend(frame)
        key=name.lower()
        print(json.dumps([labels.get(aliases.get(key,key),""), score]),flush=True)

if __name__=="__main__":
    main()
