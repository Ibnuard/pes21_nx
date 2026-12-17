from pathlib import Path
from types import SimpleNamespace
import struct
import sys
import zlib

import pytest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))

from pes21_player_migration import identity_fingerprint
from realface_fl27_inventory import ROOT as FACE_ROOT, digest, overlay, sider_roots
from realface_fl27_plan import changes, identity, receipt_index, selected_members
from realface_fl27_convert import choose, select_batch
import realface_fl27_release as release


def test_sider_first_root_wins_per_file(tmp_path):
    ini = tmp_path/'sider.ini'
    ini.write_text('; cpk.root = "unused"\n livecpk.enabled = 1\n cpk.root = ".\\a"\n cpk.root = ".\\b"')
    for name in ('a', 'b'):
        path = tmp_path/name/FACE_ROOT/'42/#Win/face.fpk'
        path.parent.mkdir(parents=True)
        path.write_bytes(name.encode())
    tex = tmp_path/'b'/FACE_ROOT/'42/sourceimages/#windx11/face_bsm_alp.ftex'
    tex.parent.mkdir(parents=True)
    tex.write_bytes(b'color')
    members, archives = {}, []
    overlay(members, archives, sider_roots(tmp_path), {42})
    selected = selected_members(42, members[42])
    assert len(selected) == 2
    model = selected[f'{FACE_ROOT}/42/#Win/face.fpk']
    assert Path(model['archive']).read_bytes() == b'a'
    with pytest.raises(ValueError, match='Truncated'):
        digest(dict(model, offset=10))
    ini.write_text('livecpk.enabled = 0\ncpk.root = ".\\a"')
    assert not sider_roots(tmp_path)


def test_canonical_paths_ignore_backup_folder():
    prefix = f'{FACE_ROOT}/44/'
    names = ['#Win/face.fpk', 'sourceimages/#windx11/face_bsm_alp.ftex',
             '543/#Win/face.fpk', 'New folder/#Win/face.fpk', 'sourceimage/#windx11/face_bsm_alp.ftex']
    assert list(selected_members(44, {prefix+n: {} for n in names})) == [prefix+n for n in names[:2]]
    with pytest.raises(ValueError):
        selected_members(1, {prefix+names[0]: {}})
    with pytest.raises(ValueError):
        selected_members(44, {prefix+'#Win/face.fpk': {}, prefix+'#win/FACE.FPK': {}})


def test_identity_checks_card_and_independent_biography():
    card = dict(Id=77, BaseId=3, Country=5, Name='Ab Test', Foot=1, Age=22, Height=181, Position=2)
    row = dict(native_player_id=30, source_card_id=77, fingerprint=identity_fingerprint(card))
    mapping = dict(base_id=3, applied_native_id=30)
    bio = dict(country=5, height=181, age=22, foot=1, position=2, row_sha256='x')
    player = SimpleNamespace(player_id=3, name='Ab Test')
    def check():
        return identity(3, 30, mapping, {3: row}, {77: card}, {3: player}, {3: bio})
    assert check()
    bio['foot'] = 0
    assert not check()
    bio['foot'] = 1
    row['fingerprint'] = 'stale'
    assert not check()


def test_no_reuse_after_slot_change_or_missing_proof():
    row = dict(native_player_id=4, base_id=42, fingerprint='verified')
    prev = dict(row, files=[dict(member='prefix/face.fpk', sha256='one')])
    assert changes({'face.fpk': 'one'}, prev, row) == []
    assert changes({'face.fpk': 'two'}, prev, row) == ['face.fpk']
    assert changes({}, prev, dict(row, native_player_id=7)) == ['owner_changed']
    p = dict(row, status='source_ready', changes=['untracked'], fl27_id=42)
    assert choose({'players': [p]}, [42]) == [p]
    for other in (dict(p, native_player_id=0x100004), dict(p, status='identity_review'),
                  dict(p, changes=['owner_changed']), dict(p, fl27_id=25)):
        with pytest.raises(ValueError):
            choose({'players': [other]}, [42])


def test_refresh_covers_changed_pack_and_optional_uncovered_players():
    def row(n, **kw):
        return dict(dict(base_id=n+1, native_player_id=n, status='source_ready',
                         changes=['face.fpk'], ovr=84), **kw)
    queue = {'players': [row(2, ovr=50), row(3, status='unchanged'), row(4),
                         row(5, ovr=83), row(6, ovr=82), row(7, changes=['owner_changed']),
                         row(0x100008), row(9, status='identity_review')]}
    assert select_batch(queue, {2, 3, 7, 9}, {4}) == [3]
    assert select_batch(queue, {2, 3, 7, 9}, {4}, 83) == [3, 6]


def test_only_released_faces_advance_receipts(tmp_path):
    row = dict(base_id=4, native_player_id=71, fingerprint='x')
    old = dict(row, files=[dict(member='face.fpk', sha256='old')])
    current = dict(row, files=[dict(member='face.fpk', sha256='new')])
    release.write(tmp_path/'old/4/extraction.json', old)
    release.write(tmp_path/'inputs-v2/4/extraction.json', current)
    previous = receipt_index([tmp_path/'old', tmp_path/'inputs-v2'])
    assert previous == {'4': old}
    head = dict(row, status='candidate', source={'face.fpk': 'new'})
    result = release.released_receipts(previous, [head, dict(base_id=5, status='held')], tmp_path)
    assert result == {'4': current} and previous == {'4': old}
    for other in (dict(head, fingerprint='stale'), dict(head, source={'face.fpk': 'stale'})):
        with pytest.raises(ValueError):
            release.released_receipts(previous, [other], tmp_path)


def test_pinned_nro_prevents_staging_previous_runtime(tmp_path):
    path = tmp_path/'test.nro'
    path.write_bytes(bytes(16) + b'NRO0' + bytes(16))
    config = dict(nro=path, nro_sha256=release.sha(path))
    assert release.check_runtime(config) == path
    path.write_bytes(path.read_bytes() + b'changed')
    with pytest.raises(ValueError):
        release.check_runtime(config)


def test_sparse_hair_preserves_rgb_and_zeroes():
    texels = bytes([1, 2, 3, 0, 4, 5, 6, 41])
    assert release.restore_coverage(texels, [1]) == texels[:-1] + b'\x56'
    with pytest.raises(ValueError):
        release.restore_coverage(texels, [0])


def test_preview_bank_replaces_and_inserts_without_moving_owners():
    body = zlib.compress(b'body')
    bank = struct.pack('<8s6I', b'FNXMD169', 1, 2, 0, 32, len(body), 4) + body
    bank = release.replace_models(bank, {9: b'original'})
    out = release.replace_models(bank, {8: b'new face', 9: b'replaced'})
    assert release.HEADER.unpack_from(out) == (b'FNXMD169', 3, 2)
    for i, (key, expected) in enumerate(((0, b'body'), (8, b'new face'), (9, b'replaced'))):
        ident, offset, length, size = release.ENTRY.unpack_from(out, 16+16*i)
        assert (ident, size) == (key, len(expected))
        assert zlib.decompress(out[offset:offset+length]) == expected
    with pytest.raises(ValueError):
        release.replace_models(bank, {0: b'bad body'})


def test_neck_requires_agreement_and_protects_reviewed_palette(monkeypatch):
    palette = {i: (i*30, i*30, i*30) for i in range(1, 7)}
    monkeypatch.setattr(release, 'compare_necks', lambda *a: dict(
        palette_recommendation_stable=True, cooked_classification=dict(nearest_skin=5)))
    monkeypatch.setattr(release, 'neck_sectors', lambda img: [[palette[img]]*3]*2)
    tex = SimpleNamespace(decode=lambda level=0: 5)
    assert release.neck_policy(5, tex, (), palette, 1)['skin'] == 5
    with pytest.raises(ValueError, match='Protected'):
        release.neck_policy(5, tex, (), palette, 1, protected=True)
    tex.decode = lambda level=0: 3 if level else 5
    with pytest.raises(ValueError, match='drift'):
        release.neck_policy(5, tex, (), palette, 1)


def test_palette_cache_and_idle_input_gates():
    src = (ROOT/'source/exhibition_hub_render.inc').read_text()
    assert src.index('hub_banks.skin_key[i] != key') < src.index('nx_asset_read_range(&hub_banks.kits')
    assert 'valid && palette' in src and 'free(hub_banks.skin[1]);' in src
    hooks = (ROOT/'source/ue4_hooks.c').read_text()
    for key in ('main_menu_confirm_pending', 'main_menu_2p_team_selector_close_pending',
                'main_menu_2p_team_selector_start_pending', 'main_menu_2p_native_uniform_close_pending',
                'match_pause_request_pending'):
        exchange = hooks.index('__atomic_exchange_n(&'+key)
        assert '__atomic_load_n(&'+key in hooks[exchange-120:exchange]
