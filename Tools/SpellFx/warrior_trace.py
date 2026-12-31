"""Trace what each Warrior spell plays: SpellVisual -> kits -> models (FlashWOW fx-tools)."""
import sys, json
sys.path.insert(0, __import__('os').path.dirname(__file__))
from dbc import *

PLAYER = {  # highest player rank (3.3.5 trainer / talent)
 'Battle Shout':47436,'Battle Stance':2457,'Berserker Rage':18499,'Berserker Stance':2458,'Bladestorm':46924,
 'Bloodrage':2687,'Bloodthirst':23881,'Challenging Shout':1161,'Charge':11578,'Cleave':47520,'Commanding Shout':47440,
 'Concussion Blow':12809,'Death Wish':12292,'Defensive Stance':71,'Demoralizing Shout':47437,'Devastate':47498,
 'Disarm':676,'Enraged Regeneration':55694,'Execute':47471,'Hamstring':1715,'Heroic Strike':47450,'Heroic Throw':57755,
 'Heroic Fury':60970,'Intercept':20252,'Intervene':3411,'Intimidating Shout':5246,'Last Stand':12975,'Mocking Blow':694,
 'Mortal Strike':47486,'Overpower':7384,'Piercing Howl':12323,'Pummel':6552,'Recklessness':1719,'Rend':47465,
 'Retaliation':20230,'Revenge':57823,'Shattering Throw':64382,'Shield Bash':72,'Shield Block':2565,'Shield Slam':47488,
 'Shield Wall':871,'Shockwave':46968,'Slam':47475,'Spell Reflection':23920,'Sunder Armor':7386,'Sweeping Strikes':12328,
 'Taunt':355,'Thunder Clap':47502,'Victory Rush':34428,'Vigilance':50720,'Whirlwind':1680,
}

def load(d=sys.argv[1] if len(sys.argv) > 1 else 'dbc'):
    return {k: Dbc(f'{d}/{k}.dbc') for k in ('Spell','SpellVisual','SpellVisualKit','SpellVisualEffectName','SpellVisualKitModelAttach')}

def model(t, eid):
    r = t['SpellVisualEffectName'].by_id.get(eid)
    return t['SpellVisualEffectName'].s(r[2]) if r else f'<missing effect {eid}>'

def kit_models(t, kid):
    k = t['SpellVisualKit'].by_id.get(kid)
    if not k: return None
    out = []
    for slot, i in KIT_SLOTS.items():
        if k[i] > 0: out.append((slot, model(t, k[i])))
    for a in t['SpellVisualKitModelAttach'].by_id.values():
        if a[1] == kid: out.append((f'attach {a[3]}', model(t, a[2])))
    return {'models': out, 'anim': (k[KIT_START_ANIM], k[KIT_ANIM]), 'sound': k[KIT_SOUND], 'shake': k[KIT_SHAKE],
            'procs': [k[i] for i in KIT_PROCS if k[i] > 0]}

def trace(t, sid):
    sp = t['Spell'].by_id[sid]
    vid = sp[SPELL_VISUAL[0]]
    v = t['SpellVisual'].by_id.get(vid)
    res = {'spell': sid, 'name': t['Spell'].s(sp[SPELL_NAME]), 'visual': vid, 'phases': []}
    if not v: return res
    if v[VIS_HAS_MISSILE] or v[VIS_MISSILE_MODEL] > 0:
        res['missile'] = model(t, v[VIS_MISSILE_MODEL]) if v[VIS_MISSILE_MODEL] > 0 else '(none)'
    for phase, i in VIS_KITS.items():
        if v[i] > 0:
            res['phases'].append((phase, v[i], kit_models(t, v[i])))
    return res

if __name__ == '__main__':
    t = load()
    out = []
    for name, sid in sorted(PLAYER.items()):
        if sid not in t['Spell'].by_id: print('MISSING', name, sid); continue
        r = trace(t, sid)
        if r['name'] != name: print('NAME MISMATCH', name, sid, r['name'])
        out.append(r)
    json.dump(out, open('warrior_trace.json', 'w'), indent=1)
    for r in out:
        print(f"\n{r['name']} ({r['spell']}) visual {r['visual']}" + (f"  missile: {r['missile']}" if 'missile' in r else ''))
        for phase, kid, k in r['phases']:
            if k is None: print(f"   {phase:14} kit {kid}: <missing kit>"); continue
            ms = '; '.join(f"{s}: {m.split(chr(92))[-1]}" for s, m in k['models']) or '-'
            extra = ''.join([f" anim {k['anim'][1]}" if k['anim'][1] > 0 else '', f" sound {k['sound']}" if k['sound'] else '',
                             f" shake {k['shake']}" if k['shake'] else '', f" procs {k['procs']}" if k['procs'] else ''])
            print(f"   {phase:14} kit {kid}:{extra} | {ms}")
