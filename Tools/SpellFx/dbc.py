"""Minimal WDBC reader for the 3.3.5 spell visual tables (FlashWOW fx-tools)."""
import struct

class Dbc:
    def __init__(self, path):
        d = open(path, 'rb').read()
        magic, self.n, self.fields, self.size, ss = struct.unpack('<4s4I', d[:20])
        assert magic == b'WDBC'
        self.rows_raw = d[20:20 + self.n * self.size]
        self.strings = d[20 + self.n * self.size:]
        self.by_id = {}
        for i in range(self.n):
            r = struct.unpack_from('<%di' % self.fields, self.rows_raw, i * self.size)
            self.by_id[r[0]] = r

    def s(self, off):
        if off <= 0 or off >= len(self.strings): return ''
        e = self.strings.index(b'\0', off)
        return self.strings[off:e].decode('utf-8', 'replace')

    def f(self, row, i):
        return struct.unpack('<f', struct.pack('<i', row[i]))[0]

# Spell.dbc (234 fields)
SPELL_VISUAL = (131, 132)
SPELL_NAME = 136
SPELL_RANK = 153
SPELL_FAMILY = 208
# SpellVisual.dbc (32 fields)
VIS_KITS = {'Precast': 1, 'Cast': 2, 'Impact': 3, 'State': 4, 'State done': 5, 'Channel': 6,
            'Caster impact': 14, 'Target impact': 15, 'Missile targeting': 22, 'Instant area': 23,
            'Impact area': 24, 'Persistent area': 25}
VIS_HAS_MISSILE, VIS_MISSILE_MODEL = 7, 8
# SpellVisualKit.dbc (38 fields)
KIT_START_ANIM, KIT_ANIM = 1, 2
KIT_SLOTS = {'head': 3, 'chest': 4, 'base': 5, 'left hand': 6, 'right hand': 7, 'breath': 8,
             'left weapon': 9, 'right weapon': 10, 'special 1': 11, 'special 2': 12, 'special 3': 13, 'world': 14}
KIT_SOUND, KIT_SHAKE = 15, 16
KIT_PROCS = (17, 18, 19, 20)
