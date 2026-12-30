"""Compatibility entry; shared implementation lives in modules/PUBGAudio."""
from _shared_entry import load as _load

_load(globals())
del _load
