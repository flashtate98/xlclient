#!/usr/bin/env python3
"""What Retail plays for every ability of one class: each visual (with the caster conditions that pick it, such as a
druid form), its events, and each kit's models (file paths), animations and missiles; plus every model file to export.

Usage: python3 class_retail_fx.py <inventory page.html> <class> <retail_fx.pickle> <listfile.pkl> <out dir>
  Rows come from the inventory page (its Retail match, or MATCH below for spells Retail renamed or removed).
  Writes <class>_retail_fx.txt (by spell) and <class>_models_to_export.txt.
"""
import json, pickle, re, struct, sys
from collections import defaultdict

EVENTS = {1: 'Precast', 2: 'Precast end', 3: 'Cast', 4: 'Travel', 5: 'Travel end', 6: 'Impact', 7: 'Aura', 8: 'Aura end',
          9: 'Area trigger', 10: 'Area trigger end', 11: 'Channel', 12: 'Channel end', 13: 'One shot'}
TARGET = {1: 'caster', 2: 'target', 3: 'dest', 4: 'missile dest', 5: 'area'}

# Our spells Retail renamed, or removed (then the closest Retail spell: Jan 1, 2027, agreed with the user)
MATCH = {
    'Druid': {
        'Bash': 5211, 'Soothe Animal': 2908, 'Remove Curse': 2782, 'Tree of Life': 33891, 'Swift Flight Form': 40120,
        'Dire Bear Form': 5487, 'Swipe (Bear)': 213771, 'Swipe (Cat)': 106785, 'Mangle (Bear)': 33917,
        'Cure Poison': 88423, 'Abolish Poison': 88423,
        'Lacerate': 77758,          # removed: Thrash (Bear), Retail's bear bleed
        'Mangle (Cat)': 5221,       # removed from cats: Shred, its main claw attack
        'Savage Roar': 62071,       # the buff: 52610 (the finisher) has no look in Retail or here
        'Starfire': 194153,         # the Starfire players cast now (its precast; PHASES_FROM keeps the tested rest)
    },
    # Found Jan 2, 2027 by comparing each spell with Retail's other spells of its name in its class family: the modern
    # versions (Retail's new Heroic Strike, Commanding Shout's revamp) and the throw that carries the look.
    'Warrior': {
        'Heroic Strike': 1269383, 'Shattering Throw': 64382, 'Commanding Shout': 225998,
    },
}
# Our spell that carries the look, where the inventory's has none (a finisher and its buff, a throw and its effect)
OURS = {'Druid': {'Savage Roar': 62071}, 'Warrior': {'Shattering Throw': 64382}}
# A pass limited to these spells of a class (the rest already ported)
ONLY = {'Warrior': {'Heroic Strike', 'Shattering Throw', 'Commanding Shout'}}
# Sounds only (class_sound_pass, sounds_inventory): the Retail spell to hear where it differs from the one whose look
# we took (Jan 2, 2027). Our Starfire looks like 21668's (tested), but the Starfire players cast now is 194153: a lunar
# precast loop with swells 1 s and 2 s into the cast.
SOUND_MATCH = {'Druid': {'Starfire': 194153}}
# Removed spells whose NPC namesakes may still carry the classic look: searched by name, best candidates shown
NPC_LOOKS = {'Druid': ['Faerie Fire', 'Faerie Fire (Feral)', 'Insect Swarm']}


def fl(v):
    return struct.unpack('<f', struct.pack('<I', v & 0xFFFFFFFF))[0] if isinstance(v, int) else (v or 0.0)


def main(page, cls, pickle_path, listfile_path, out):
    h = open(page, encoding='utf8').read()
    D = json.loads(re.search(r'const D=(\[.*?\]);\n', h).group(1))
    d = pickle.load(open(pickle_path, 'rb'))
    lf = pickle.load(open(listfile_path, 'rb'))
    path = lambda f: lf.get(f, f'file {f}') if f else '-'
    models = defaultdict(set)      # path -> spells
    lines = []

    def kit_text(kit, spell, pad):
        for e in sorted(d['effects'].get(kit, []), key=lambda r: r['EffectType']):
            ty, v = e['EffectType'], e['Effect']
            if ty == 2:
                a = d['SpellVisualKitModelAttach'].get(v, {})
                en = d['SpellVisualEffectName'].get(a.get('SpellVisualEffectNameID'), {})
                p = path(en.get('ModelFileDataID'))
                models[p].add(spell)
                lines.append(f"{pad}model at attachment {a.get('AttachmentID')}: {p} (scale {fl(en.get('Scale')):.2f})")
            elif ty == 6:
                a = d['SpellVisualAnim'].get(v, {})
                lines.append(f"{pad}animation {a.get('InitialAnimID')} then {a.get('LoopAnimID')}"
                             + (f" (anim kit {a.get('AnimKitID')})" if a.get('AnimKitID') else ''))
            elif ty == 1:
                lines.append(f'{pad}procedural effect {v}')
            elif ty in (3, 4):
                lines.append(f'{pad}camera shake {v}')

    def spell_text(sid, label):
        vs = d['visuals'].get(sid, [])
        lines.append(f"  Retail {sid} {d['name'].get(sid)!r}{label}: {len(vs)} visual(s)")
        for x in vs:
            vis = x['SpellVisualID']
            v = d['SpellVisual'].get(vis, {})
            cond = f"player condition {x['CasterPlayerConditionID']}" if x['CasterPlayerConditionID'] else ''
            cond += (' / ' if cond else '') + (f"unit condition {x['CasterUnitConditionID']}" if x['CasterUnitConditionID'] else '')
            lines.append(f"    visual {vis}" + (f' ({cond})' if cond else ' (default)'))
            for ev in sorted(d['events'].get(vis, []), key=lambda r: (r['StartEvent'], r['TargetType'])):
                lines.append(f"      {EVENTS.get(ev['StartEvent'], ev['StartEvent'])} on {TARGET.get(ev['TargetType'], ev['TargetType'])}"
                             f"{' +%d ms' % ev['StartMinOffsetMs'] if ev.get('StartMinOffsetMs') else ''}: kit {ev['SpellVisualKitID']}")
                kit_text(ev['SpellVisualKitID'], label_name, '        ')
            for m in d['missiles'].get(v.get('SpellVisualMissileSetID') or -1, []):
                en = d['SpellVisualEffectName'].get(m.get('SpellVisualEffectNameID'), {})
                p = path(en.get('ModelFileDataID'))
                models[p].add(label_name)
                lines.append(f"      missile: {p}")

    match = MATCH.get(cls, {})
    for r in D:
        if r[0] != cls or r[13] == 'passive':
            continue
        label_name = r[2]
        sid = match.get(r[2]) or (int(r[9]) if str(r[9]).isdigit() else 0)
        lines.append(f"\n== {r[2]} (ours {r[3]}; {r[1]}; animation status {r[13]})")
        if r[15]:
            lines.append('  Retail looks: ' + '; '.join(f"{c[0]}{' [default]' if c[4] else ''}: {c[1] or '-'} / {c[2] or '-'}"
                                                  for c in r[15]))
        if sid:
            spell_text(sid, ' (our match)' if r[2] in match else '')
        elif r[2] in NPC_LOOKS.get(cls, []):
            npc = [s for s, n in d['name'].items() if n == r[2].replace(' (Feral)', '') and d['visuals'].get(s)]
            scored = sorted(npc, key=lambda s: -sum(len(d['events'].get(x['SpellVisualID'], [])) for x in d['visuals'][s]))[:3]
            lines.append(f"  removed from Retail; {len(npc)} NPC spells of that name, the fullest:")
            for s in scored:
                spell_text(s, ' (NPC)')
        else:
            lines.append('  no Retail spell')
    open(f'{out}/{cls.lower()}_retail_fx.txt', 'w').write('\n'.join(lines) + '\n')
    with open(f'{out}/{cls.lower()}_models_to_export.txt', 'w') as f:
        for p in sorted(models):
            f.write(f"{p}    | {', '.join(sorted(models[p]))}\n")
    print(len(lines), 'lines;', len(models), 'models')


if __name__ == '__main__':
    main(*sys.argv[1:6])
