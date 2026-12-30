"""Load shared tools while retaining legacy imports, resources and spawn identity."""
from pathlib import Path


def load(namespace):
    entry = Path(namespace['__file__'])
    source = Path(__file__).resolve().parents[2] / 'modules/PUBGAudio/tools/synthesis' / entry.name
    if not source.is_file():
        raise FileNotFoundError(f'PUBGAudio source is required for this legacy entry: {source}')
    # __file__ still locates the legacy JSON/HTML and multiprocessing entry.
    # Provenance must fingerprint the executed implementation, not this stub.
    namespace['_PUBG_AUDIO_SOURCE_FILE'] = str(source)
    exec(compile(source.read_bytes(), str(source), 'exec'), namespace)
