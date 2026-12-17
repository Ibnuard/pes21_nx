from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
from realface_fl27_scope import restrict, roster_pool, selected_clubs, DIVISIONS, MIXED
import realface_fl27_release as release


def player(base, ovr, state='source_ready', **extra):
    p = dict(base_id=base, fl27_id=base, native_player_id=base, ovr=ovr,
             status=state, changes=['untracked'])
    p.update(extra)
    return p


def test_squad_includes_reserves_but_stars_only_outside_clubs():
    pool = set(range(1, 13))
    include = '#define PES21_PLAYER_MIGRATION_BUILD_ID "abc"\n'
    include += 'static const uint32_t exhibition_migration_team_99_players[] = {'
    include += ', '.join(f'{n}u' for n in sorted(pool))+'};'
    assert roster_pool(include, 'abc', {99}) == pool
    for build, teams in [('def', {99}), ('abc', {99, 100})]:
        with pytest.raises(ValueError):
            roster_pool(include, build, teams)
    p = [player(45, 55, native_player_id=12), player(13, 82), player(14, 83),
         player(15, 88, 'unchanged'), player(16, 90, 'identity_review'),
         player(17, 88, changes=['owner_changed']), player(18, 90, native_player_id=1 << 22)]
    scope, ids = restrict(dict(players=p), pool)
    assert ids == [45, 14] and len(scope['players']) == 6
    assert scope['scope']['unmatched'] == list(range(1, 12))
    assert scope['scope']['stars'] == 5
    with pytest.raises(ValueError):
        restrict(dict(players=p+[player(45, 68, native_player_id=44)]), pool)


def test_mixed_categories_require_explicit_club_matches():
    groups = [dict(key=k, team_ids=[i]) for i, k in enumerate(DIVISIONS, 1)]
    teams = []
    for key, clubs in MIXED.items():
        groups.append(dict(key=key, team_ids=list(clubs)+[987]))
        teams.extend(dict(team_id=k, display_name=v) for k, v in clubs.items())
    data = dict(categories=groups, teams=teams)
    assert selected_clubs(data) == {1, 2, 3, 4, 17873, 18961, 5738}
    teams[-1]['display_name'] = 'Changed'
    with pytest.raises(ValueError):
        selected_clubs(data)


def test_sparse_rectangular_mip_uses_nonempty_parent(monkeypatch, tmp_path):
    from types import SimpleNamespace
    mips = [SimpleNamespace(width=8, height=4), SimpleNamespace(width=4, height=2)]
    initial = [bytes([10, 11, 12, 85])+bytes(31*4), bytes([18, 19, 20, 51])+bytes(7*4)]
    class Atlas:
        format = 'PF_B8G8R8A8'
        def __init__(self, path):
            self.mips = mips
            self.data = [initial[0], path.read_bytes()]
        def payload(self, i):
            return self.data[i]
        def replace(self, data):
            assert data[0] == initial[0]
            return {'uexp': data[1]}
    path = tmp_path/'hair.uexp'
    path.write_bytes(initial[1])
    monkeypatch.setattr(release, 'Texture', Atlas)
    monkeypatch.setattr(release, 'protect_texture', lambda path: None)
    release.preserve_sparse_hair(path)
    release.preserve_sparse_hair(path)
    assert path.read_bytes() == bytes([18, 19, 20, 86])+bytes(7*4)



def test_missing_positions_use_only_small_connected_rings():
    from types import SimpleNamespace as Box
    import numpy as np
    from realface_fl27_repair import repair_missing_positions
    def vertex(x, y):
        return Box(position=Box(x=x, y=y, z=0.0))
    def damaged():
        return Box(position=Box(x=np.nan, y=np.nan, z=np.nan))
    v = [damaged(), vertex(-.003, 0), vertex(0, -.003), vertex(.003, 0), vertex(0, .003)]
    mesh = Box(vertices=v+[vertex(.01, 0) for _ in range(495)],
               faces=[Box(vertices=[v[0], v[i], v[i % 4 + 1]]) for i in range(1, 5)])
    assert repair_missing_positions(mesh) == 1
    assert (v[0].position.x, v[0].position.y, v[0].position.z) == (0., 0., 0.)
    v[0].position = damaged().position
    v[2].position.y = -.05
    with pytest.raises(ValueError, match='bounded'):
        repair_missing_positions(mesh)
    assert np.isnan(v[0].position.x)


def test_lnm_requires_own_diffuse():
    from types import SimpleNamespace as Box
    from realface_fl27_repair import adapt
    def material(texture):
        return Box(technique='pes3DDF_Skin_Face_LNM',
                   textures=[('Base_Tex_SRGB', Box(filename=texture))])
    good, other = material('face_bsm_alp.dds'), material('other.dds')
    v = Box(position=Box(x=.02, y=.05, z=0.))
    face = Box(meshes=[Box(materialInstance=m, vertices=[v]) for m in (good, other)])
    assert adapt(dict(face=face, hair=Box(meshes=[]))) == {'face_diffuse_lnm': True}
    assert good.technique == 'pes3DDF_Skin_Face'
    assert other.technique == 'pes3DDF_Skin_Face_LNM'


def test_empty_slot_requires_proof_and_zero_alpha(tmp_path):
    import json
    prepared = tmp_path
    evidence = dict(mips=[dict(alpha_max=0)])
    stats = dict(hair_triangles=1)
    proof = dict(unproven=0, visible_source_removed=False, source_skin_changed=False)
    (prepared/'hair-projection.json').write_text(json.dumps(dict(
        method=dict(mode='proven_invisible_native_slot', proof=proof))))
    (prepared/'invisible-source-slot-proof.json').write_text(json.dumps(proof))
    assert release.verified_empty_slot(prepared, evidence, stats)
    evidence['mips'][0]['alpha_max'] = 1
    assert not release.verified_empty_slot(prepared, evidence, stats)
    evidence['mips'][0]['alpha_max'] = 0
    (prepared/'invisible-source-slot-proof.json').write_text(json.dumps(dict(proof, unproven=1)))
    assert not release.verified_empty_slot(prepared, evidence, stats)
