"""Index installed FL27 faces, including active Sider overrides. Local data only."""
import argparse
from collections import Counter
import csv
import hashlib
import json
from pathlib import Path
import re

from realface_batch_inventory import source_index

ROOT = 'Asset/model/character/face/real'
PARTS = {'face.fpk', 'face_bsm_alp.ftex', 'hair_parts_bsm_alp.ftex', 'eye_sclera_bsm.ftex'}


def sider_roots(sider):
    ini = sider / 'sider.ini'
    if not ini.is_file():
        return []
    text = ini.read_text(encoding='utf-8-sig')
    if re.search(r'(?im)^\s*livecpk\.enabled\s*=\s*0\b', text):
        return []
    roots = []
    for rel in re.findall(r'(?im)^\s*cpk\.root\s*=\s*"([^"]+)"', text):
        path = (sider / rel.replace('\\', '/')).resolve() / ROOT
        if path.is_dir():
            roots.append(path)
    return roots


def overlay(members, archives, roots, ids):
    # Sider searches roots in registration order. Override individual files.
    for root in reversed(roots):
        for folder in root.iterdir():
            if not folder.name.isdigit() or int(folder.name) not in ids:
                continue
            pid = int(folder.name)
            files = members.setdefault(pid, {})
            keys = {name.casefold(): name for name in files}
            for path in sorted(folder.rglob('*')):
                if not path.is_file() or path.suffix.lower() not in ('.ftex', '.fpk'):
                    continue
                name = ROOT + '/' + path.relative_to(root).as_posix()
                key = keys.get(name.casefold(), name)
                st = path.stat()
                archives.append(dict(path=str(path), size=st.st_size, mtime_ns=st.st_mtime_ns, members=1))
                files[key] = dict(archive=str(path), offset=0, size=st.st_size,
                                  extracted_size=st.st_size, sider=True)


def digest(member):
    if member['size'] != member['extracted_size'] or not 0 < member['size'] <= 64 * 1024**2:
        raise ValueError('Unsupported source size or compression')
    with Path(member['archive']).open('rb') as f:
        f.seek(member['offset'])
        data = f.read(member['size'])
    if len(data) != member['size']:
        raise ValueError('Truncated source')
    return hashlib.sha256(data).hexdigest()


def inventory(root, players):
    with players.open(encoding='utf-8-sig', newline='') as stream:
        ids = {int(row['fl27_player_id']) for row in csv.DictReader(stream)}
    paths = [p for p in sorted((root / 'download').glob('01_smkdb_fa*.cpk'))
             if p.stat().st_size > 100000]
    if not paths:
        raise ValueError('FL27 face archives missing')
    _, members, archives = source_index(paths)
    members = {pid: files for pid, files in members.items() if pid in ids}
    overlay(members, archives, sider_roots(root / 'SiderAddons'), ids)
    counts = Counter()
    for pid in sorted(ids):
        files = members.get(pid, {})
        parts = Counter(Path(name).name.lower() for name in files)
        status = 'missing' if not files else 'partial'
        if parts['face.fpk'] and parts['face_bsm_alp.ftex']:
            status = 'ambiguous' if any(parts[k] > 1 for k in PARTS) else 'complete'
        counts[status] += 1
        for name, item in files.items():
            if Path(name).name.lower() in PARTS:
                item['sha256'] = digest(item)
        if any(item.get('sider') for item in files.values()):
            counts['sider'] += 1
    for entry in archives:
        st = Path(entry['path']).stat()
        if (st.st_size, st.st_mtime_ns) != (entry['size'], entry['mtime_ns']):
            raise ValueError('Source changed during scan')
    return dict(archives=archives, members=members, counts=counts,
                roster_sha256=hashlib.sha256(players.read_bytes()).hexdigest())


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('players', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    result = inventory(args.root, args.players)
    print(result['counts'])
    args.output.write_text(json.dumps(result), encoding='utf-8')
