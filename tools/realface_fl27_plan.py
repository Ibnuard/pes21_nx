"""Build a migration queue from a verified FL27 roster and the local face index."""
import csv
from collections import Counter
from pathlib import Path
from argparse import ArgumentParser

from pes21_player_migration import identity_fingerprint
from realface_batch_inventory import read, source_index, write
from realface_pipeline import sha
from realface_source_identity import match_base_fingerprint
from realface_fl27_inventory import PARTS, ROOT


def identity(pid, native, mapping, registry, cards, players, bio):
    base = mapping.get('base_id')
    if not base or pid != base or mapping.get('applied_native_id') != native:
        return None
    row = registry.get(base)
    if not row or row['native_player_id'] != native or pid not in players:
        return None
    card = cards.get(row['source_card_id'])
    if not card or card['BaseId'] != base or identity_fingerprint(card) != row['fingerprint']:
        return None
    owner = dict(base_id=base, name=card['Name'], country=card['Country'],
                 height=card['Height'], age=card['Age'], foot=int(card['Foot']),
                 position=card['Position'], fingerprint=row['fingerprint'])
    return match_base_fingerprint(owner, players[pid], bio.get(pid))


def selected_members(pid, members):
    prefix = f'{ROOT}/{pid}/'.lower()
    selected = {}
    for name, value in members.items():
        path = name.lower()
        if not path.startswith(prefix):
            raise ValueError('Source does not belong to player')
        rel = path[len(prefix):]
        if rel == '#win/face.fpk' or (rel.startswith('sourceimages/#windx11/') and
                                      rel.count('/') == 2 and rel.endswith('.ftex')):
            if path in selected:
                raise ValueError('Duplicate face component')
            selected[path] = (name, value)
    return dict(selected.values())


def changes(parts, prior, owner):
    if not prior:
        return ['untracked']
    if any(prior.get(k) != owner[k] for k in ('base_id', 'native_player_id', 'fingerprint')):
        return ['owner_changed']
    before = {Path(x['member']).name.lower(): x['sha256'] for x in prior['files']
              if Path(x['member']).name.lower() in PARTS}
    return sorted(part for part in PARTS if before.get(part) != parts.get(part))


def receipt_index(roots):
    """Read explicitly ordered legacy caches. Newer released records win."""
    result = {}
    for root in roots:
        for path in sorted(root.glob('*/extraction.json')):
            row = read(path)
            key = str(row['base_id'])
            if key != path.parent.name:
                raise ValueError('Receipt directory does not match player')
            result.setdefault(key, row)
    return result


def plan(index, transfer, db, registry, cards, previous):
    if index['roster_sha256'] != sha(transfer / 'players.csv'):
        raise ValueError('FL27 roster changed')
    mapping = read(transfer / 'identity-map.json')
    registry = {p['ef_base_id']: p for p in read(registry)['players'] if p['status'] == 'active'}
    cards = {p['Id']: p for p in read(cards)['players']}
    bio = {}
    players, _, db_info = source_index([db], bio)
    result, seen, native_seen = [], set(), set()
    with (transfer / 'players.csv').open(encoding='utf-8-sig', newline='') as f:
        for raw in csv.DictReader(f):
            key = raw['fl27_player_id']
            pid, native = int(key), int(raw['native_id'])
            if pid in seen or native in native_seen:
                raise ValueError('Duplicate slot in player list')
            seen.add(pid)
            native_seen.add(native)
            p = dict(fl27_id=pid, native_player_id=native, name=raw['name'],
                     base_id=mapping[key].get('base_id'), ovr=int(raw['fl27_ovr']))
            result.append(p)
            files = index['members'].get(key, index['members'].get(pid, {}))
            selected = selected_members(pid, files)
            parts = {Path(k).name.lower(): v['sha256'] for k, v in selected.items()
                     if Path(k).name.lower() in PARTS}
            p.update(sider=any(v.get('sider') for v in selected.values()), parts=parts)
            if not {'face.fpk', 'face_bsm_alp.ftex'} <= parts.keys():
                p.update(status='partial' if files else 'missing')
                continue
            evidence = identity(pid, native, mapping[key], registry, cards, players, bio)
            if not evidence:
                p.update(status='identity_review')
                continue
            p.update(fingerprint=registry[pid]['fingerprint'], source_identity_evidence=evidence,
                     registry=registry[pid], source_members=selected)
            delta = changes(parts, previous.get(key, previous.get(pid)), p)
            p.update(changes=delta, status='source_ready' if delta else 'unchanged')
    return dict(archives=index['archives'] + db_info, players=result,
                counts=dict(Counter(p['status'] for p in result)))


if __name__ == '__main__':
    parser = ArgumentParser(description=__doc__)
    for arg in ('index', 'transfer', 'db', 'registry', 'cards', 'previous', 'output'):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    queue = plan(read(args.index), args.transfer, args.db, args.registry, args.cards, read(args.previous))
    write(args.output, queue)
    print(queue['counts'])
