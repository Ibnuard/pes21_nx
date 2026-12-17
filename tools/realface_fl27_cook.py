"""Consume completed FL27 conversions in resumable UE4 batches."""
import time
from pathlib import Path
import argparse
import shutil
from realface_batch_release import cook, verify
from realface_batch_inventory import read, write


def next_group(ordered, folder, completed, limit):
    candidates = []
    for base in ordered:
        if base in completed:
            continue
        path = folder / f'{base}.json'
        if not path.exists():
            continue
        record = read(path)
        if record['base_id'] != base:
            raise ValueError('Preparation receipt has the wrong BaseId')
        if record['status'] in ('prepared', 'prepared_cached'):
            candidates.append(record)
            if len(candidates) >= limit:
                break
    return candidates


def consume(config, ordered, target, size, watching=True):
    target = target.resolve()
    if not ordered or len(set(ordered)) != len(ordered) or not 1 <= size <= 96:
        raise ValueError('Invalid batch size or duplicate BaseId')
    completed = set()
    index = 0
    while not (target / 'pause-cook').exists():
        directory = target / f'c{index:03}'
        prepares = directory / 'prepare-report.json'
        if prepares.exists():
            records = read(prepares)
        else:
            if shutil.disk_usage(target).free < 20*1024**3:
                raise RuntimeError('Insufficient disk space for UE4')
            remaining = [base for base in ordered if base not in completed]
            records = next_group(remaining, target / 'records', completed, size)
            if len(records) < size and not all((target / 'records' / f'{k}.json').is_file()
                                               for k in remaining):
                if not watching:
                    return
                time.sleep(25)
                continue
            if not records:
                return
            write(prepares, records)
        keys = {p['base_id'] for p in records}
        if len(keys) != len(records) or keys & completed or not keys.issubset(ordered):
            raise ValueError('Wrong or repeated cook identity')
        cfg = dict(config, cache_dir=str(target/'cache'), work_dir=str(directory),
                   import_chunk_size=24)
        proof = directory/'verify-report.json'
        results = read(proof) if proof.is_file() else []
        if len(results) != len(records):
            print(f'Cook {index} count {len(records)}', flush=True)
            cook(cfg)
            results = verify(cfg, workers=1)
        if len(results) != len(records) or {r['base_id'] for r in results} != keys:
            raise ValueError('Incomplete cook verification')
        owners = {r['base_id']: r for r in records}
        for r in results:
            if any(r[k] != owners[r['base_id']][k] for k in ('native_player_id', 'cache_key', 'fingerprint')):
                raise ValueError('Cook verification owner or input changed')
        completed.update(keys)
        index += 1


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('config', 'ids', 'target'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--size', type=int, default=48)
    parser.add_argument('--once', action='store_true')
    args = parser.parse_args()
    consume(read(args.config), read(args.ids), args.target, args.size, not args.once)
