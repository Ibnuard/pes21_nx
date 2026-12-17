"""Resume an explicit local FL27 cohort through the dense, mobile and UE4 gates."""
from argparse import ArgumentParser
from collections import Counter
from pathlib import Path

from realface_batch import key_of, prepare_player, reference_hashes
from realface_batch_inventory import read, write
from realface_batch_release import cook, verify
from realface_budget_experiment import prepare_one
from realface_fl27_release import load_hashes
from realface_league_mobile import PreparationProcess
from realface_pipeline import sha
from realface_surface_patch import FACE

HERE = Path(__file__).resolve().parent


def select_batch(plan, packed, stock, min_ovr=None):
    """Refresh existing pack owners. Optionally expand to uncovered slots."""
    if min_ovr is not None and not 1 <= min_ovr <= 99:
        raise ValueError('Invalid minimum OVR')
    result = []
    for row in plan['players']:
        native = row['native_player_id']
        if (row['status'] != 'source_ready' or 'owner_changed' in row['changes']
                or not native or native & 0xf007ffff != native):
            continue
        if native in packed or (min_ovr is not None and native not in stock and row['ovr'] >= min_ovr):
            result.append(row['base_id'])
    return result


def choose(plan, bases):
    if not bases or len(bases) != len(set(bases)):
        raise ValueError('Expected distinct selected BaseIds')
    chosen = [row for row in plan['players'] if row.get('base_id') in bases]
    if len(chosen) != len(bases) or {p['base_id'] for p in chosen} != set(bases):
        raise ValueError('Incomplete or ambiguous selection')
    for p in chosen:
        native = p['native_player_id']
        if (p['status'] != 'source_ready' or p['base_id'] != p['fl27_id'] or
                'owner_changed' in p['changes'] or not native or native & 0xf007ffff != native):
            raise ValueError(f"Unresolved identity or native lookup for {p['base_id']}")
    return chosen


def prepare(config, plan, player, references, worker):
    archives = {m['archive'] for m in player['source_members'].values()}
    current = [a for a in plan['archives'] if a['path'] in archives]
    if {a['path'] for a in current} != archives:
        raise ValueError('Invalid source archive binding')
    # Only the player's geometry and textures plus the common iris template.
    dense = prepare_player(config, {'archives': current}, player, references, set())
    if not dense['status'].startswith('prepared'):
        return dense
    profile = Path(dense['folder']) / 'ue-profile.json'
    doc = read(profile)
    paths = [profile] + [Path(doc[k]) for k in
                         ('face_texture', 'hair_texture', 'face_fbx', 'hair_fbx', 'native_eye_texture')]
    row = dict(dense, fingerprint=player['fingerprint'], profile=str(profile),
               input_hashes={str(path): sha(path) for path in paths})
    result = prepare_one(config, row, worker)
    # Redistribute vertices within the same cap. Keep all geometry gates.
    for skin, locked in ((3000, True), (2800, False), (2600, True)):
        if (result['status'] != 'held_geometry' or
                not result['reason'].startswith(('Hair silhouette', 'Card gaps',
                                                 'Experimental complete head cap exceeded'))):
            break
        allocation = dict(face_skin=skin, hair=5000-skin-276, hair_face_lock=locked)
        retry = dict(config, experimental_allocations={str(player['base_id']): allocation})
        result = prepare_one(retry, row, worker)
    return result


def run(config, plan, bases, work):
    players = choose(plan, bases)
    key = key_of([dict(base=p['base_id'], native=p['native_player_id'], fingerprint=p['fingerprint'],
                       members=p['source_members']) for p in players])
    if config.get('fl27_source_repair'):
        # A retry must not overwrite the original verification report.
        key = key_of(dict(source_batch=key, fl27_source_repair=True))
    batch = work.resolve() / key[:16]
    config = dict(config, work_dir=str(batch), cache_dir=str(batch / 'cache'),
                  experimental_head_cap=5000, experimental_hair_policy='cards',
                  experimental_allocations={}, import_chunk_size=24)
    references = reference_hashes(config)
    worker = PreparationProcess(config['blender'], HERE/'blender_realface_budget_worker.py')
    records = []
    try:
        for p in players:
            row = prepare(config, plan, p, references, worker)
            records.append(row)
            write(batch/'prepare-report.json', records)
            print(p['base_id'], row['status'], flush=True)
    finally:
        worker.close()
    if any(row['status'].startswith('prepared') for row in records):
        cook(config)
        results = verify(config, workers=1)
        print(Counter(row['status'] for row in results), flush=True)
    return batch


if __name__ == '__main__':
    parser = ArgumentParser(description=__doc__)
    for arg in ('config', 'plan', 'work'):
        parser.add_argument(arg, type=Path)
    parser.add_argument('base_ids', type=int, nargs='*')
    parser.add_argument('--repair-source', action='store_true',
                        help='Retry a reviewed cohort with bounded FL27 source repairs')
    parser.add_argument('--refresh', type=Path, help='Release config with pinned current PAK')
    parser.add_argument('--stock', type=Path, help='Native face IDs for optional expansion')
    parser.add_argument('--min-ovr', type=int)
    args = parser.parse_args()
    queue = read(args.plan)
    if args.refresh:
        if args.base_ids or (args.stock is None) != (args.min_ovr is None):
            parser.error('Use automatic refresh alone or with both --stock and --min-ovr')
        release = read(args.refresh)
        if sha(release['baseline']) != release['baseline_sha256']:
            parser.error('Current face archive changed')
        hashes = load_hashes(release['repak'], release['baseline'])
        packed = {int(k[len(FACE):-len('_face.uasset')]) for k in hashes
                  if k.startswith(FACE) and k.endswith('_face.uasset')}
        stock = set(read(args.stock)) if args.stock else set()
        args.base_ids = select_batch(queue, packed, stock, args.min_ovr)
        if not args.base_ids:
            parser.exit(message='No eligible FL27 changes\n')
    elif not args.base_ids or args.stock or args.min_ovr is not None:
        parser.error('Supply BaseIds or --refresh')
    config = read(args.config)
    if args.repair_source:
        config['fl27_source_repair'] = True
    print(run(config, queue, args.base_ids, args.work))
