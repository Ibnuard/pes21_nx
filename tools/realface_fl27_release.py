"""Pair verified FL27 heads with gameplay and Exhibition, without modifying the input."""
import hashlib
import math
from pathlib import Path
import shutil
import struct
import zlib

from PIL import Image
from audit_realface_runtime_assets import dependency_names, texture_evidence
from audit_skin_palette import lab
from build_exhibition_hub_players import part, poses
from cooked_texture import Texture
from pack_runtime_assets import pack_entries, read_archive
from pes21_player_migration import member_payload
from realface_batch import command, valid_cache, valid_prepared_cache
from realface_batch_inventory import read, write
from realface_budget_experiment import POLICY, validate_preparation
from realface_budget_package import counts
from realface_fl27_inventory import PARTS
from realface_hair_mips import protect_texture
from realface_neck_review import mesh_arrays, neck_sectors
from realface_pipeline import sha
from realface_skin_batch import MEMBER, classify
from realface_skin_provenance import compare_necks, matching_identity
from realface_skin_scope import effective_body_skin
from realface_surface_patch import BASE, FACE, GAME, NEW_PARENT, PARENT, asset_names, patch_names
from stage_skin_profile_update import stage
from sync_exhibition_skin import ENTRY, HEADER, sync_bank


def neck_policy(source, texture, geometry, palette, current, protected=False):
    comparison = compare_necks(source, texture.decode(), palette, current)
    if comparison.get('max_delta_e76', 0) > 4:
        raise ValueError('Neck changed during cook')
    samples = []
    for image in (source, texture.decode(), texture.decode(1)):
        bands = neck_sectors(*geometry, image)
        if not bands:
            raise ValueError('Not enough opaque neck surface')
        samples.extend(classify(group, palette, current) for group in bands)
    # Require the same material at corresponding positions on both neck bands.
    drift = max(math.dist(lab(a), lab(b)) for i in range(2, 6)
                for a, b in zip(samples[i % 2]['rgb'], samples[i]['rgb']))
    if drift > 4:
        raise ValueError('Cooked neck drift exceeds 4 Lab units')
    # A fixed atlas rectangle sometimes straddles two nearly identical skin
    # choices. Resolve close calls using actual UVs on both neck bands.
    best = min(palette, key=lambda k: sum(s['delta_e76'][k] for s in samples))
    gain = [s['delta_e76'][current] - s['delta_e76'][best] for s in samples]
    regret = max(s['delta_e76'][best] - s['delta_e76'][s['nearest_skin']] for s in samples)
    votes = sum(s['votes'].count(best) for s in samples)
    if max(s['delta_e76'][best] for s in samples) > 22:
        raise ValueError('Outside the native palette range')
    if max(s['improvement'] for s in samples) < 4:
        selected = current
    elif (comparison['palette_recommendation_stable'] and
          comparison['cooked_classification']['nearest_skin'] == best and
          all(s['nearest_skin'] == best and s['improvement'] >= 3 for s in samples) and votes >= 14):
        selected = best
    elif (regret < 1 and votes >= 11 and min(gain) >= 2 and sum(gain) >= 4 * len(samples)
          and max(s['delta_e76'][best] for s in samples) <= 10):
        selected = best
    else:
        raise ValueError('Neck samples disagree on a substantial change')
    if max(s['delta_e76'][selected] for s in samples) > 22:
        raise ValueError('Selected neck palette outside the native range')
    if protected and selected != current:
        raise ValueError('Protected palette requires manual review')
    return dict(skin=selected, previous=current, drift=drift, comparison=comparison, samples=samples)


def checked_assets(row, source, cache, folder, template):
    if (row['status'] not in ('validated', 'validated_cached') or source['status'] != 'source_ready'
            or 'owner_changed' in source['changes']):
        raise ValueError('Missing validated source')
    base, native = row['base_id'], row['native_player_id']
    if native & 0xf007ffff != native or not native or source['fl27_id'] != base:
        raise ValueError('Unsafe lookup')
    receipt = read(cache / 'inputs-v2' / str(base) / 'extraction.json')
    prepared, cooked = Path(row['folder']), Path(row['cooked_folder'])
    if not valid_prepared_cache(prepared, row['cache_key']) or not valid_cache(cooked, row['cooked_cache_key']):
        raise ValueError('Changed preparation or cooked files')
    profile = read(prepared / 'ue-profile.json')
    dense = read(prepared / 'recipe.json')['source']
    matching_identity(source, receipt, row, profile, dense)
    if (source['source_identity_evidence']['canonical_fingerprint'] != row['fingerprint'] or
            any(profile.get(k) != v for k, v in POLICY.items())):
        raise ValueError('Identity or texture policy mismatch')
    actual = {Path(f['member']).name.lower(): f['sha256'] for f in receipt['files']
              if Path(f['member']).name.lower() in PARTS}
    if actual != source['parts']:
        raise ValueError('Changed source since inventory')
    proof = read(cooked / 'verification.json')
    if (base, native) != (proof['base_id'], proof['native_player_id']):
        raise ValueError('Wrong cook proof')
    stats = counts(proof, 5000)
    total = validate_preparation(read(prepared / 'simplification.json'),
                                 read(prepared / 'hair-projection.json'), 5000)
    if total != stats['triangles'] or total != row['triangles']:
        raise ValueError('Geometry count changed')
    names = asset_names(native)
    files = cooked / 'assets'
    if {p.name for p in files.iterdir()} != {Path(p).name for p in names}:
        raise ValueError('Unexpected asset inventory')
    (folder / FACE).mkdir(parents=True, exist_ok=True)
    for name in names:
        shutil.copyfile(files / Path(name).name, folder / name)
    instance = f'face_{native}.uasset'
    patch_names(files / instance, folder / FACE / instance,
                {PARENT: NEW_PARENT, GAME+PARENT: GAME+NEW_PARENT}, template)
    if dependency_names(folder, native):
        raise ValueError('Material or skeleton dependencies changed')
    hair = folder / FACE / f'{native}_hair_parts_color_tablet.uexp'
    preserve_sparse_hair(hair)
    alpha = texture_evidence(Texture(hair))
    face = Texture(folder / FACE / f'{native}_face_tablet.uexp')
    if not texture_evidence(face)['every_mip_opaque']:
        raise ValueError('Missing face coverage')
    if alpha['fully_discarded_mips'] and not verified_empty_slot(prepared, alpha, stats):
        raise ValueError('Missing face or hair coverage')
    geometry = mesh_arrays((folder / FACE / f'{native}_face.uexp').read_bytes(), stats['face_triangles'])
    return stats, geometry, face


def verified_empty_slot(prepared, evidence, stats):
    if stats['hair_triangles'] != 1 or any(m['alpha_max'] for m in evidence['mips']):
        return False
    method = read(prepared / 'hair-projection.json')['method']
    if method['mode'] == 'verified_empty_slot':
        proof = method['proof']
        if (proof['policy'] != 'existing_transparent_native_head_slot_v1'
                or proof['triangles'] != 1 or proof['alpha_max'] != 0
                or proof['visible_source_removed'] or proof['geometry_replaced']
                or proof['binding_changed']):
            return False
        source = read(prepared / 'recipe.json')['source']
        profile = Path(source['profile'])
        partition = profile.with_name('partition-proof.json')
        hashes = source['input_hashes']
        if any(hashes.get(str(f)) != sha(f) for f in (profile, partition)):
            return False
        part = read(partition)
        original = Path(part['source_profile'])
        if hashes.get(str(original)) != sha(original):
            return False
        before, after = read(original), read(profile)
        matching_identity(source, before, after)
        return bool(before['hair_skin_materials'] and not before['hair_materials']
                    and not after['hair_skin_materials'] and after['hair_materials'] == ['rf_hair_empty']
                    and after['empty_hair_slot']['policy'] == 'all_source_skin_transferred_to_face'
                    and part['source_skin_triangles_moved'] > 0
                    and part['source_skin_vertices_max_displacement_cm'] <= 1e-4
                    and part['masked_placeholder_triangles'] == 1)
    if method['mode'] == 'proven_invisible_native_slot':
        proof = read(prepared / 'invisible-source-slot-proof.json')
        return (proof == method['proof'] and not proof['unproven'] and
                not proof['visible_source_removed'] and not proof['source_skin_changed'])
    return False


def head_record(row, export, folder, motion, skin):
    native = row['native_player_id']
    payload = struct.pack('<2I', skin, 2)
    for role, kind in [('face', 'face_tablet'), ('hair', 'hair_parts_color_tablet')]:
        image = folder / (kind + '.png')
        Texture(folder / FACE / f'{native}_{kind}.uexp').decode().save(image)
        payload += part(export / f'{native}_{role}.gltf', image, motion)
    return payload


def replace_models(bank, updates):
    sync_bank(bank, {})  # Validate ordering, body slot, offsets, magic and pose count.
    magic, count, frames = HEADER.unpack_from(bank)
    blocks = {}
    for i in range(count):
        key, offset, length, size = ENTRY.unpack_from(bank, HEADER.size + i * ENTRY.size)
        blocks[key] = bank[offset:offset+length], size
    for key, payload in updates.items():
        if not key or len(payload) < 8 or len(payload) > 8*1024**2:
            raise ValueError('Invalid Exhibition head')
        blocks[key] = zlib.compress(payload, 5), len(payload)
    if len(blocks) > 4096:
        raise ValueError('Exhibition model count exceeds the runtime limit')
    result = bytearray(HEADER.pack(magic, len(blocks), frames))
    offset = HEADER.size + len(blocks) * ENTRY.size
    for key, (blob, size) in sorted(blocks.items()):
        if not blob or len(blob) > 4*1024**2:
            raise ValueError('Compressed model exceeds the runtime limit')
        result += ENTRY.pack(key, offset, len(blob), size)
        offset += len(blob)
    if offset > 96*1024**2:
        raise ValueError('Model bank exceeds the runtime limit')
    for key, (blob, size) in sorted(blocks.items()):
        if key in updates and zlib.decompress(blob) != updates[key]:
            raise ValueError('Exhibition head did not roundtrip')
        result += blob
    sync_bank(result, {})
    return bytes(result)


def skin_record(row, appearance, skin):
    patched = bytearray(appearance)
    patched[37] = (patched[37] & 248) | skin
    return dict(base_id=row['base_id'], native_player_id=row['native_player_id'],
                fingerprint=row['fingerprint'], skin=skin, accepted_row_sha256=[
                    hashlib.sha256(data).hexdigest() for data in (appearance, patched)])


def preserve_sparse_hair(path):
    """Retain sparse detail in the two smallest nonterminal hair levels."""
    tex = Texture(path)
    if tex.format != 'PF_B8G8R8A8':
        raise ValueError('Expected uncompressed mobile hair')
    data = [tex.payload(i) for i in range(len(tex.mips))]
    for i, m in enumerate(tex.mips):
        # FL27 atlases can be rectangular (128 x 64). Only repair the
        # last two nonterminal levels, backed by an exact 2:1 parent.
        if not i or max(m.width, m.height) not in (4, 8):
            continue
        visible = sum(v >= 85 for v in data[i-1][3::4])
        alpha = data[i][3::4]
        if not visible or max(alpha) >= 85:
            continue
        parent = tex.mips[i-1]
        if ((parent.width, parent.height) != (2*m.width, 2*m.height)
                or len(data[i-1]) != m.width*m.height*16 or not max(alpha)):
            raise ValueError('No usable higher resolution hair reference')
        count = max(1, (visible + 2)//4)
        pixels = sorted(range(len(alpha)), key=lambda k: -alpha[k])[:count]
        data[i] = restore_coverage(data[i], pixels)
        for suffix, output in tex.replace(data).items():
            path.with_suffix('.'+suffix).write_bytes(output)
        check = Texture(path)
        if any(check.payload(j) != raw for j, raw in enumerate(data)):
            raise ValueError('Unexpected hair mip changes')
    return protect_texture(path)


def restore_coverage(data, pixels):
    updated = bytearray(data)
    for pixel in pixels:
        offset = 4 * pixel + 3
        if not 0 < updated[offset] < 85:
            raise ValueError('Not a discarded nonempty hair texel')
        updated[offset] = 86
    return bytes(updated)


def released_receipts(previous, heads, cache):
    """Advance source hashes only for heads bundled in the verified release."""
    result = dict(previous)
    for p in heads:
        if p['status'] != 'candidate':
            continue
        key = str(p['base_id'])
        receipt = read(cache / 'inputs-v2' / key / 'extraction.json')
        matching_identity(p, receipt)
        current = {Path(f['member']).name.lower(): f['sha256'] for f in receipt['files']
                   if Path(f['member']).name.lower() in PARTS}
        if current != p['source']:
            raise ValueError('Source receipt changed after verification')
        result[key] = receipt
    return result


def check_runtime(config):
    path = Path(config['nro'])
    with path.open('rb') as stream:
        header = stream.read(20)
    if header[16:] != b'NRO0' or sha(path) != config['nro_sha256']:
        raise ValueError('Wrong runtime binary')
    return path


def build_release(config, work):
    from types import SimpleNamespace
    from prepare_loose_cpk import read_manifest
    from realface_skin_batch import unique

    work = work.resolve()
    if work.exists():
        raise ValueError('A new output directory is required')
    runtime = check_runtime(config)
    source, cache = Path(config['source']), Path(config['cache'])
    registry = read(config['registry'])
    manifest = read_manifest(source)
    asset = source / 'FootballNX.assets'
    cpk = source / 'LooseCpk/dt200_mobile_all.cpk'
    if (sha(asset), sha(cpk), manifest['build_id']) != (
            config['source_assets_sha256'], config['dt200_sha256'], config['build_id']):
        raise ValueError('Wrong roster or preview version')
    palette = {int(k): v for k, v in config['palette'].items()}
    raw = member_payload(cpk, MEMBER)
    apps = {struct.unpack_from('<I', raw, i)[0]: raw[i:i+60] for i in range(0, len(raw), 60)}
    if len(apps)*60 != len(raw):
        raise ValueError('Invalid appearance table')
    verified = [p for f in config['verified'] for p in read(f)
                if p['status'] in ('validated', 'validated_cached')]
    unique(verified, 'base_id')
    unique(verified, 'native_player_id')
    planned = unique([p for p in read(config['plan'])['players'] if p['status']=='source_ready'], 'base_id')
    member_paths = Path(config['baseline'])
    hashes = dict(load_hashes(config['repak'], member_paths))
    if sha(member_paths) != config['baseline_sha256']:
        raise ValueError('Wrong previous RealFace package')
    base = work / 'previous'
    command([config['repak'], 'unpack', member_paths, '-o', base], work/'unpack.log')
    material = base / BASE / (NEW_PARENT+'.uasset')
    if sha(material) != hashes[material.relative_to(base).as_posix()]:
        raise ValueError('Unexpected smooth face material')
    template = material.read_bytes()
    motion = list(poses(SimpleNamespace(mobile_elf=Path(config['mobile_elf']),
                                        demo_cpk=Path(config['demo_cpk']))))
    audit, replacements, updates, profiles = [], {}, {}, []
    for p in verified:
        b, n = p['base_id'], p['native_player_id']
        source_row = planned[b]
        folder = work / 'review' / str(b)
        record = dict(base_id=b, native_player_id=n, fingerprint=p['fingerprint'], name=p['name'],
                      status='held', source=source_row['parts'], sider=source_row['sider'])
        audit.append(record)
        try:
            stats, geometry, face = checked_assets(p, source_row, cache, folder, template)
            key = n & 0xf007ffff
            if key not in apps or key != n:
                raise ValueError('Missing unambiguous appearance key')
            current = effective_body_skin(apps[n][37] & 7)
            with Image.open(Path(p['folder']) / 'opaque-atlas.png') as image:
                evidence = neck_policy(image, face, geometry, palette, current,
                                       b in config['protected_base_ids'])
            skin = evidence['skin']
            profile = skin_record(p, apps[n], skin)
            export = folder / 'gltf'
            for role in ('face', 'hair'):
                command([config['umodel'], '-export', '-gltf', '-game=ue4.22',
                         '-path='+str(folder/'PesMobile/Content'), '-out='+str(export),
                         f'{n}_{role}'], folder/(role+'.log'))
            head = head_record(p, export/'Assets/character/RealFace', folder, motion, skin)
        except (ValueError, FileNotFoundError) as error:
            record['reason'] = str(error)
            continue
        record.update(stats, status='candidate', skin=skin, previous=current,
                      replaces=FACE+f'{n}_face.uasset' in hashes)
        write(folder/'neck.json', evidence)
        profiles.append(profile)
        updates[n] = head
        for name in asset_names(n):
            replacements[name] = folder / name
        print(f"Ready {b} slot {n} skin {current} -> {skin}", flush=True)
    write(work/'heads.json', audit)
    if not profiles:
        raise ValueError('No validated heads')
    policy = dict(schema_version=1, build_id=manifest['build_id'], players=profiles,
                  source_assets_sha256=config['source_assets_sha256'])
    write(work/'policy.json', policy)
    staged = work/'paired'
    stage(source, staged, registry, policy, assets=asset)
    output = staged/'update'
    model = 'exhibitionpreview/models.bin'
    paired = output/'FootballNX.assets'
    _, files = read_archive(paired)
    files[model] = replace_models(files[model], updates)
    result = pack_entries(files, work/'FootballNX.assets')
    (work/'FootballNX.assets').replace(paired)
    del files
    shutil.copyfile(runtime, output/'pes21_nx.nro')
    if sha(output/'pes21_nx.nro') != config['nro_sha256'] or sha(paired) != result['sha256']:
        raise ValueError('Staged runtime or paired models changed')
    pak = output/'PesMobile/Content/Paks'/member_paths.name
    pak.parent.mkdir(parents=True)
    paths = {name: base/name for name in hashes}
    paths.update(replacements)
    response = work/'response.txt'
    response.write_text('\n'.join(f'"{paths[k]}" "../../../{k}"' for k in sorted(paths))+'\n',
                        encoding='utf-8')
    command([config['unrealpak'], pak, '-Create='+str(response), '-compress'], work/'pak.log')
    command([config['unrealpak'], pak, '-Test'], work/'test.log')
    hashes.update({key: sha(path) for key, path in replacements.items()})
    if load_hashes(config['repak'], pak) != hashes:
        raise ValueError('Final PAK contents differ')
    if 'previous' in config:
        write(work/'receipts.json', released_receipts(read(config['previous']), audit, cache))
    write(work/'verified.json', dict(players=len(updates), pak_members=len(hashes), pak_sha256=sha(pak),
                                    assets_sha256=result['sha256'], nro_sha256=config['nro_sha256'],
                                    hardware_tested=False))


def load_hashes(repak, path):
    import subprocess
    output = subprocess.check_output([repak, 'hash-list', path], text=True)
    members = {}
    for line in output.splitlines():
        digest, key = line.split(' ', 1)
        if (key in members or not key.startswith((BASE, FACE)) or '..' in key or
                '\\' in key or len(digest) != 64):
            raise ValueError('Unexpected entry in face archive')
        members[key] = digest
    return members


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('config', type=Path)
    parser.add_argument('work', type=Path)
    args = parser.parse_args()
    build_release(read(args.config), args.work)
