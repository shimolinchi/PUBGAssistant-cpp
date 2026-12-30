"""Fetch the official alpha silhouettes used by the local comparison."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import requests
import cv2
import numpy as np

ALIASES = {"AKM":"AK47", "S686":"Berreta686", "M762":"BerylM762", "DBS":"DP12",
           "Famas":"FAMASG2", "SLR":"FNFal", "M416":"HK416", "O12":"OriginS12",
           "Rocket":"PanzerFaust100M", "SCARL":"SCAR-L", "S12K":"Saiga12",
           "Tommy":"Thompson", "Win94":"Win1894", "S1897":"Winchester",
           "MK47":"Mk47Mutant", "MK12":"Mk12","MK14":"Mk14"}
def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("templates", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    revision = requests.get("https://api.github.com/repos/pubg/api-assets/commits/master", timeout=15)
    revision.raise_for_status()
    sha = revision.json()["sha"]
    def fetch(folder):
        name = ALIASES.get(folder.name, folder.name)
        url = f"https://raw.githubusercontent.com/pubg/api-assets/{sha}/Assets/Icons/Item/Weapon/Main/Item_Weapon_{name}_C.png"
        response = requests.get(url, timeout=20)
        if response.status_code == 404:
            return
        response.raise_for_status()
        img = cv2.imdecode(np.frombuffer(response.content,np.uint8),-1)
        if img is None or img.ndim != 3 or img.shape[2] != 4:
            raise ValueError(name)
        ok, encoded = cv2.imencode(".png", img[:, :, 3])
        if not ok:
            raise ValueError(name)
        (args.output / (folder.name + ".png")).write_bytes(encoded.tobytes())
    with ThreadPoolExecutor(6) as pool:
        list(pool.map(fetch, (p for p in args.templates.iterdir() if p.is_dir())))
    (args.output/"SOURCE.txt").write_text(f"https://github.com/pubg/api-assets/tree/{sha}/Assets/Icons/Item/Weapon/Main\n",encoding="utf8")
    print(len(list(args.output.glob("*.png"))), "official silhouettes")

if __name__=="__main__":
    main()
