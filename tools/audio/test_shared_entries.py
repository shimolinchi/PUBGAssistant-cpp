"""Legacy import/CLI, resource, provenance and Windows spawn compatibility."""
import importlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
LEGACY = ROOT / 'tools/audio'
SHARED = ROOT / 'modules/PUBGAudio/tools/synthesis'
ENTRIES = ('build_motion_preview', 'export_motion_labels', 'generate_mixed_dataset',
           'generate_motion_dataset', 'generate_self_audio_dataset', 'prepare_motion_sources',
           'prepare_self_audio_sources', 'self_audio_synthesis')


@pytest.mark.parametrize('name', ENTRIES)
def test_cli_still_runs_from_an_unrelated_directory(name, tmp_path):
    result = subprocess.run([sys.executable, str(LEGACY / (name + '.py')), '--help'],
                            cwd=tmp_path, capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stderr
    if name != 'self_audio_synthesis':
        assert 'usage:' in result.stdout


@pytest.mark.parametrize('name', ('generate_mixed_dataset', 'generate_motion_dataset', 'generate_self_audio_dataset'))
def test_plan_records_implementation_hashes_instead_of_entry_stubs(name, tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(LEGACY))
    for cached_mod in ('generate_mixed_dataset', 'generate_motion_dataset', 'generate_self_audio_dataset',
                       'motion_synthesis', 'self_audio_synthesis', '_shared_entry'):
        monkeypatch.delitem(sys.modules, cached_mod, raising=False)
    import generate_mixed_dataset as common
    gen = importlib.import_module(name)
    sources = tmp_path / 'sources'
    sources.mkdir()
    (sources / 'sources.json').write_text(json.dumps(dict(sources=[])), encoding='utf-8')
    hrir = tmp_path / 'hrir.zip'
    hrir.write_bytes(b'plan-only hash fixture; never rendered')
    output = tmp_path / 'planned'
    args = [name + '.py', '--sources', str(sources), '--hrir', str(hrir),
            '--output', str(output), '--plan-only']
    if name == 'generate_mixed_dataset':
        args += ['--config', str(LEGACY / 'mix_dataset_v1.json')]
        monkeypatch.setattr(gen, 'split_sources', lambda *a: {})
    else:
        monkeypatch.setattr(gen, 'source_pools', lambda *a: ({}, {}))
    monkeypatch.setattr(gen, 'plan', lambda *a: [])
    monkeypatch.setattr(sys, 'argv', args)
    gen.main()
    identity = json.loads((output / 'generation_identity.json').read_text(encoding='utf-8'))
    assert identity['generator_sha256'] == common.sha_file(SHARED / (name + '.py'))
    assert identity['generator_sha256'] != common.sha_file(LEGACY / (name + '.py'))
    if name != 'generate_mixed_dataset':
        assert identity['core_sha256'] == common.sha_file(common.source_file(gen.motion))
        assert identity['shared_v1_sha256'] == common.sha_file(SHARED / 'generate_mixed_dataset.py')
    if name == 'generate_self_audio_dataset':
        assert identity['shared_v2_core_sha256'] == common.sha_file(LEGACY / 'motion_synthesis.py')
    assert not list(output.rglob('*.wav'))


def test_resources_module_identity_and_spawn_keep_legacy_semantics(tmp_path):
    # A complete tiny checkout, with different root/module resources, detects an
    # accidental __file__, cwd or import-path change without editing user files.
    for src, dest in [(LEGACY, tmp_path / 'tools/audio'),
                      (SHARED, tmp_path / 'modules/PUBGAudio/tools/synthesis')]:
        shutil.copytree(src, dest, ignore=shutil.ignore_patterns('__pycache__', '.pytest_cache'))
    legacy = tmp_path / 'tools/audio'
    cfg = json.loads((legacy / 'mix_dataset_v1.json').read_text(encoding='utf-8'))
    cfg['seed'] = 7890123
    (legacy / 'mix_dataset_v1.json').write_text(json.dumps(cfg), encoding='utf-8')
    (legacy / 'motion_preview.html').write_text('LEGACY_HTML /*__SCENE_DATA__*/', encoding='utf-8')
    preview = tmp_path / 'preview'
    preview.mkdir()
    (preview / 'manifest.jsonl').write_text('', encoding='utf-8')
    (preview / 'source_manifest.json').write_text('{"sources":[]}', encoding='utf-8')
    script = tmp_path / 'spawn_probe.py'
    script.write_text('''import multiprocessing as mp
from pathlib import Path
import generate_motion_dataset as gen
import build_motion_preview as preview
import generate_mixed_dataset as common
import sys
if __name__ == '__main__':
    assert Path(gen.__file__).parent.name == 'audio'
    assert Path(gen.motion.__file__).parent.name == 'audio'
    assert gen.configuration()['seed'] == 7890123
    assert common.source_file(gen).parent.name == 'synthesis'
    with mp.get_context('spawn').Pool(2) as pool:
        assert [c['seed'] for c in pool.starmap(gen.configuration, [(), ()])] == [7890123]*2
    sys.argv = ['build_motion_preview.py', '--preview', sys.argv[1]]
    preview.main()
''', encoding='utf-8')
    result = subprocess.run([sys.executable, str(script), str(preview)], cwd=tmp_path,
                            env=dict(os.environ, PYTHONPATH=str(legacy)),
                            capture_output=True, text=True, timeout=45)
    assert result.returncode == 0, result.stderr
    assert (preview / '试听与轨迹.html').read_text(encoding='utf-8').startswith('LEGACY_HTML const sceneData = [];')


def test_missing_shared_checkout_has_a_clear_error(tmp_path):
    legacy = tmp_path / 'tools/audio'
    legacy.mkdir(parents=True)
    for name in ['_shared_entry.py', 'generate_motion_dataset.py']:
        shutil.copy2(LEGACY / name, legacy / name)
    result = subprocess.run([sys.executable, str(legacy / 'generate_motion_dataset.py'), '--help'],
                            capture_output=True, text=True, timeout=10)
    assert result.returncode != 0 and 'PUBGAudio source is required' in result.stderr


def test_standalone_shared_module_needs_no_root_compatibility_loader(tmp_path):
    # Only the module tree is present; it must remain independently usable.
    source = tmp_path / 'standalone'
    shutil.copytree(SHARED, source, ignore=shutil.ignore_patterns('__pycache__'))
    result = subprocess.run([sys.executable, str(source / 'generate_motion_dataset.py'), '--help'],
                            cwd=tmp_path, env=dict(os.environ, PYTHONPATH=''),
                            capture_output=True, text=True, timeout=30)
    assert result.returncode == 0, result.stderr
