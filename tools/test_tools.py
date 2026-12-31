"""Offline tool fixtures: no desktop capture, Tk windows or user asset writes."""
import json
from pathlib import Path
import sys

import cv2
import numpy as np
import pytest

TOOLS_DIR = str(Path(__file__).resolve().parent)
if TOOLS_DIR not in sys.path:
    sys.path.insert(0, TOOLS_DIR)

import create_pnt_template as template
import region_preview_overlay as preview


def test_region_preview_has_labels_for_every_known_region():
    assert all(key in preview.REGION_NAMES for key in preview.ORDER)
    assert preview.REGION_NAMES['scope_top_edge_4x_region'] == '四倍镜内边'


def test_preview_skips_bad_regions_and_preserves_negative_physical_origin(tmp_path, monkeypatch):
    config = tmp_path / 'config.json'
    config.write_text(json.dumps(dict(real_regions={
        'valid': dict(left=-1900, top=-1060, width=40, height=30),
        'infinite': dict(left=float('inf'), top=0, width=10, height=10),
        'nan': dict(left=0, top=0, width=float('nan'), height=10),
        'empty': dict(left=0, top=0, width=0, height=10),
        'bad': dict(left='invalid'),
    })), encoding='utf-8')
    monkeypatch.setattr(preview, 'CONFIG_FILE', config)
    assert preview.load_regions() == {'valid': dict(left=-1900, top=-1060, width=40, height=30)}


def test_preview_loads_split_region_profile_when_main_config_omits_real_regions(tmp_path, monkeypatch):
    config = tmp_path / 'config.json'
    config.write_text('{}', encoding='utf-8')
    regions_dir = tmp_path / 'regions'
    regions_dir.mkdir()
    (regions_dir / '3840_2160.json').write_text(json.dumps(dict(
        resolution=dict(width=3840, height=2160),
        real_regions=dict(weapon_region=dict(left=2200, top=2000, width=160, height=50)),
    )), encoding='utf-8')
    monkeypatch.setattr(preview, 'CONFIG_FILE', config)
    monkeypatch.setattr(preview, '_primary_screen_size', lambda: (3840, 2160))
    assert preview.load_regions() == {'weapon_region': dict(left=2200, top=2000, width=160, height=50)}


def test_marker_template_unicode_path_mask_and_non_overwriting_names(tmp_path, monkeypatch):
    monkeypatch.setattr(template, 'OUTPUT_DIR', tmp_path / 'out')
    image = np.zeros((8, 8, 3), np.uint8)
    image[2:4, 3:5] = (0, 0, 255)
    source = tmp_path / '标点.png'
    source.write_bytes(cv2.imencode('.png', image)[1].tobytes())
    mode = dict(Yellow=dict(lower=[0, 255, 255], upper=[0, 255, 255]))
    first, pixels, size = template.create_template(source, mode)
    assert pixels == 4 and size == (4, 4)
    result = cv2.imdecode(np.frombuffer(first.read_bytes(), np.uint8), cv2.IMREAD_UNCHANGED)
    assert result.shape == (4, 4, 4)
    assert not result[:, :, :3].any() and np.count_nonzero(result[:, :, 3]) == 4
    original = first.read_bytes()
    second, *_ = template.create_template(source, mode)
    assert first.name == '0.png' and second.name == '1.png' and first.read_bytes() == original


def test_icon_worker_unicode_imread_and_small_crop_safety(tmp_path):
    worker_dir = str(Path(__file__).resolve().parents[1] / 'assets' / 'icon_methods')
    if worker_dir not in sys.path:
        sys.path.insert(0, worker_dir)
    import worker

    unicode_dir = tmp_path / '武器图标_测试'
    unicode_dir.mkdir()
    sample = np.full((12, 24), 200, dtype=np.uint8)
    png_path = unicode_dir / 'M416.png'
    png_path.write_bytes(cv2.imencode('.png', sample)[1].tobytes())
    loaded = worker._imread_gray(png_path)
    assert loaded is not None and loaded.shape == (12, 24) and int(loaded[0, 0]) == 200
    assert worker._imread_gray(unicode_dir / 'missing.png') is None

    import io
    assert worker._read_exact(io.BytesIO(b'abcdef'), 6) == b'abcdef'
    assert worker._read_exact(io.BytesIO(b'abc'), 6) == b''

    class ChunkedStream:
        def __init__(self, chunks):
            self._chunks = list(chunks)

        def read(self, n):
            if not self._chunks:
                return b''
            head = self._chunks.pop(0)
            if len(head) > n:
                self._chunks.insert(0, head[n:])
                return head[:n]
            return head

    assert worker._read_exact(ChunkedStream([b'ab', b'cd', b'ef']), 6) == b'abcdef'
    assert worker._read_exact(ChunkedStream([b'ab', b'']), 6) == b''


def test_marker_tool_missing_rules_or_colour_fails_without_an_output(tmp_path, monkeypatch):
    monkeypatch.setattr(template, 'OUTPUT_DIR', tmp_path / 'out')
    with pytest.raises(RuntimeError):
        template.rules_for_mode({})
    with pytest.raises(RuntimeError):
        template.trim_to_mask(np.zeros((2, 2, 4), np.uint8), np.zeros((2, 2), np.uint8))
    assert not (tmp_path / 'out').exists()
