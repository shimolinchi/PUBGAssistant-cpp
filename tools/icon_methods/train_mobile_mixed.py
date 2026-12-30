"""Compatibility entry point for the project weapon-icon trainer."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
from train.weapon_icons.train_mobile_mixed import dataset, feature, main, model_for, real_rows, synthetic_groups

if __name__ == "__main__":
    main()
