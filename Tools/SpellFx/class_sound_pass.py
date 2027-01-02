#!/usr/bin/env python3
"""FlashWOW class sound pass: Retail's spell sounds on one class's kits (Jan 2, 2027; Druid first, after warrior_sounds).

Usage: python3 class_sound_pass.py <inventory page.html> <class> <DBFilesClient dir in> <out dir> <retail dir>
                                   <exported file list>...
  Reads Spell, SoundEntries, SpellVisual, SpellVisualKit, SpellVisualKitSounds (.dbc) and writes them. The retail dir is
  sounds_inventory's (retail_fx.pickle, SoundKit, SoundKitEntry, SoundKitAdvanced, listfile.pkl); each exported file
  list is wow.export's listing of what the user exported (files we have in SoundEntries already count too).

For each ability whose sounds the inventory marks Partly or Differs, with the Retail spell and look the effects pass
uses (class_retail_fx.MATCH, class_fx_pass.DEFAULT_LOOK):
- Each Retail event lands on our phase as in the effects pass (precast, cast, impact, caster impact, aura, aura end,
  channel). Its SoundKits become SoundEntries rows: an existing row holding the same files, or a new one (from 999833)
  with the files the user has, in the folder the user keeps each in (a row the user made holding all of a kit's files
  is reused; at most 10 a row; a row holds one folder, so a kit spread over two folders makes two). Volume:
  Retail's times 1.25, at most 1.0 (warrior_sounds). Loop flag 0x200 when Retail's kit loops (Flags 0x200, or a file
  named loop): a precast's hum, a channel's creaks.
- The phase's first undelayed, certain sound goes in the kit's own slot; the rest (a delay from the event's offset or
  SoundKitAdvanced, a chance under 100%, a second kit) are SpellVisualKitSounds rows. A phase where every Retail sound
  is delayed empties the slot (Thunder Clap). A phase Retail plays nothing in keeps ours.
- The caster's voice: unit sound types 34 (melee wind-up), 36 (charge), 38 (battle shout) as voice rows. Other types
  (24 on the bear's attacks: a creature's own voice) wait for voices read from the form the druid wears: listed, not
  placed. Voice rows already on a kit stay.
- A kit or visual other spells share is copied first (and the ranks repointed), as in the effects pass; visuals of the
  same spell (Typhoon's daze) count as its own. The same Retail kit on target and caster sounds on the target only.
- Retail's missile sound becomes the visual's missile sound.
"""
import json, os, re, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from warrior_sounds import Dbc
from class_retail_fx import MATCH, SOUND_MATCH, OURS, ONLY
from class_fx_pass import DEFAULT_LOOK, PHASE, FAMILY, SPELL_NAME, SPELL_FAMILY, SPELL_VISUAL, PHASES_FROM, phase_kits
import sounds_inventory as si

# Tuned in game, by spell and Retail's delay (Jan 2, 2027, by the user): our delay, and the row's name. Starfire's first
# swell opens the precast with the druid precast's flourish, 300 ms in rather than a second.
DELAY = {'Druid': {'Starfire': {1000: 300}}}
EXTRA_NAME = {'Druid': {('Starfire', 1000): 'Starfire: Retail Precast start sound'}}
FIRST_SOUND = 999833
VOLUME_SCALE = 1.25
VOICE = {34: 3, 36: 2, 38: 1}
KIT_SOUND, VIS_MISSILE_SOUND = 15, 11
MAX_FILES = 10


def fbits(x):
    return struct.unpack('<i', struct.pack('<f', x))[0]


def fl(v):
    return struct.unpack('<f', struct.pack('<I', v & 0xFFFFFFFF))[0] if isinstance(v, int) else float(v or 0.0)


def text(d, off):
    return bytes(d.strings[off:d.strings.index(0, off)]).decode('latin1')


def main(page, cls, src, out, retail_dir, *exported):
    h = open(page, encoding='utf8').read()
    D = json.loads(re.search(r'const D=(\[.*?\]);\n', h).group(1))
    SFX = json.loads(re.search(r'const SFX=(\[.*?\]);\n', h).group(1))
    R = si.Retail(retail_dir)
    t = lambda n: Dbc(os.path.join(src, n + '.dbc'))
    spells, se, vis, kits, extras = t('Spell'), t('SoundEntries'), t('SpellVisual'), t('SpellVisualKit'), t('SpellVisualKitSounds')

    have, folder_of = set(), {}
    for r in se.rows:
        for i in range(3, 13):
            if r[i]:
                have.add(si.stem(text(se, r[i])))
                folder_of.setdefault(si.stem(text(se, r[i])), text(se, r[23]))    # where the user keeps it
    for listing in exported:
        for line in open(listing, encoding='utf8', errors='replace'):
            if line.strip().lower().endswith('.ogg'):
                have.add(si.stem(line.strip().replace('\\', '/')))
    by_files = {}
    for r in se.rows:
        files = frozenset(si.stem(text(se, r[i])) for i in range(3, 13) if r[i])
        if files:
            by_files.setdefault(files, r[0])

    ids = {'sound': FIRST_SOUND, 'kit': max(kits.byid) + 1, 'extra': max(extras.byid) + 1,
           'visual': max(i for i in vis.byid if i < 999000) + 1}

    def next_id(kind, table):
        while ids[kind] in table.byid:
            ids[kind] += 1
        ids[kind] += 1
        return ids[kind] - 1

    made, log, waiting, missing = {}, [], {}, set()

    def sound_rows(skid):
        """SoundEntries rows for one Retail SoundKit: [(id, loop)], one per folder; [] if the user has none of it."""
        kit = R.kits.get(skid, {})
        files = [R.listfile.get(f, '') for f in R.entries.get(skid, [])]
        for p in files:
            if p and si.stem(p) not in have:
                missing.add(p)
        files = [p for p in files if p and si.stem(p) in have]
        loop = bool(kit.get('Flags', 0) & 0x200) or any('loop' in si.stem(p) for p in files)
        stems_all = frozenset(si.stem(p) for p in files)
        holders = [(len(k), v) for k, v in by_files.items() if stems_all and stems_all <= k and len(k) <= MAX_FILES]
        if holders:     # one of the user's rows already plays all of them: that row
            return [(min(holders)[1], loop)]
        folders = {}
        for p in files:
            folder = folder_of.get(si.stem(p)) or '\\'.join(w.capitalize() for w in p.rsplit('/', 1)[0].split('/'))
            folders.setdefault(folder, []).append(p)
        rows = []
        for folder, group in folders.items():
            group = group[:MAX_FILES]
            stems = frozenset(si.stem(p) for p in group)
            holders = [(len(k), v) for k, v in by_files.items() if stems <= k and len(k) <= MAX_FILES]
            if holders:
                rows.append((min(holders)[1], loop))
                continue
            key = (skid, folder)
            if key not in made:
                sid = next_id('sound', se)
                row = [0] * 30
                name = f'{cls}_{si.stem(group[0]).rstrip("0123456789_")}'
                row[0], row[1], row[2] = sid, 1, se.string(name)
                for i, p in enumerate(group):
                    row[3 + i], row[13 + i] = se.string(p.rsplit('/', 1)[1]), 1
                row[23] = se.string(folder)
                row[24] = fbits(min(1.0, round(fl(kit.get('VolumeFloat', 0)) * VOLUME_SCALE, 2)) or 0.8)
                row[25] = 0x200 if loop else 0
                row[26], row[27], row[28] = fbits(8.0), fbits(45.0), 2
                se.add(row)
                by_files[stems] = sid
                made[key] = sid
            rows.append((made[key], loop))
        return rows

    users = {}
    for v in vis.rows:
        for c in (1, 2, 3, 4, 5, 6, 14, 15):
            if v[c] > 0:
                users.setdefault(v[c], set()).add(v[0])
    extras_of = {}
    for e in extras.rows:
        extras_of.setdefault(e[2], []).append(e)

    def own_kit(v, col, family=()):
        """The visual's kit in this phase, its own: copied (with its extra rows) if other spells share it, new if none."""
        kid = v[col]
        if kid > 0 and users.get(kid, set()) <= {v[0]} | set(family):
            return kits.byid[kid]
        base = kits.byid.get(kid) if kid > 0 else None
        kit = list(base) if base else [0, -1, -1] + [0] * 12 + [0, 0, -1, -1, -1, -1] + [0] * 16 + [0]
        kit[0] = next_id('kit', kits)
        kits.add(kit)
        for e in extras_of.get(kid, []) if base else []:
            row = [next_id('extra', extras), e[1], kit[0]] + e[3:]
            extras.add(row)
            extras_of.setdefault(kit[0], []).append(row)
        users.setdefault(kit[0], set()).add(v[0])
        v[col] = kit[0]
        return kit

    def add_extra(name, kid, sound, delay, voice, chance):
        row = [next_id('extra', extras), extras.string(name), kid, sound, 0, delay, 0, 0, voice, chance]
        extras.add(row)
        extras_of.setdefault(kid, []).append(row)

    match, looks = MATCH.get(cls, {}), DEFAULT_LOOK.get(cls, {})
    for r, sfx in zip(D, SFX):
        if r[0] != cls or r[13] == 'passive' or sfx[2] not in ('partial', 'differs') or \
                (cls in ONLY and r[2] not in ONLY[cls]):
            continue
        rsid = SOUND_MATCH.get(cls, {}).get(r[2]) or match.get(r[2]) or (int(r[9]) if str(r[9]).isdigit() else 0)
        xs = R.d['visuals'].get(rsid, [])
        plain = [x for x in xs if x['SpellVisualID'] == looks[r[2]]] if r[2] in looks else \
            [x for x in xs if not x['CasterPlayerConditionID'] and not x['CasterUnitConditionID']] or xs
        if not plain:
            continue
        rvis = sorted(plain, key=lambda x: (-x.get('Priority', 0), x['SpellVisualID']))[0]['SpellVisualID']
        sid = OURS.get(cls, {}).get(r[2]) or int(r[3])
        old_vid = spells.byid[sid][SPELL_VISUAL]
        if old_vid not in vis.byid:
            continue
        ranks = [s for s in spells.rows if text(spells, s[SPELL_NAME]) == r[2] and s[SPELL_FAMILY] == FAMILY[cls]
                 and s[SPELL_VISUAL] == old_vid]
        if spells.byid[sid] not in ranks:     # a talent's spell may carry no class family (Mangle's)
            ranks.append(spells.byid[sid])
        family = {s[SPELL_VISUAL] for s in spells.rows if text(spells, s[SPELL_NAME]) == r[2]
                  and s[SPELL_FAMILY] == FAMILY[cls]} | {old_vid}    # Typhoon's daze visual is its own too
        others = [s for s in spells.rows if s[SPELL_VISUAL] == old_vid and s not in ranks]
        v = vis.byid[old_vid]
        if others:       # the visual is shared: this spell gets its own copy
            v = list(v)
            v[0] = next_id('visual', vis)
            vis.add(v)
            for c in (1, 2, 3, 4, 5, 6, 14, 15):
                if v[c] > 0:
                    users.setdefault(v[c], set()).add(v[0])
            for s in ranks:
                s[SPELL_VISUAL] = v[0]

        phases, kits_in = {}, {}
        events = sorted(R.d['events'].get(rvis, []), key=lambda e: (e['StartEvent'], e['TargetType']))
        # phases the effects pass takes from elsewhere (class_fx_pass.PHASES_FROM) sound from there too; a kit's own
        # event (its delay and target) is kept
        for col, other in PHASES_FROM.get(cls, {}).get(r[2], {}).items():
            swap = set(phase_kits(R.d, other, col))
            src = other[1] if isinstance(other, tuple) else None
            if src is None:
                oxs = R.d['visuals'].get(other, [])
                oplain = [x for x in oxs if not x['CasterPlayerConditionID'] and not x['CasterUnitConditionID']] or oxs
                src = oplain[0]['SpellVisualID'] if oplain else 0
            swapped = [e for e in R.d['events'].get(src, []) if e['SpellVisualKitID'] in swap]
            if not any(x['EffectType'] in (5, 10) for e in swapped for x in R.d['effects'].get(e['SpellVisualKitID'], [])):
                continue    # no sound there (Starfire's old cast): the look's own spell keeps the phase's sound
            events = [e for e in events if PHASE.get((e['StartEvent'], e['TargetType'] == 1)) != col] + swapped
        for ev in events:
            col = PHASE.get((ev['StartEvent'], ev['TargetType'] == 1))
            if col:
                kits_in.setdefault(col, set()).add(ev['SpellVisualKitID'])
        for ev in events:
            col = PHASE.get((ev['StartEvent'], ev['TargetType'] == 1))
            if not col:
                continue
            # the same kit on the target and the caster (Retail's way for spells that can hit yourself) sounds on the
            # target only: a claw's hit twice, once on the druid, otherwise
            if col == 14 and ev['SpellVisualKitID'] in kits_in.get(3, ()):
                continue
            for e in R.d['effects'].get(ev['SpellVisualKitID'], []):
                if e['EffectType'] == 5:
                    adv = R.advanced.get(R.kits.get(e['Effect'], {}).get('SoundKitAdvancedID') or -1, {})
                    chance = fl(adv.get('ChanceToPlay')) if adv.get('ChanceToPlay') else 1.0
                    retail_delay = (ev.get('StartMinOffsetMs') or 0) + (adv.get('DelayMin') or 0)
                    delay = DELAY.get(cls, {}).get(r[2], {}).get(retail_delay, retail_delay)
                    for row_id, loop in sound_rows(e['Effect']):
                        phases.setdefault(col, {'sounds': [], 'voices': []})['sounds'].append(
                            (row_id, delay, round(chance * 100) if 0 < chance < 1 else 0, loop, retail_delay))
                elif e['EffectType'] == 10:
                    if e['Effect'] in VOICE:
                        phases.setdefault(col, {'sounds': [], 'voices': []})['voices'].append(VOICE[e['Effect']])
                    else:
                        waiting.setdefault(r[2], set()).add(e['Effect'])
        done = []
        for col, got in sorted(phases.items()):
            sounds, voices = got['sounds'], got['voices']
            if not sounds and not voices:
                continue
            kit = own_kit(v, col, family)
            have_voice = {e[8] for e in extras_of.get(kit[0], []) if e[8]}
            if sounds:
                first = next((s for s in sounds if not s[1] and not s[2]), None)
                kit[KIT_SOUND] = first[0] if first else 0
                for s in sounds:
                    if s is not first:
                        add_extra(EXTRA_NAME.get(cls, {}).get((r[2], s[4]), f'{r[2]}: Retail sound'), kit[0], s[0], s[1], 0, s[2])
            for voice in voices:
                if voice not in have_voice:
                    add_extra(f'Voice {voice}: {r[2]}', kit[0], 0, 0, voice, 0)
            done.append(f'{col}:{kit[KIT_SOUND]}+{len(sounds) - (1 if sounds and kit[KIT_SOUND] else 0)}')
        rv = R.d['SpellVisual'].get(rvis, {})
        for m in R.d['missiles'].get(rv.get('SpellVisualMissileSetID') or -1, [])[:1]:
            rows = sound_rows(m['SoundEntriesID']) if m.get('SoundEntriesID') else []
            if rows:
                v[VIS_MISSILE_SOUND] = rows[0][0]
                done.append(f'missile:{rows[0][0]}')
        log.append(f"{r[2]}: Retail {rsid}, visual {v[0]}; " + (' '.join(done) or 'nothing to place'))

    os.makedirs(out, exist_ok=True)
    for n, d in (('Spell', spells), ('SoundEntries', se), ('SpellVisual', vis), ('SpellVisualKit', kits),
                 ('SpellVisualKitSounds', extras)):
        d.write(os.path.join(out, n + '.dbc'))
    return log, waiting, missing, made


if __name__ == '__main__':
    log, waiting, missing, made = main(*sys.argv[1:])
    print('\n'.join(log))
    print(f'\n{len(made)} new sound rows')
    print('voices waiting on the form (unit sound types):', {k: sorted(v) for k, v in waiting.items()})
    print('Retail files the user does not have (left out):', len(missing))
