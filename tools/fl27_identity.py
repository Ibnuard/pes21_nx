"""Offline identity reconciliation for the full FL27 club snapshot."""
from __future__ import annotations

from collections import defaultdict
from dataclasses import dataclass

from pes21_player_migration import name_tokens, normalize_name
from sync_fl27_transfers import Biography, match_players


@dataclass(frozen=True)
class Resolution:
    status: str
    native_id: int | None = None
    base_id: int | None = None
    alternatives: tuple[int, ...] = ()


def short_name_match(left: list[str], right: list[str]) -> bool:
    if not left or not right or left[-1] != right[-1] or len(left[-1]) < 3:
        return False
    if len(left) == 1 or len(right) == 1:
        return True
    return len(left) == len(right) and all(
        a == b or (a[0] == b[0] and min(len(a), len(b)) == 1)
        for a, b in zip(left, right, strict=True))


def biography_match(pc: Biography, local: Biography, *, strict: bool) -> bool:
    if pc.keeper != local.keeper or abs(pc.age - local.age) > (4 if strict else 9):
        return False
    fields = (pc.nation == local.nation, pc.foot == local.foot,
              abs(pc.height - local.height) <= (3 if strict else 5))
    return all(fields) if strict else fields[0] and sum(fields) >= 2


def reconcile_identities(pc: dict[int, Biography], native: dict[int, Biography],
                         owners: dict[int, int], registered: dict[int, dict],
                         blocked_legacy: set[int], native_records: dict[int, bytes]) -> dict[int, Resolution]:
    # Only explicit registry/BaseId mappings are canonical. Old PC IDs can
    # nominate a legacy row for inspection but never become BaseIds by default.
    by_identity = defaultdict(set)
    for native_id, key in owners.items():
        by_identity[key & 0x3fffffff].add(native_id)
    keys_by_native = {}
    for base, row in registered.items():
        native_id = int(row["native_player_id"])
        if native_id in native and native_id not in owners:
            if normalize_name(native[native_id].name) == normalize_name(row["canonical_name"]):
                keys_by_native[native_id] = base
                by_identity[base].add(native_id)
    names, surnames = defaultdict(set), defaultdict(set)
    tokens = {}
    for nid, row in native.items():
        parts = name_tokens(row.name)
        if not parts:
            continue
        tokens[nid] = parts
        names[normalize_name(row.name)].add(nid)
        if len(parts[-1]) >= 3:
            surnames[parts[-1]].add(nid)
    initial, _ = match_players(pc, native, owners)
    result = {pid: Resolution("existing", nid, owners[nid] if owners[nid] < 0x80000000 else None)
              for pid, nid in initial.items()}
    taken = set(initial.values())
    pending = {}
    for pid, player in pc.items():
        if pid in result:
            continue
        normalized = normalize_name(player.name)
        parts = name_tokens(player.name)
        if not normalized or not parts:
            result[pid] = Resolution("invalid_source_name")
            continue
        strong = names[normalized]
        direct = set(by_identity[pid])
        if pid in native:
            direct.add(pid)
        compatible_short = {
            nid for nid in surnames[parts[-1]]
            if short_name_match(parts, tokens[nid]) and biography_match(player, native[nid], strict=True)}
        confirmed_direct = {
            nid for nid in direct if biography_match(player, native[nid], strict=False)
            and (nid in strong or short_name_match(parts, tokens.get(nid, [])))}
        precise_full_name = len(parts) >= 2 and all(len(part) >= 2 for part in parts)
        if precise_full_name or (len(parts) >= 2 and sum(map(len, parts)) >= 10):
            # A switch between two nationalities is common in FL27. An
            # independent ID, complete name and the other biography fields
            # can still establish identity without changing native country.
            confirmed_direct |= {nid for nid in strong & direct
                                 if player.keeper == native[nid].keeper and player.foot == native[nid].foot
                                 and abs(player.age - native[nid].age) <= 3
                                 and abs(player.height - native[nid].height) <= 4}
        full_match = {nid for nid in strong if biography_match(player, native[nid], strict=True)}
        if not full_match:
            drift = {nid for nid in strong & owners.keys() if biography_match(player, native[nid], strict=False)}
            if not drift and precise_full_name:
                drift = {nid for nid in strong
                         if player.keeper == native[nid].keeper and player.foot == native[nid].foot
                         and 0 <= player.age - native[nid].age <= 2 and player.height == native[nid].height}
            if len(drift) == 1:
                full_match = drift
        eligible = confirmed_direct or full_match or compatible_short
        current = eligible & owners.keys()
        verified_registry = eligible & keys_by_native.keys()
        # The current live owner beats legacy card variants of that person.
        canonical_direct = {nid for nid in current if owners[nid] == pid}
        choice = canonical_direct or current or verified_registry or {nid for nid in eligible if nid == pid} or eligible
        # Historical variants sometimes duplicate exactly the same player.
        # Reuse the old small ID if every other candidate is an unregistered
        # variant with identical name and biography.
        if len(choice) > 1 and not current and not verified_registry:
            smallest = min(choice)
            row = native_records[smallest]
            if all(native_records[nid][:8] + native_records[nid][12:] == row[:8] + row[12:]
                   for nid in choice - {smallest}):
                choice = {smallest}
        if len(choice) == 1:
            nid = next(iter(choice))
            if nid in taken:
                result[pid] = Resolution("duplicate_local_candidate", alternatives=(nid,))
            else:
                pending[pid] = nid
        elif choice:
            result[pid] = Resolution("ambiguous_identity", alternatives=tuple(sorted(choice)))
        else:
            # A similarly named professional with a plausible biography is
            # held instead of allocating a duplicate when a field disagrees.
            uncertain = {nid for nid in strong if nid in owners or nid in keys_by_native
                         if native[nid].keeper == player.keeper
                         and abs(native[nid].height - player.height) <= 7
                         and abs(native[nid].age - player.age) <= 7
                         and (native[nid].nation == player.nation or
                              (abs(native[nid].height - player.height) <= 4 and
                               abs(native[nid].age - player.age) <= 4))}
            uncertain |= {nid for nid in direct if short_name_match(parts, tokens.get(nid, []))
                          and native[nid].keeper == player.keeper and native[nid].nation == player.nation}
            result[pid] = (Resolution("identity_needs_review", alternatives=tuple(sorted(uncertain)))
                           if uncertain else Resolution("new_fl27"))
    by_native = defaultdict(list)
    for pid, native_id in pending.items():
        by_native[native_id].append(pid)
    for native_id, pc_ids in by_native.items():
        if len(pc_ids) != 1:
            exact = [pid for pid in pc_ids if owners.get(native_id) == pid]
            for pid in set(pc_ids) - set(exact):
                result[pid] = Resolution("duplicate_local_candidate", alternatives=(native_id,))
            if len(exact) != 1:
                continue
            pc_ids = exact
        pid = pc_ids[0]
        if native_id in owners:
            key = owners[native_id]
            result[pid] = Resolution("existing", native_id, key if key < 0x80000000 else None)
        elif native_id in keys_by_native:
            result[pid] = Resolution("registered_without_club", native_id, keys_by_native[native_id])
        elif native_id in blocked_legacy:
            # Link the archive finding for review. A fresh playable ID avoids
            # inheriting unverified art from an unregistered native slot.
            result[pid] = Resolution("legacy_fresh_slot", alternatives=(native_id,))
        else:
            result[pid] = Resolution("legacy_without_club", native_id)
    return result
