"""Compatibility entry point for the project weapon-icon trainer."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from train.weapon_icons.train_weapon_icons import HEIGHT, REJECT, WIDTH, background, dataset, feature, main, sample

if __name__ == "__main__":
    main()
