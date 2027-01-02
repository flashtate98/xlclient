#!/usr/bin/env python3
"""FlashWOW class effects pass: Retail's models on one class's spells, read natively (Jan 1, 2027; Druid first).

Usage: python3 class_fx_pass.py <inventory page.html> <class> <DBFilesClient dir in> <out dir> <retail_fx.pickle> <listfile.pkl>
                                 [<retail dir: wdc5.py, Positioner, PositionerState, PositionerStateEntry .db2, dbd/>]
  Reads Spell, SpellVisual, SpellVisualKit, SpellVisualKitModelAttach, SpellVisualEffectName and SpellVisualKitSounds
  (.dbc) and writes them. A copied kit takes its extra sound rows with it (the Druid exertions went silent without).

For each ability on the inventory page (Retail's match, or class_retail_fx.MATCH for the renamed and removed):
- Retail's visual: the one no caster condition picks, or DEFAULT_LOOK's for spells whose every Retail look waits on a
  condition (PlayerCondition decoded for them). Any others are listed.
- Our spell gets a visual of its own, a copy of the one its ranks use now, and those ranks are pointed at it: no other
  spell (NPCs share many of these visuals) changes.
- Each Retail event lands on our phase: precast -> precast kit, cast -> cast kit, impact on the target (or missile
  destination) -> impact kit, impact on the caster -> caster impact kit, aura -> state kit, aura end -> state done,
  channel -> channel kit. Its kit is a copy of ours in that phase (our animation, sound and procs stay, for the
  animation and sound passes), with our models taken off and Retail's attached: one SpellVisualKitModelAttach row per
  Retail model, at Retail's attachment (-1 is placed in the world, as ours do) with its offset and rotation.
  A phase where Retail shows no model keeps ours as it is (Retail's models there often come with a condition, such as
  Barkskin's bark).
- The same Retail kit on the target and on the caster (Retail's way for spells that can hit yourself) plays on the
  target only: on the caster it would put a melee hit's blood on the druid. A kit on both ends of an aura plays once.
- Retail's attachment -1 is placed by a positioner (Positioner.db2: its first state's position entry). Its source is
  read (decoded Jan 1, 2027, checked on Wrath's hand glows, 22 and 21): source type 0 is the unit the kit plays on, value
  type 1 an attachment, the value which one. Between two attachments (Lacerate: 16 to 15, the chest's back and front)
  is the chest, 34; 37 and 38 (Retail's omni and directed spell hands) the right spell hand, 22, 3.3.5's directed hand.
  Without a positioner (or one we can't read), ours stays in the world, so: a name that
  says world, area or hand decides; else where Retail attaches the same model elsewhere (Rejuvenation's cast glow:
  the hands, as Regrowth's); else the rest of its name says where (casthand: both hands, statechest: chest, castbase: feet; castworld and area models stay put, an
  aura's model goes to the feet and an impact's to the chest).
- Retail's missile model replaces ours.
- A model 3.3.5 already has at the same scale reuses its SpellVisualEffectName row; the rest get new rows.
"""
import os, pickle, re, json, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from warrior_sounds import Dbc
from class_retail_fx import MATCH, OURS, ONLY

FIRST = {'visual': 991179, 'kit': 991210, 'effect': 991177, 'attach': 991819}
SKIP = {'Druid': {
    'Faerie Fire', 'Faerie Fire (Feral)', 'Insect Swarm',   # removed: their NPC namesakes show the 3.3.5 models we have
    'Pounce Bleed', 'Abolish Poison Effect',                 # a debuff or a tick, nothing of their own
}}
# Spells whose every Retail look waits on a condition: the one that fits us (PlayerCondition read Jan 1, 2027). 3.3.5
# casts none of these in Cat or Bear Form, so the forms' looks are not needed; combo point looks (Shred, Swipe) grow with
# the points, which other players' clients don't know, so the 0-point look.
DEFAULT_LOOK = {'Druid': {
    'Entangling Roots': 189136,     # not in Bear Form (38043 is Bear Form, 135575 Ancient of Lore)
    'Hurricane': 29875,             # without Glyph of the Storm
    'Moonfire': 32478,              # neither Cat nor Bear Form (others: Cat, Bear, Moonkin with Glyph of Stars)
    'Rejuvenation': 189317,         # with or without Soul of the Forest: the same visual
    'Shred': 52241, 'Mangle (Cat)': 52241, 'Swipe (Cat)': 189307,   # 0 combo points
}}
# Found in the Druid test (Jan 1, 2027): animations on the new kits, by spell and our phase column (start, loop).
# CastCurse (1290) is in no player model, so the client alternates its right and left hands; the cleanses' glow is on
# the right hand, so CastCurseRight. The retail cat and bear models have no DruidCatClaw (174), and the old kits
# they had Mangle (Bear) and (Cat) asking for the cat's claw. Retail's AnimKits (AnimKitSegment): the bear's Mangle
# (13186) plays DruidBearBash, in the retail bear model; Mangle (Cat) takes Shred's (14049), CombatUnarmed01.
ANIM = {'Druid': {
    ('Abolish Poison', 2): (-1, 1110), ('Cure Poison', 2): (-1, 1110), ('Remove Curse', 2): (-1, 1110),
    ('Mangle', 2): (-1, 179), ('Mangle (Bear)', 2): (-1, 179), ('Mangle (Cat)', 2): (-1, 850),
    ('Nourish', 1): (942, 944),     # DruSpellPrecastBoth into its channel, as Healing Touch
    # The modern Starfire (AnimKitSegment: kits 17855 and 10569): ChannelCastOmniUp held, as Tranquility, then SpellCastOmni
    ('Starfire', 1): (-1, 1448), ('Starfire', 2): (-1, 54),
}}
# Phases taken from another Retail spell's look, or straight from a Retail visual (our column -> spell, or ('visual', id)):
# the modern Starfire (194153) has a precast and a cast animation only. Its impact is visual 78356, which no spell lists
# (Retail plays it from the damage): kit 276867 and SoundKit 364014 follow Starfire's own (276860/276863, 364012/364013),
# with cfx_druid_lunarstrike_impactworld, found by the user in the video. The cast models stay 21668's, tested in game.
PHASES_FROM = {'Druid': {'Starfire': {2: 21668, 3: ('visual', 78356)}}}


def phase_kits(R, source, col):
    """Retail kits that land on our column, from a spell's condition-free look or from a visual itself."""
    if isinstance(source, tuple):
        vis = source[1]
    else:
        xs = R['visuals'].get(source, [])
        plain = [x for x in xs if not x['CasterPlayerConditionID'] and not x['CasterUnitConditionID']] or xs
        vis = plain[0]['SpellVisualID'] if plain else 0
    return [ev['SpellVisualKitID'] for ev in R['events'].get(vis, []) if PHASE.get((ev['StartEvent'], ev['TargetType'] == 1)) == col]
# Spells whose effect comes from a triggered spell of the same name with a visual of its own (Typhoon's daze and
# knockback): those ranks get a copy of that visual with the listed phases of the new one.
ALSO = {'Druid': {'Typhoon': {20202: (4,)}}}
# Retail event -> our SpellVisual column, by target: caster (1) or not
PHASE = {(1, True): 1, (1, False): 1, (3, True): 2, (3, False): 2, (6, False): 3, (6, True): 14,
         (7, True): 4, (7, False): 4, (8, True): 5, (8, False): 5, (11, True): 6, (11, False): 6}
KIT_MODEL_SLOTS = range(3, 15)
SPELL_NAME, SPELL_FAMILY, SPELL_VISUAL = 136, 208, 131
FAMILY = {'Druid': 7, 'Warrior': 4}


def fl(v):
    return struct.unpack('<f', struct.pack('<I', v & 0xFFFFFFFF))[0] if isinstance(v, int) else float(v or 0.0)


def fbits(x):
    return struct.unpack('<i', struct.pack('<f', x))[0]


def text(d, off):
    return bytes(d.strings[off:d.strings.index(0, off)]).decode('latin1')


POS = None


def load_positioners(folder):
    sys.path.insert(0, folder)
    from wdc5 import Wdc5
    t = lambda n: {r['ID']: r for r in Wdc5(os.path.join(folder, n + '.db2'), os.path.join(folder, 'dbd', n + '.dbd')).rows}
    return t('Positioner'), t('PositionerState'), t('PositionerStateEntry')


def main(page, cls, src, out, pickle_path, listfile_path, retail_dir=None):
    global POS
    if retail_dir:
        POS = load_positioners(retail_dir)
    h = open(page, encoding='utf8').read()
    D = json.loads(re.search(r'const D=(\[.*?\]);\n', h).group(1))
    R = pickle.load(open(pickle_path, 'rb'))
    lf = pickle.load(open(listfile_path, 'rb'))
    t = lambda n: Dbc(os.path.join(src, n + '.dbc'))
    spells, vis, kits, attach, names = (t('Spell'), t('SpellVisual'), t('SpellVisualKit'), t('SpellVisualKitModelAttach'),
                                        t('SpellVisualEffectName'))
    extras = t('SpellVisualKitSounds')
    extras_of = {}
    for e in extras.rows:
        extras_of.setdefault(e[2], []).append(e)
    assert vis.fc == 32 and kits.fc == 38 and attach.fc == 10 and names.fc == 7
    ids = dict(FIRST)
    ids['extra'] = max(extras.byid) + 1

    def next_id(kind, table):
        while ids[kind] in table.byid:
            ids[kind] += 1
        ids[kind] += 1
        return ids[kind] - 1

    stem = lambda p: p.replace('\\', '/').lower().rsplit('/', 1)[-1].rsplit('.', 1)[0]
    ours_by_stem, ours_path = {}, {}
    for r in names.rows:
        ours_by_stem.setdefault((stem(text(names, r[2])), round(fl(r[4]), 2)), r[0])
        ours_path.setdefault(stem(text(names, r[2])), text(names, r[2]))
    made_names = {}

    def effect_name(enid, attach_scale):
        en = R['SpellVisualEffectName'].get(enid, {})
        path = lf.get(en.get('ModelFileDataID'))
        if not path:
            return None
        scale = round(fl(en.get('Scale')) * (attach_scale or 1.0), 2) or 1.0
        key = (stem(path), scale)
        if key in ours_by_stem:
            return ours_by_stem[key]
        if key not in made_names:
            nid = next_id('effect', names)
            client = ours_path.get(stem(path)) or ('Spells\\' + path.replace('/', '\\').split('\\', 1)[1].rsplit('.', 1)[0] + '.mdx')
            names.add([nid, names.string(f'{cls} {stem(path)}'), names.string(client), 0, fbits(scale),
                       fbits(0.01), fbits(100.0)])
            made_names[key] = nid
        return made_names[key]

    from collections import Counter
    usual = {}
    for a in R['SpellVisualKitModelAttach'].values():
        if a.get('AttachmentID', -1) != -1:
            usual.setdefault(a.get('SpellVisualEffectNameID'), Counter())[a['AttachmentID']] += 1

    def positioned(pid):
        p = POS[0].get(pid) if POS else None
        s = POS[1].get(p['FirstStateID']) if p else None
        e = POS[2].get(s['PosEntryID']) if s else None
        if not e or e['SrcType'] != 0 or e['SrcValType'] != 1 or e['SrcVal'] < 0:
            return None
        if e['DstType'] == 0 and e['DstValType'] == 1 and {e['SrcVal'], e['DstVal']} == {15, 16}:
            return 34
        return 22 if e['SrcVal'] in (37, 38) else e['SrcVal']

    def where(att, en, col, hands, renid=None, pid=0):
        if att != -1:
            return att
        exact = positioned(pid)
        if exact is not None:
            return exact
        n = stem(text(names, names.byid[en][2]))
        if 'world' in n or 'area' in n:
            return 19 if col == 3 else -1   # an impact kit plays on the unit hit: at the destination point a unit
                                            # target's model floated, or was missing (Starfire)
        if 'hand' in n:
            hands[0] += 1
            return 22 if hands[0] % 2 else 21
        seen = usual.get(renid)
        if seen:
            best = seen.most_common(1)[0][0]
            if best in (21, 22):
                hands[0] += 1
                return 22 if hands[0] % 2 else 21
            return best
        for key, a in (('chest', 34), ('head', 20), ('base', 19)):
            if key in n:
                return a
        return 19 if col in (4, 5) else 34 if col in (3, 14) else -1

    log, conditional, done = [], [], []
    match = MATCH.get(cls, {})
    for r in D:
        if r[0] != cls or r[13] == 'passive' or r[2] in SKIP.get(cls, ()) or \
                (cls in ONLY and r[2] not in ONLY[cls]):
            continue
        rsid = match.get(r[2]) or (int(r[9]) if str(r[9]).isdigit() else 0)
        xs = R['visuals'].get(rsid, [])
        if not xs:
            continue
        plain = [x for x in xs if not x['CasterPlayerConditionID'] and not x['CasterUnitConditionID']]
        pick = DEFAULT_LOOK.get(cls, {}).get(r[2])
        if pick:
            plain = [x for x in xs if x['SpellVisualID'] == pick]
            assert plain, (r[2], pick)
        if not plain:
            conditional.append(f"{r[2]}: Retail {rsid}, {len(xs)} visuals, all by condition")
            continue
        rvis = plain[0]['SpellVisualID']
        if not rvis or not R['events'].get(rvis):
            log.append(f'{r[2]}: Retail {rsid} has no look without a condition, ours stays')
            continue
        sid = OURS.get(cls, {}).get(r[2]) or int(r[3])
        old_vid = spells.byid[sid][SPELL_VISUAL]
        if old_vid <= 0 or old_vid not in vis.byid:
            log.append(f'{r[2]}: our spell {sid} has no visual, skipped')
            continue
        ranks = [s for s in spells.rows if text(spells, s[SPELL_NAME]) == r[2] and s[SPELL_FAMILY] == FAMILY[cls]
                 and s[SPELL_VISUAL] == old_vid]
        if spells.byid[sid] not in ranks:
            ranks.append(spells.byid[sid])

        v = list(vis.byid[old_vid])
        new_vid = next_id('visual', vis)
        v[0] = new_vid
        phases = {}
        for ev in R['events'].get(rvis, []):
            col = PHASE.get((ev['StartEvent'], ev['TargetType'] == 1))
            if col and ev['SpellVisualKitID'] not in phases.get(col, []):
                phases.setdefault(col, []).append(ev['SpellVisualKitID'])
        for col, other in PHASES_FROM.get(cls, {}).get(r[2], {}).items():
            phases[col] = phase_kits(R, other, col)
            if not phases[col]:
                del phases[col]
        if 14 in phases:
            phases[14] = [k for k in phases[14] if k not in phases.get(3, [])]
            if not phases[14]:
                del phases[14]
        touched = []
        for col, rkits in sorted(phases.items()):
            rows, hands, placed = [], [0], set()
            for rk in rkits:
                for e in R['effects'].get(rk, []):
                    if e['EffectType'] != 2:
                        continue
                    a = R['SpellVisualKitModelAttach'].get(e['Effect'], {})
                    en = effect_name(a.get('SpellVisualEffectNameID'), fl(a.get('Scale')) if a.get('Scale') else 1.0)
                    if not en:
                        continue
                    at = where(a.get('AttachmentID', 19), en, col, hands, a.get('SpellVisualEffectNameID'), a.get('PositionerID'))
                    if (en, at) in placed:
                        continue
                    placed.add((en, at))
                    off = a.get('Offset') or (0, 0, 0)
                    rows.append([en, at] + [fbits(fl(x)) for x in off] + [fbits(fl(a.get(k))) for k in ('Yaw', 'Pitch', 'Roll')])
            if not rows:
                continue            # Retail shows no model here: ours stays
            base = kits.byid.get(v[col]) if v[col] > 0 else None
            kit = list(base) if base else [0, -1, -1] + [0] * 12 + [0, 0, -1, -1, -1, -1] + [0] * 16 + [0]
            kit[0] = next_id('kit', kits)
            for j in KIT_MODEL_SLOTS:
                kit[j] = 0
            kits.add(kit)
            for e in extras_of.get(base[0], []) if base else []:
                extras.add([next_id('extra', extras), e[1], kit[0]] + e[3:])
            for row in rows:
                attach.add([next_id('attach', attach), kit[0]] + row)
            v[col] = kit[0]
            touched.append(f'{col}:{len(rows)}')
        rv = R['SpellVisual'].get(rvis, {})
        for m in R['missiles'].get(rv.get('SpellVisualMissileSetID') or -1, [])[:1]:
            en = effect_name(m.get('SpellVisualEffectNameID'), 1.0)
            if en:
                v[7], v[8] = 1, en
                touched.append('missile')
        if not touched:
            log.append(f'{r[2]}: Retail {rsid} shows no model we lack, ours stays')
            continue
        for (name, c), anims in ANIM.get(cls, {}).items():
            if name == r[2] and v[c] in kits.byid and v[c] >= FIRST['kit']:
                kits.byid[v[c]][1], kits.byid[v[c]][2] = anims
                touched.append(f'anim {c}:{anims}')
        vis.add(v)
        for s in ranks:
            s[SPELL_VISUAL] = new_vid
        for other, cols in ALSO.get(cls, {}).get(r[2], {}).items():
            o = list(vis.byid[other])
            o[0] = next_id('visual', vis)
            for c in cols:
                o[c] = v[c]
            vis.add(o)
            moved = [s for s in spells.rows if text(spells, s[SPELL_NAME]) == r[2] and s[SPELL_FAMILY] == FAMILY[cls]
                     and s[SPELL_VISUAL] == other]
            for s in moved:
                s[SPELL_VISUAL] = o[0]
            touched.append(f'also visual {other} -> {o[0]} on {len(moved)} ranks')
        done.append(r[2])
        log.append(f"{r[2]}: Retail {rsid} visual {rvis}; our visual {old_vid} -> {new_vid} on {len(ranks)} ranks; "
                   f"phases {' '.join(touched) or 'none'}")

    os.makedirs(out, exist_ok=True)
    for n, d in (('Spell', spells), ('SpellVisual', vis), ('SpellVisualKit', kits),
                 ('SpellVisualKitModelAttach', attach), ('SpellVisualEffectName', names), ('SpellVisualKitSounds', extras)):
        d.write(os.path.join(out, n + '.dbc'))
    return log, conditional, done, len(made_names)


if __name__ == '__main__':
    log, conditional, done, made = main(*sys.argv[1:8])
    print('\n'.join(log))
    print(f'\n{len(done)} spells done, {made} new effect names; waiting on conditions:')
    print('\n'.join('  ' + c for c in conditional))
