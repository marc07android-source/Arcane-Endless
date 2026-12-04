# ARCANE ENDLESS  (PSP homebrew)

An endless magic-survival game in the style of Magic Survival / Survivor.io, written in plain C for the PSPSDK.
No heap allocation anywhere; all art is generated in code (no image files), so the project is just source files.

## Building with GitHub (no local toolchain needed)
1. Create a repo and upload the contents of this folder to its root (including the hidden `.github` folder).
2. Open the repo's **Actions** tab. "Build PSP EBOOT" runs on every push, or press **Run workflow**.
3. When it finishes, download the `ArcaneEndless` artifact, unzip it and copy the `ArcaneEndless` folder to
   `ms0:/PSP/GAME/` on your memory stick (needs custom firmware / homebrew enabler).
4. Push a tag such as `v1.0` to also attach `EBOOT.PBP` to a GitHub Release.
Local build: install the PSP toolchain (https://pspdev.github.io) and run `make`.

## Controls
- Move: analog stick or D-pad. Attacks are automatic.
- Level-up cards: Up/Down + X.   Start: pause (spell web: L/R spell, D-pad move, X buy).   Triangle in pause: give up.
- Menu: Up/Down rows, Left/Right change, X or Start begins.
- Hidden: hold L+R and press Square on the menu to unlock everything.
- Hold **L while launching** the game for SAFE MODE (222 MHz, no textures, flat shapes) if anything misbehaves.

## Spells: 38 base spells + 8 combinations, all auto-cast and uncapped
Arcane: Magic Missile, Arcane Orbs, Arcane Beam, Prism Burst, Familiar, Boomerang.
Fire / ice / storm: Fireball, Frost Nova, Lightning, Chain Lightning, Meteor Rain, Ice Lance, Wind Blades, Cyclone, Earthquake, Earth Spikes, Inferno Trail.
Poison / time: Poison Cloud, Chrono Field, Spirit Guardians, Death Scythes, Holy Ground.
**Light:** Radiant Spears (spears of light fall from the sky), Divine Rays (rotating beams of light), Solar Orb (a drifting sun).
**Darkness:** Umbral Lances (dark lances that curse foes), Eclipse (a black sun with a burning corona), Nightmare Tendrils.
**Blood magic:** Blood Rite (pay life for a huge crimson nova), Hemorrhage (draining blood pools), Sanguine Lance (a spear that heals you), Soul Siphon.
**Gravity:** Void Singularity, Gravity Crush (a ring that collapses into you and crushes), Cyclone.
**Swords and scythes:** Spectral Swords (thrust in and out around you), Sword Rain, Flying Swords (fly out and return), Reaper Sweep (scythes sweep a full circle), Death Scythes.
Passives: Power, Haste, Swiftness, Reach, Vitality, Magnet, Ward, Regen.

### The upgrade web (spell versions depend on the branches you grow)
- Every spell earns **1 web point every 3 spell levels**. Spend them from the level-up cards or, any time, in the
  **pause screen** (L/R choose a spell, D-pad moves over the web, X buys a node).
- Each spell has **3 branches (A, B, C)**, each with **3 tiers**. A branch is one of 8 themes:
  LEGION (multishot, split, echo), HELLFIRE (burn, explosive, lingering), FROST (freeze, wide, death blast),
  TEMPEST (shock, chain, critical), BLOOD (vampiric, curse, soul reap), HUNTER (piercing, seeking, execute),
  TITAN (heavy, knockback, gravity), SWIFT (swift, echo, multishot).
- **Combine paths:** with tier 2 owned in two branches you can buy a **HYBRID** node (2 points): it grants the
  tier-3 effect of BOTH branches (even if you never bought them) and +25% damage. Three hybrids per spell (A+B, A+C, B+C).
- 22 modifiers in total, e.g. Curse (foes take +25% damage), Execute (double damage to wounded foes), Death Blast
  (kills explode), Soul Reap (kills heal and give XP).
- The spell is renamed after the two branches you grew most, e.g. "BLOOD INFERNAL FIREBALL", and its colour shifts.

### Combinations
When both parents are level 6+, a card offers to **combine** them into one stronger spell that keeps the upgrades
you took on both parents (and can be upgraded further):
Fireball + Wind Blades = Firestorm, Frost Nova + Ice Lance = Glacier Burst, Missile + Lightning = Thunderbolt,
Poison Cloud + Inferno Trail = Plague Fire, Orbs + Spirits = Astral Court, Meteor + Earth Spikes = Cataclysm,
Void + Beam = Event Horizon, Holy Ground + Prism Burst = Sunburst.
Combining also keeps the screen light: two spells become one.

### Visual evolution
Every spell has 5 visual tiers (spell levels 5, 12, 25, 40): more glow, trails, rings, sparks, bigger shockwaves.
The level-up card shows EVOLVES when the next level reaches a new tier, and FUSES when it crosses the entity cap.

## How lag is kept under control while power is unlimited
- Every spell has an entity cap. Levels past the cap FUSE: fewer, bigger, stronger entities (+25% total damage).
- Cooldown, area and speed bonuses past a limit turn into damage. Effect radii are capped (excess = damage).
- Pools are fixed size; when full, projectiles merge into existing ones, gems merge value and extra enemy spawns
  merge into gold-outlined elites. Far-away enemies update every other frame.
- A render governor measures how many sprites the last frame needed and drops decorative glow/trails when a frame
  gets heavy, then restores them. Hard caps keep the PSP display list from ever overflowing.

## Graphics: dark magic
- The world is dark. The mage carries a **magic lantern** that lights most of the screen but not all of it; far away it
  fades to near black. Spells, souls, monster eyes and the lantern glow ON TOP of the darkness so they stand out.
- A **magic circle** (like Magic Survival) turns under the mage. It grows and gains layers (inner hexagram ring,
  outer ring, orbiting sparks) as your spells level up, and takes the colour of your strongest spell.
- Monsters are small, simple dark silhouettes (bosses stay big) with glowing eyes. All art is generated in code.
- Spells get more impressive with each of 5 tiers: more glow, trails, rings, forks (lightning branches into forking
  white bolts), sparks and bigger shockwaves.
- 5 grim stages (Cursed Hollow, Sunken Crypt, Ashen Battlefield, Frozen Sepulcher, Abyssal Rift) with fog, ghost wisps,
  embers and ash. Hold L while launching for SAFE MODE (no textures, no darkness effects) if anything misbehaves.

## Content
- 6 characters with perks (unlocked by your best survival time): Elara, Kael, Mira, Zeph, Solene, Oryn.
- 5 stages (Cursed Hollow, Sunken Crypt, Ashen Battlefield, Frozen Sepulcher, Abyssal Rift). Later stages start at that minute of
  difficulty with a higher-level mage; they unlock when your best time reaches the stage start.
- 8 enemy types, swarms every 45 s, a boss every 3 minutes (Lich King, Bone Colossus, Inferno Drake, Frost Queen,
  Void Eater, then repeating and tougher each time).
- Relics: every boss drops one; duplicates raise its level. Equip 3 before a run. Progress is saved to `arcane.sav`.

## Troubleshooting
The game writes `log.txt` next to the EBOOT (start-up steps and the first frames of each run). If it ever freezes,
the last line shows where. Send that file along when reporting a problem.

## Files
game.c / game.h  - game logic and drawing (platform independent)
sprites.c / .h   - procedural pixel-art atlas generator
psp_main.c       - PSP layer: GU sprite batching, controls, exit callback, log file
test_main.c, render_test.c, atlas_dump.c - desktop tools (bot test, frame renderer, atlas viewer)
