"""Compatibility entry point for the project weapon-icon trainer."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from train.weapon_icons.augment_mobile_icons import DATA_ROOT, capture_rows, generate, main

if __name__ == "__main__":
    main()
