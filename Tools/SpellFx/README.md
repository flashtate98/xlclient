# SpellFx

Python tools for the spell effects work (the Warrior pass and the classes after it). They replace the
Nov 2026 fx-tools scripts, which were never committed.

- `dbc.py`: a small WDBC reader with the 3.3.5 column numbers of Spell, SpellVisual, SpellVisualKit,
  SpellVisualEffectName and SpellVisualKitModelAttach.
- `warrior_trace.py <dbc folder>`: for each Warrior spell (highest player rank), what its visual plays:
  each phase's kit, its models by slot and attachment, the weapon trail (CharProc 27), sound, camera shake
  and animation. Prints the list and writes `warrior_trace.json`.

Run with the five DBCs from patch-z in one folder: `python3 warrior_trace.py path/to/dbc`.
