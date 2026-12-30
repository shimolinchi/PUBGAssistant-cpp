"""Start the PUBGAudio submodule's native training CLI from the parent repository."""
import sys
from pathlib import Path

if __name__ == "__main__":
    source = Path(__file__).resolve().parents[2] / "modules/PUBGAudio/src"
    if not (source / "pubg_audio/train.py").is_file():
        raise SystemExit("Initialize the modules/PUBGAudio submodule before training.")
    sys.path.insert(0, str(source))
    from pubg_audio.train import main
    main()
