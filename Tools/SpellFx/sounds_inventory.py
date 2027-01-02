#!/usr/bin/env python3
"""Spell sounds for the inventory page (SpellAnimationInventory.html): for every row, what our visual plays now (by
phase: each kit's SoundEntries sound, its extra SpellVisualKitSounds rows, the missile's sound) and what its Retail
spell plays (by event and target: each kit's SoundKits and caster voice lines, the missile's SoundKit), with each
sound's files. Writes `const SFX=...` and `const SFXDONE=...` into the page (in place).

Usage: python3 sounds_inventory.py <page.html> <our dbc folder> <retail folder>
  our dbc folder: Spell, SpellVisual, SpellVisualKit, SoundEntries, SpellVisualKitSounds (.dbc, patch-z's)
  retail folder:  retail_fx.pickle (fx-tools' cache of Retail's spell visual tables), SoundKit.db2, SoundKitEntry.db2,
                  SoundKitAdvanced.db2, the dbd folder with their definitions, listfile.pkl ({FileDataID: path})
"""
import json, os, pickle, re, struct, sys
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from dbc import Dbc, SPELL_VISUAL
from class_retail_fx import MATCH, SOUND_MATCH, OURS
from class_fx_pass import DEFAULT_LOOK

EVENTS = {1: 'Precast', 2: 'Precast end', 3: 'Cast', 4: 'Travel', 5: 'Travel end', 6: 'Impact', 7: 'Aura', 8: 'Aura end',
          9: 'Area', 10: 'Area end', 11: 'Channel', 12: 'Channel end', 13: 'One shot'}
TARGET = {1: 'caster', 2: 'target', 3: 'ground', 4: 'missile end', 5: 'area'}
OLD_PHASE = {1: 'Precast', 2: 'Cast', 3: 'Impact', 4: 'State', 5: 'State done', 6: 'Channel', 14: 'Caster impact',
             15: 'Target impact', 23: 'Instant area', 24: 'Impact area', 25: 'Persistent area'}
# SpellVisualKitSounds.dbc's Voice (Effect_C.cpp): the caster's own line instead of a SoundEntries row.
VOICE = {1: 'battle shout', 2: 'charge', 3: 'melee wind-up', 4: 'caster wind-up', 5: 'caster release', 6: 'taunt',
         7: 'exertion', 8: 'critical exertion'}
# Retail's unit sound types (SpellVisualKitEffect type 10: a line of the caster's own voice) that match one of our
# voice lines on the same spells (Jan 1: 38 on seven warrior shouts, 36 on Charge), in CreatureSoundData's order of its
# voice slots (34 the wind-up: Hamstring, Thunder Clap, Colossus Smash). The rest are shown by number.
UNIT_SOUND = {38: 'battle shout', 36: 'charge', 34: 'melee wind-up'}
# Spells whose sounds have been ported, by class|name: what was done.
SFXDONE = {
    'Warrior|Bladestorm': 'Retail sounds, Jan 1',
    'Warrior|Hamstring': 'Retail sounds, Jan 1',
    'Warrior|Heroic Throw': 'Retail sounds, Jan 1',
    'Warrior|Overpower': 'Retail sounds, Jan 1',
    'Warrior|Rend': 'Retail sounds, Jan 1',
    'Warrior|Sweeping Strikes': 'Retail sounds, Jan 1',
    'Warrior|Battle Shout': 'Retail sounds, Jan 1',
    'Warrior|Berserker Rage': 'Retail sounds, Jan 1',
    'Warrior|Challenging Shout': 'Retail sounds, Jan 1',
    'Warrior|Cleave': 'Retail sounds, Jan 1',
    'Warrior|Death Wish': 'Retail sounds, Jan 1',
    'Warrior|Enraged Regeneration': 'Retail sounds, Jan 1',
    'Warrior|Pummel': 'Retail sounds, Jan 1',
    'Warrior|Recklessness': 'Retail sounds, Jan 1',
    'Warrior|Slam': 'Retail sounds, Jan 1',
    'Warrior|Victory Rush': 'Retail sounds, Jan 1',
    'Warrior|Whirlwind': 'Retail sounds, Jan 1',
    'Warrior|Devastate': 'Retail sounds, Jan 1',
    'Warrior|Disarm': 'Retail sounds, Jan 1',
    'Warrior|Revenge': 'Retail sounds, Jan 1',
    'Warrior|Shockwave': 'Retail sounds, Jan 1',
    'Warrior|Intercept': 'Retail sounds, Jan 1',
    'Warrior|Thunder Clap': 'Retail timing and voice, Jan 1',
    'Warrior|Heroic Strike': 'Retail 1269383 sounds, Jan 2',
    'Warrior|Shattering Throw': 'Retail sounds, Jan 2',
    'Warrior|Commanding Shout': 'Retail 225998 sounds, Jan 2',
    'Druid|Savage Roar': 'Retail sounds, Jan 2',
    'Druid|Cyclone': 'Retail sounds, Jan 2',
    'Druid|Entangling Roots': 'Retail sounds, Jan 2',
    'Druid|Force of Nature': 'Retail sounds, Jan 2',
    'Druid|Hibernate': 'Retail sounds, Jan 2',
    'Druid|Hurricane': 'Retail sounds, Jan 2',
    'Druid|Innervate': 'Retail sounds, Jan 2',
    'Druid|Moonkin Aura': 'Retail sounds, Jan 2',
    'Druid|Moonkin Form': 'Retail sounds, Jan 2',
    "Druid|Nature's Grasp": 'Retail sounds, Jan 2',
    'Druid|Soothe Animal': 'Retail sounds, Jan 2',
    'Druid|Starfire': 'Retail sounds, Jan 2',
    'Druid|Teleport': 'Retail sounds, Jan 2',
    'Druid|Thorns': 'Retail sounds, Jan 2',
    'Druid|Typhoon': 'Retail sounds, Jan 2',
    'Druid|Wrath': 'Retail sounds, Jan 2',
    'Druid|Bash': 'Retail sounds, Jan 2',
    'Druid|Berserk': 'Retail sounds, Jan 2',
    'Druid|Claw': 'Retail sounds, Jan 2',
    'Druid|Demoralizing Roar': 'Retail sounds, Jan 2',
    'Druid|Ferocious Bite': 'Retail sounds, Jan 2',
    'Druid|Flight Form': 'Retail sounds, Jan 2',
    'Druid|Frenzied Regeneration': 'Retail sounds, Jan 2',
    'Druid|Lacerate': 'Retail sounds, Jan 2',
    'Druid|Mangle': 'Retail sounds, Jan 2',
    'Druid|Mangle (Cat)': 'Retail sounds, Jan 2',
    'Druid|Pounce': 'Retail sounds, Jan 2',
    'Druid|Rake': 'Retail sounds, Jan 2',
    'Druid|Ravage': 'Retail sounds, Jan 2',
    'Druid|Shred': 'Retail sounds, Jan 2',
    'Druid|Swipe (Bear)': 'Retail sounds, Jan 2',
    'Druid|Swipe (Cat)': 'Retail sounds, Jan 2',
    "Druid|Tiger's Fury": 'Retail sounds, Jan 2',
    'Druid|Abolish Poison': 'Retail sounds, Jan 2',
    'Druid|Cure Poison': 'Retail sounds, Jan 2',
    'Druid|Healing Touch': 'Retail sounds, Jan 2',
    'Druid|Mark of the Wild': 'Retail sounds, Jan 2',
    'Druid|Rebirth': 'Retail sounds, Jan 2',
    'Druid|Regrowth': 'Retail sounds, Jan 2',
    'Druid|Remove Curse': 'Retail sounds, Jan 2',
    'Druid|Tranquility': 'Retail sounds, Jan 2',
    'Druid|Tree of Life': 'Retail sounds, Jan 2',
    'Druid|Wild Growth': 'Retail sounds, Jan 2',
}
MAX_FILES = 3


def fl(v):
    return struct.unpack('<f', struct.pack('<I', v & 0xFFFFFFFF))[0] if isinstance(v, int) else (v or 0.0)


def short(p):
    return p.replace('\\', '/').rsplit('/', 1)[-1]


def stem(name):
    """A file's name without folder or extension: Retail's .ogg of a sound is our .wav of the same name."""
    return short(name).lower().rsplit('.', 1)[0]


def files_text(names):
    names = [n for n in names if n]
    if not names:
        return 'no files'
    shown = ', '.join(names[:MAX_FILES])
    return shown + (f' +{len(names) - MAX_FILES} more' if len(names) > MAX_FILES else '')


class Ours:
    def __init__(self, folder):
        t = lambda n: Dbc(os.path.join(folder, n + '.dbc'))
        self.spells, self.visuals, self.kits = t('Spell'), t('SpellVisual'), t('SpellVisualKit')
        self.sounds = t('SoundEntries')
        self.extra = defaultdict(list)
        path = os.path.join(folder, 'SpellVisualKitSounds.dbc')
        if os.path.exists(path):
            x = Dbc(path)
            for r in x.by_id.values():
                # ID, Name, SpellVisualKitID, SoundEntriesID, Flags, DelayMs, FadeInMs, FadeOutMs, Voice, ChancePercent
                self.extra[r[2]].append({'sound': r[3], 'delay': r[5], 'voice': r[8], 'chance': r[9], 'name': x.s(r[1])})

    def name(self, sid):
        r = self.spells.by_id.get(sid)
        return self.spells.s(r[136]) if r else ''

    def sound(self, sid):
        r = self.sounds.by_id.get(sid)
        if not r:
            return f'sound {sid} (not in SoundEntries)'
        name = self.sounds.s(r[2]) or f'sound {sid}'
        names = [short(self.sounds.s(r[i])) for i in range(3, 13)]
        self.files.update(stem(n) for n in names if n)
        return f'{name} ({sid}): ' + files_text(names)

    def kit(self, kid):
        k = self.kits.by_id.get(kid)
        if not k:
            return []
        out = [self.sound(k[15])] if k[15] > 0 else []
        for e in self.extra.get(kid, []):
            if e['voice']:
                self.voices.add(VOICE.get(e['voice'], str(e['voice'])))
            what = f"voice: {VOICE.get(e['voice'], e['voice'])}" if e['voice'] else self.sound(e['sound'])
            notes = [f"+{e['delay']} ms" if e['delay'] else '', f"{e['chance']}%" if 0 < e['chance'] < 100 else '']
            notes = ', '.join(n for n in notes if n)
            out.append(what + (f' [{notes}]' if notes else '') + ' (extra)')
        return out

    def spell(self, sid):
        self.files, self.voices = set(), set()
        r = self.spells.by_id.get(sid)
        v = self.visuals.by_id.get(r[SPELL_VISUAL[0]]) if r and r[SPELL_VISUAL[0]] else None
        if not v:
            return []
        rows = []
        for col, phase in OLD_PHASE.items():
            items = self.kit(v[col]) if v[col] > 0 else []
            if items:
                rows.append([phase, ' | '.join(items)])
        if v[11] > 0:
            rows.append(['Missile', self.sound(v[11])])
        if v[12] > 0:
            rows.append(['Animation sound event', self.sound(v[12])])
        return rows


class Retail:
    def __init__(self, folder):
        sys.path.insert(0, folder)
        from wdc5 import Wdc5
        t = lambda n: Wdc5(os.path.join(folder, n + '.db2'), os.path.join(folder, 'dbd', n + '.dbd')).rows
        self.d = pickle.load(open(os.path.join(folder, 'retail_fx.pickle'), 'rb'))
        self.listfile = pickle.load(open(os.path.join(folder, 'listfile.pkl'), 'rb'))
        self.kits = {r['ID']: r for r in t('SoundKit')}
        self.entries = defaultdict(list)
        for r in t('SoundKitEntry'):
            self.entries[r['SoundKitID']].append(r['FileDataID'])
        self.advanced = {r['ID']: r for r in t('SoundKitAdvanced')}

    def sound(self, kid):
        k = self.kits.get(kid)
        names = [short(self.listfile.get(f, f'file {f}')) for f in self.entries.get(kid, [])]
        self.kit_files.append({stem(n) for n in names})
        text = f'SoundKit {kid}: ' + files_text(names)
        notes = []
        if k:
            volume = fl(k['VolumeFloat'])
            if volume and abs(volume - 1.0) > 0.01:
                notes.append(f'volume {volume:.2f}')
            a = self.advanced.get(k.get('SoundKitAdvancedID') or -1)
            if a:
                chance = fl(a.get('ChanceToPlay', 0))
                if 0 < chance < 0.999:
                    notes.append(f'{round(chance * 100)}%')
                if a.get('DelayMin') or a.get('DelayMax'):
                    lo, hi = a.get('DelayMin', 0), a.get('DelayMax', 0)
                    notes.append(f'+{lo} ms' if lo == hi else f'+{lo}-{hi} ms')
        return text + (f" [{', '.join(notes)}]" if notes else '')

    def spell(self, sid, pick=None):
        self.kit_files, self.voices = [], set()
        d = self.d
        xs = d['visuals'].get(sid, [])
        if not xs:
            return []
        plain = [x for x in xs if not x['CasterPlayerConditionID'] and not x['CasterUnitConditionID']] or xs
        if pick:    # the look the effects pass chose (class_fx_pass.DEFAULT_LOOK)
            plain = [x for x in xs if x['SpellVisualID'] == pick] or plain
        vis = sorted(plain, key=lambda r: (-r.get('Priority', 0), r['SpellVisualID']))[0]['SpellVisualID']
        v = d['SpellVisual'].get(vis, {})
        merged = {}
        for ev in sorted(d['events'].get(vis, []), key=lambda r: (r['StartEvent'], r['TargetType'])):
            items = []
            for e in d['effects'].get(ev['SpellVisualKitID'], []):
                if e['EffectType'] == 5:
                    items.append(self.sound(e['Effect']))
                elif e['EffectType'] == 10:
                    known = UNIT_SOUND.get(e['Effect'])
                    self.voices.add(known or f"type {e['Effect']}")
                    items.append(f"voice: {known} (unit sound type {e['Effect']})" if known else
                                 f"the caster's own voice (unit sound type {e['Effect']})")
            if items:
                label = f"{EVENTS.get(ev['StartEvent'], ev['StartEvent'])} · {TARGET.get(ev['TargetType'], ev['TargetType'])}"
                if ev.get('StartMinOffsetMs'):
                    label += f" +{ev['StartMinOffsetMs']} ms"
                merged.setdefault(label, [])
                merged[label] += [i for i in items if i not in merged[label]]
        for m in d['missiles'].get(v.get('SpellVisualMissileSetID') or -1, []):
            if m.get('SoundEntriesID'):
                merged.setdefault('Missile', []).append(self.sound(m['SoundEntriesID']))
        if v.get('AnimEventSoundID'):
            merged['Animation sound event'] = [self.sound(v['AnimEventSoundID'])]
        return [[k, ' | '.join(vs)] for k, vs in merged.items()]


def status(ours, retail, has_retail):
    """How our sounds stand against Retail's: 'match' (every Retail sound's files are among ours, and its known voice
    lines too), 'partial' (some are), 'differs' (none are), 'noretail' (Retail plays nothing there, or no match)."""
    kits = [k for k in retail.kit_files if k]
    if not has_retail or not kits:
        return 'noretail'
    have = sum(1 for k in kits if k & ours.files)
    voices = {v for v in retail.voices if not v.startswith('type ')}
    voiced = all(v in ours.voices for v in voices)
    if have == len(kits) and voiced:
        return 'match'
    return 'partial' if have or (voices and voices & ours.voices) else 'differs'


def main():
    page, ours_dir, retail_dir = sys.argv[1:4]
    h = open(page, encoding='utf8').read()
    D = json.loads(re.search(r'const D=(\[.*?\]);\n', h).group(1))
    ours, retail = Ours(ours_dir), Retail(retail_dir)
    SFX = []
    for r in D:
        mine = ours.spell(OURS.get(r[0], {}).get(r[2]) or int(r[3])) if str(r[3]).isdigit() else []
        # A row listed under a spell with no visual of its own (Bloodthirst's heal, 23880): the Retail-matched ID when
        # our Spell.dbc has it under the same name (Bloodthirst, 23881).
        if not mine and str(r[9]).isdigit() and r[9] and ours.name(int(r[9])) and \
                ours.name(int(r[9])) == ours.name(int(r[3]) if str(r[3]).isdigit() else 0):
            mine = ours.spell(int(r[9]))
        # Retail's match, or the effects pass's for spells Retail renamed or removed (class_retail_fx.MATCH)
        rsid = SOUND_MATCH.get(r[0], {}).get(r[2]) or MATCH.get(r[0], {}).get(r[2]) or \
            (int(r[9]) if str(r[9]).isdigit() and r[9] else 0)
        theirs = retail.spell(rsid, DEFAULT_LOOK.get(r[0], {}).get(r[2])) if rsid else []
        SFX.append([mine, theirs, status(ours, retail, bool(theirs))])
    blob = 'const SFX=' + json.dumps(SFX, separators=(',', ':')) + ';\nconst SFXDONE=' + json.dumps(SFXDONE, separators=(',', ':')) + ';\n'
    if 'const SFX=' in h:
        h = re.sub(r'const SFX=.*?;\nconst SFXDONE=.*?;\n', lambda m: blob, h, count=1, flags=re.S)
    else:
        h = h.replace('<script>\n', '<script>\n' + blob, 1)
    open(page, 'w', encoding='utf8').write(h)
    from collections import Counter
    print(len(SFX), 'rows;', sum(1 for s in SFX if s[1]), 'with Retail sounds;', sum(1 for s in SFX if s[0]), 'with ours;',
          len(blob) // 1024, 'KB;', dict(Counter(s[2] for s in SFX)))
    return D, SFX


if __name__ == '__main__':
    D, SFX = main()
    for i, r in enumerate(D):
        if r[0] == 'Warrior' and r[13] != 'passive':
            print(f"{r[2]:24} {SFX[i][2]}")
