# SpellFx

Python tools for the spell effects work (the Warrior pass and the classes after it). They replace the
Nov 2026 fx-tools scripts, which were never committed.

- `dbc.py`: a small WDBC reader with the 3.3.5 column numbers of Spell, SpellVisual, SpellVisualKit,
  SpellVisualEffectName and SpellVisualKitModelAttach.
- `warrior_trace.py <dbc folder>`: for each Warrior spell (highest player rank), what its visual plays:
  each phase's kit, its models by slot and attachment, the weapon trail (CharProc 27), sound, camera shake
  and animation. Prints the list and writes `warrior_trace.json`.

Run with the five DBCs from patch-z in one folder: `python3 warrior_trace.py path/to/dbc`.
- `sounds_inventory.py <page.html> <our dbc folder> <retail folder>`: the inventory page's Sounds view. For every row,
  our sounds by phase (SoundEntries, SpellVisualKitSounds' extra rows and voice lines, missile sounds) and Retail's by
  event and target (SoundKits with their SoundKitEntry files, SoundKitAdvanced delay and chance, the caster's voice by
  unit sound type), and whether ours match. Needs fx-tools' retail_fx.pickle, Retail's SoundKit, SoundKitEntry and
  SoundKitAdvanced with their WoWDBDefs definitions, and a listfile pickle.
- `warrior_sounds.py <DBFilesClient dir> <out dir>`: the Warrior sound pass (Jan 1, 2027). Retail's SoundKits on our
  Warrior kits: new SoundEntries rows (from 999819), kit sound slots, two copied impact kits (Challenging Shout, Cleave),
  Intercept's own copy of Charge's visual, and SpellVisualKitSounds rows for delays and voice lines. Writes Spell,
  SoundEntries, SpellVisual, SpellVisualKit and SpellVisualKitSounds.
- `class_retail_fx.py <page.html> <class> <retail_fx.pickle> <listfile.pkl> <out dir>`: what Retail plays for every
  ability of a class (each visual and the caster conditions that pick it, events, models with their files, animations,
  missiles), with the matches for spells Retail renamed or removed (MATCH), and every model to export.
- `class_fx_pass.py <page.html> <class> <DBFilesClient dir> <out dir> <retail_fx.pickle> <listfile.pkl>`: Retail's
  models on a class's spells, read natively (Druid, Jan 1, 2027). Each spell gets its own visual and kits (its ranks
  repointed, NPC spells untouched); each Retail model one SpellVisualKitModelAttach row at Retail's attachment. Writes
  Spell, SpellVisual, SpellVisualKit, SpellVisualKitModelAttach and SpellVisualEffectName.
- `class_sound_pass.py <page.html> <class> <DBFilesClient dir> <out dir> <retail dir> <exported lists>...`: Retail's
  spell sounds on a class's kits (Druid, Jan 2, 2027), phase by phase as the effects pass maps them: SoundEntries rows
  (the user's own reused where they hold a kit's files, their folders kept), kit slots, delays and chances as
  SpellVisualKitSounds rows, voices 34/36/38, the missile's sound.
