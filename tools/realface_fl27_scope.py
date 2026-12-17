"""Restrict FL27 refreshes to the actual FNX squads plus out-of-league stars."""
import argparse
from collections import Counter
from pathlib import Path
import re

from realface_batch_inventory import read, write
from realface_fl27_convert import choose


DIVISIONS = ('english_league', 'spanish_league', 'serie_a', 'ligue_1')
# These two leagues share selector categories with other countries in this build.
MIXED = {
    'other_asia_clubs': {17873: 'AL HILAL SFC', 18961: 'AL NASSR FC'},
    'north_america_clubs': {5738: 'INTER MIAMI CF'},
}


def selected_clubs(catalog):
    categories = {c['key']: set(c['team_ids']) for c in catalog['categories']}
    names = {t['team_id']: t['display_name'] for t in catalog['teams']}
    clubs = set()
    for key in DIVISIONS:
        if not categories.get(key):
            raise ValueError(f'Missing division {key}')
        clubs.update(categories[key])
    for key, expected in MIXED.items():
        for team, name in expected.items():
            if team not in categories.get(key, ()) or names.get(team) != name:
                raise ValueError(f'Review mixed-category membership for {name}')
            clubs.add(team)
    return clubs


def roster_pool(text, build_id, clubs):
    if f'#define PES21_PLAYER_MIGRATION_BUILD_ID "{build_id}"' not in text:
        raise ValueError('Different roster build')
    squads = {}
    for key, block in re.findall(r'exhibition_migration_team_(\d+)_players\[\]\s*=\s*\{([^}]+)\}', text):
        team = int(key)
        if team not in clubs:
            continue
        values = [v.strip() for v in block.split(',') if v.strip()]
        if team in squads or any(not re.fullmatch(r'\d+u', v) for v in values):
            raise ValueError(f'Ambiguous roster for {team}')
        players = [int(v[:-1]) for v in values]
        if len(players) < 11 or not all(players) or len(set(players)) != len(players):
            raise ValueError(f'Invalid roster for {team}')
        squads[team] = players
    if set(squads) != clubs:
        raise ValueError('Missing squad')
    return {p for team in squads.values() for p in team}


def restrict(plan, pool, star_ovr=83):
    if not pool or not 1 <= star_ovr <= 99:
        raise ValueError('Invalid roster or star threshold')
    rows = []
    selected = []
    seen = set()
    for row in plan['players']:
        native = row['native_player_id']
        if native not in pool and row['ovr'] < star_ovr:
            continue
        if native in seen:
            raise ValueError('Duplicate native slot')
        seen.add(native)
        rows.append(row)
        if (row['status'] == 'source_ready' and 'owner_changed' not in row['changes']
                and native and native & 0xf007ffff == native):
            selected.append(row['base_id'])
    if selected:
        # Detect ambiguous BaseIds even when the second row is outside the scope.
        choose(plan, selected)
    counts = dict(Counter(p['status'] for p in rows))
    return dict(plan, players=rows, counts=counts,
                scope=dict(star_ovr=star_ovr, squad_players=len(pool),
                           unmatched=sorted(pool - seen), stars=len(seen - pool))), selected


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('plan', 'selector', 'baseline', 'output'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--star-ovr', type=int, default=83)
    args = parser.parse_args()
    teams = selected_clubs(read(args.selector / 'catalog.json'))
    include = args.selector / 'exhibition_rosters_migration_canary_generated.inc'
    players = roster_pool(include.read_text(encoding='utf-8'), read(args.baseline)['build_id'], teams)
    result, ids = restrict(read(args.plan), players, args.star_ovr)
    args.output.mkdir(parents=True, exist_ok=False)
    write(args.output / 'plan.json', result)
    write(args.output / 'ids.json', ids)
    print(len(teams), 'clubs', len(ids), 'eligible', result['counts'], result['scope'])
