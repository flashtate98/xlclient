#!/usr/bin/env python3
"""FlashWOW Warrior sound pass: Retail 12.1.5's spell sounds on our Warrior kits (Jan 1, 2027).

Usage: python3 warrior_sounds.py <DBFilesClient dir in> <out dir>
  Reads Spell, SoundEntries, SpellVisual, SpellVisualKit, SpellVisualKitSounds (.dbc, patch-z's) and writes them.
  Spell.dbc changes only where a spell gets a visual of its own (Intercept, from Charge's).

How Retail's sounds land on ours (see sounds_inventory.py for the two sides):
- Each Retail SoundKit is one SoundEntries row with its files (new ones from 999819), or an existing row with the
  same files. Volume: Retail's times 1.25, at most 1.0, so Retail's common 0.63 lands on the 0.8 the earlier Warrior
  sounds use, and the quiet layers (Whirlwind's hits at 0.16) stay quiet beside them. Range 8-45 yards, as theirs.
- Retail's Cast on the caster goes in our cast kit's own sound; Impact on the target (or missile end) in the impact
  kit's. A SoundKitAdvanced delay, or a second sound on the same event, is an extra row (SpellVisualKitSounds.dbc).
- A state kit's own sound loops while the aura lasts (CEffect: effect flag 1), so a one-shot sound on an aura's start
  is an extra row there; a loop (SoundEntries flag 0x200) goes in its own slot.
- The caster's voice is an extra row with Voice: Retail's unit sound types follow CreatureSoundData's voice slots, so
  34 is the melee wind-up (our Voice 3), 36 the charge (2), 38 the battle shout (1).
- A kit other spells use too is copied, and only this spell's visual is pointed at the copy; a visual other spells use
  too (Charge's, 29) is copied with it, and only this spell's ranks are pointed at the copy.
- Where Retail plays nothing on a phase that has a sound of ours, ours stays.
"""
import os, struct, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

VOLUME_SCALE = 1.25
FIRST_SOUND = 999819
KIT_SOUND = 15        # SpellVisualKit.dbc: SoundID
VIS_IMPACT = 3        # SpellVisual.dbc: ImpactKit

# New SoundEntries rows: key -> (name, folder, files, Retail volume)
NEW_SOUNDS = {
    'bladestorm': ('Warrior_BladestormCast', r'Sound\Spells',
                   [f'spell_sh_revamp_chainlightning_impact0{i}.ogg' for i in (2, 3, 4, 5)], 0.63),
    'hamstring': ('Warrior_HamstringCast', r'Sound\Spells', [f'spell_mk_sliceswing_0{i}.ogg' for i in (1, 2, 3)], 0.63),
    'slow': ('Warrior_HamstringSlow', r'Sound\Spells', [f'spell_slow_revamp_cast_0{i}.ogg' for i in (1, 2, 3, 4)], 0.71),
    'whoosh_melee': ('Warrior_MeleeWhoosh', r'Sound\Spells',
                     [f'fx_adventures_melee_combat_whoosh_0{i}.ogg' for i in (1, 2, 3, 4, 5)], 0.56),
    'whoosh_medium': ('Warrior_WhooshMedium', r'Sound\Item\Weapons\WeaponSwings',
                      [f'fx_whoosh_medium_revamp_0{i}.ogg' for i in (3, 4, 5)], 0.71),
    'revenge_cast': ('Warrior_RevengeCast', r'Sound\Spells', [f'spell_wr_revenge_cast_0{i}.ogg' for i in (1, 2, 3, 4)], 0.60),
    'berserker_rage': ('Warrior_BerserkerRage', r'Sound\Spells',
                       [f'spell_arakkoa_outcast_magic_cast_0{i}.ogg' for i in (1, 2, 3, 4)], 0.89),
    'enraged_regen': ('Warrior_EnragedRegeneration', r'Sound\Doodad', ['fx_solarspell_storm_flare.ogg'], 0.65),
    'recklessness': ('Warrior_RecklessnessCast', r'Sound\Spells',
                     [f'spell_wr_recklessness_cast_revamp_0{i}.ogg' for i in (1, 2, 3)], 0.65),
    'gladiator': ('Warrior_RecklessnessStance', r'Sound\Spells', ['spell_wr_gladiatorstance_cast.ogg'], 0.80),
    'hit_wood': ('Warrior_WeaponHitHeavy', r'Sound\Item\Weapons\Sword2H',
                 [f'sword2h_hitwood_44_0{i}.ogg' for i in (1, 2, 3, 4)], 0.40),
    'whirlwind_hits': ('Warrior_WhirlwindHits', r'Sound\Item\Weapons\Sword2H',
                       ['sword2h_hitarmorfleshcrit_44_01.ogg'] + [f'sword2h_hitarmorflesh_44_0{i}.ogg' for i in (1, 2, 3, 4)]
                       + ['sword2h_hitstone_44_04.ogg', 'sword2h_hitwood_44_02.ogg'], 0.16),
    'devastate': ('Warrior_DevastateCast', r'Sound\Spells',
                  [f'spell_wr_devastate_cast_revamp_0{i}.ogg' for i in (1, 2, 3, 4)], 0.40),
    'shockwave_hit': ('Warrior_ShockwaveImpact', r'Sound\Doodad', [f'fx_sonic_wave_impact_0{i}.ogg' for i in (1, 2, 3)], 0.45),
}

# Existing SoundEntries rows that already hold Retail's files
OLD = {
    'swing_special': 3091,     # SwingWeaponSpecialWarrior (Rend)
    'cleave_impact': 3112,     # CleaveImpact: spell_wr_cleave_revamp_impact
    'taunt': 3216,
    'azzinoth': 11689,         # Blade_of_Azzinoth (Sweeping Strikes)
    'bloodbath': 12982,        # Warrior_BloodBath (Death Wish)
    'throw_whir': 15229,       # Warrior_Heroic_throw_Missile, a loop (Bladestorm's aura)
    'execute_impact': 990123,  # Warrior_ExecuteImpact (Hamstring)
    'slam_impact': 990127,     # Warrior_SlamImpact (Overpower, Pummel)
    'whirlwind': 990129,       # Warrior_WhirlwindImpact: spell_wr_whirlwind_44 (Whirlwind's cast)
    'battleroar': 990649,      # spell_wa_revamp_battleroar (Battle Shout)
    'thunderclap': 3090,       # ThunderClap: spell_wr_thunderclap_impact_revamp
    'leap': 3330,              # HeroricLeap (Intercept)
    'none': 0,
}

# Kit sound slots: kit -> (spell, sound key)
KIT_SOUNDS = {
    991050: ('Bladestorm', 'bladestorm'),
    991055: ('Bladestorm', 'throw_whir'),
    990633: ('Hamstring', 'hamstring'),
    990634: ('Hamstring', 'execute_impact'),
    990609: ('Heroic Strike', 'whoosh_melee'),
    991070: ('Heroic Throw', 'whoosh_medium'),
    990621: ('Overpower', 'revenge_cast'),
    990622: ('Overpower', 'slam_impact'),
    990627: ('Rend', 'swing_special'),
    20417: ('Sweeping Strikes', 'azzinoth'),
    990910: ('Battle Shout', 'battleroar'),
    990940: ('Berserker Rage', 'berserker_rage'),
    20061: ('Death Wish', 'bloodbath'),
    991110: ('Enraged Regeneration', 'enraged_regen'),
    990643: ('Pummel', 'slam_impact'),
    991010: ('Recklessness', 'recklessness'),
    990615: ('Slam', 'whoosh_medium'),
    990616: ('Slam', 'hit_wood'),
    990625: ('Victory Rush', 'hit_wood'),
    991040: ('Whirlwind', 'whirlwind'),
    991043: ('Whirlwind', 'whirlwind_hits'),
    990603: ('Devastate', 'devastate'),
    20516: ('Disarm', 'whoosh_melee'),
    990612: ('Revenge', 'revenge_cast'),   # Mongoose Bite shares it until its own visual (Hunter pass)
    990521: ('Shockwave', 'shockwave_hit'),
    990500: ('Thunder Clap', 'none'),      # its slam, 230 ms in: an extra row below
    990800: ('Thunder Blast', 'none'),     # Thunder Clap's Mountain Thane look (Unit_C.cpp, conditional visuals): the same
}

# Impact kits other spells share: copied, with this sound, for this visual only. visual -> (spell, kit, sound key)
KIT_COPIES = {
    990930: ('Challenging Shout', 749, 'taunt'),
    20104: ('Cleave', 20220, 'cleave_impact'),
}

# Extra rows: (name, kit, sound key or None, delay ms, voice)
EXTRAS = [
    ('Hamstring slow on the target', 990711, 'slow', 0, 0),
    ('Recklessness stance roar', 991010, 'gladiator', 250, 0),
    ('Voice shout: Recklessness', 991010, None, 0, 1),
    ('Voice shout: Enraged Regeneration', 991110, None, 0, 1),
    # Retail's 230 ms, over 3: our Thunder Clap (an instant cast) plays its animation at 3x speed, so the weapon lands sooner
    ('Thunder Clap slam, as the weapon lands', 990500, 'thunderclap', 77, 0),
    ('Voice melee wind-up: Thunder Clap', 990500, None, 0, 3),
    ('Voice melee wind-up: Hamstring', 990633, None, 0, 3),
    # The conditional looks (Unit_C.cpp s_conditionalVisuals) have cast kits of their own: the same as their spell's
    ('Thunder Blast slam, as the weapon lands', 990800, 'thunderclap', 77, 0),
    ('Voice melee wind-up: Thunder Blast', 990800, None, 0, 3),
    ('Voice melee wind-up: Slayer Execute', 990810, None, 0, 3),
]

# Spells given a visual of their own: spell -> (ranks, shared visual, its cast kit, sound key for the copy's cast kit)
VISUAL_COPIES = {
    'Intercept': ([20252, 20616, 20617, 25272, 25275], 29, 20003, 'leap'),
}
SPELL_VISUAL = 131    # Spell.dbc: SpellVisualID[0]
VIS_CAST = 2          # SpellVisual.dbc: CastKit


def fbits(x):
    return struct.unpack('<i', struct.pack('<f', x))[0]


class Dbc:
    def __init__(self, path):
        b = open(path, 'rb').read()
        assert b[:4] == b'WDBC', path
        self.n, self.fc, self.rs, ss = struct.unpack('<4I', b[4:20])
        assert self.rs == self.fc * 4, path
        self.rows = [list(struct.unpack_from(f'<{self.fc}i', b, 20 + i * self.rs)) for i in range(self.n)]
        self.strings = bytearray(b[20 + self.n * self.rs:])
        self.byid = {r[0]: r for r in self.rows}

    def string(self, s):
        if not s:
            return 0
        key = s.encode('utf-8') + b'\0'
        at = self.strings.find(b'\0' + key)
        if at >= 0:
            return at + 1
        off = len(self.strings)
        self.strings += key
        return off

    def add(self, row):
        assert row[0] not in self.byid, row[0]
        assert len(row) == self.fc
        self.rows.append(row)
        self.byid[row[0]] = row

    def write(self, path):
        out = bytearray(b'WDBC' + struct.pack('<4I', len(self.rows), self.fc, self.rs, len(self.strings)))
        for r in self.rows:
            out += struct.pack(f'<{self.fc}i', *r)
        out += self.strings
        open(path, 'wb').write(out)


def main(src, out):
    t = lambda n: Dbc(os.path.join(src, n + '.dbc'))
    spells, se, vis, kits, extra = t('Spell'), t('SoundEntries'), t('SpellVisual'), t('SpellVisualKit'), t('SpellVisualKitSounds')
    assert spells.fc == 234 and se.fc == 30 and vis.fc == 32 and kits.fc == 38 and extra.fc == 10

    ids = dict(OLD)
    sid = FIRST_SOUND
    for key, (name, folder, files, volume) in NEW_SOUNDS.items():
        assert len(files) <= 10
        while sid in se.byid:
            sid += 1
        row = [0] * 30
        row[0], row[1], row[2] = sid, 1, se.string(name)
        for i, f in enumerate(files):
            row[3 + i], row[13 + i] = se.string(f), 1
        row[23] = se.string(folder)
        row[24] = fbits(min(1.0, round(volume * VOLUME_SCALE, 2)))
        row[26], row[27], row[28] = fbits(8.0), fbits(45.0), 2
        se.add(row)
        ids[key] = sid
        sid += 1
    for key, sound in OLD.items():
        assert sound == 0 or sound in se.byid, (key, sound)

    log = []
    for kid, (spell, key) in KIT_SOUNDS.items():
        k = kits.byid[kid]
        log.append(f'{spell}: kit {kid} sound {k[KIT_SOUND]} -> {ids[key]}')
        k[KIT_SOUND] = ids[key]

    next_kit = max(kits.byid) + 1
    for vid, (spell, old_kit, key) in KIT_COPIES.items():
        v = vis.byid[vid]
        assert v[VIS_IMPACT] == old_kit, (spell, v[VIS_IMPACT])
        copy = list(kits.byid[old_kit])
        copy[0], copy[KIT_SOUND] = next_kit, ids[key]
        kits.add(copy)
        v[VIS_IMPACT] = next_kit
        log.append(f'{spell}: visual {vid} impact kit {old_kit} -> copy {next_kit} with sound {ids[key]}')
        next_kit += 1

    next_vis = max(i for i in vis.byid if i < 999000) + 1
    for spell, (ranks, old_vis, old_kit, key) in VISUAL_COPIES.items():
        v = list(vis.byid[old_vis])
        assert v[VIS_CAST] == old_kit, (spell, v[VIS_CAST])
        kit = list(kits.byid[old_kit])
        kit[0], kit[KIT_SOUND] = next_kit, ids[key]
        kits.add(kit)
        v[0], v[VIS_CAST] = next_vis, next_kit
        vis.add(v)
        for sid in ranks:
            row = spells.byid[sid]
            assert row[SPELL_VISUAL] == old_vis, (spell, sid, row[SPELL_VISUAL])
            row[SPELL_VISUAL] = next_vis
        log.append(f'{spell}: visual {old_vis} -> copy {next_vis} (cast kit {old_kit} -> copy {next_kit} with sound '
                   f'{ids[key]}) for spells {ranks}')
        next_kit += 1
        next_vis += 1

    next_extra = max(extra.byid) + 1
    for name, kid, key, delay, voice in EXTRAS:
        assert kid in kits.byid, kid
        row = [next_extra, extra.string(name), kid, ids[key] if key else 0, 0, delay, 0, 0, voice, 0]
        extra.add(row)
        log.append(f'extra {next_extra}: {name} (kit {kid}, sound {row[3]}, +{delay} ms, voice {voice})')
        next_extra += 1

    os.makedirs(out, exist_ok=True)
    for name, d in (('Spell', spells), ('SoundEntries', se), ('SpellVisual', vis), ('SpellVisualKit', kits), ('SpellVisualKitSounds', extra)):
        d.write(os.path.join(out, name + '.dbc'))
    for key in NEW_SOUNDS:
        log.append(f'new sound {ids[key]}: {NEW_SOUNDS[key][0]}')
    return log


if __name__ == '__main__':
    print('\n'.join(main(sys.argv[1], sys.argv[2])))
