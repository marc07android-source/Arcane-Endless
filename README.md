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

## Spells: 24 base spells + 8 combinations, all auto-cast and uncapped
Magic Missile, Fireball, Frost Nova, Lightning, Arcane Orbs, Meteor Rain, Holy Ground, Wind Blades, Ice Lance,
Poison Cloud, Void Singularity, Arcane Beam, Earth Spikes, Inferno Trail, Prism Burst, Spirit Guardians,
Boomerang, Cyclone, Earthquake, Familiar, Death Scythes, Chain Lightning, Chrono Field, Soul Siphon.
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

## Graphics (dark gothic)
- All sprites (6 cloaked mages with glowing eyes, 8 monsters - blood bats, ghouls, skeleton knights, ghost lights,
  flesh brutes, plague abominations, reapers, gargoyles - 5 bosses, 48 icons, 22 upgrade badges, tiles, props,
  projectiles) are generated procedurally at start-up into one 512x256 texture atlas, then drawn as GPU sprites.
- 5 grim stages with desaturated tiles, patches of different ground, animated props (dead trees, gravestones,
  sarcophagi, gargoyles, braziers, skull pikes, frozen knights, eye plants, ritual stones), drifting fog banks,
  ghost wisps / embers / ash, heavy vignette and a colour tint per stage.
- Camera shake on bosses and big impacts, soft shadows, cold glow around the mage.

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

## Dark Magic update

**Look**
- **Dark world, lamp-lit.** The scenery is dimmed and a darkness layer covers the screen. The mage carries a **magic lamp** that lights most of the screen (wider than tall, so the sides and corners close in first). The lamp flickers, and Dawnbreak flares it across the whole screen for a moment.
- **Glow.** The renderer has two new calls, `gfx_blend` (additive light) and `gfx_smooth` (bilinear), implemented in `psp_main.c` with `GU_FIX` blending and `GU_LINEAR`. Spells, souls, eyes and the lamp are drawn as light on top of the darkness, so they stay visible in the gloom.
- **Small, simple, dark monsters** (bosses unchanged): 16x16 silhouettes drawn 1:1, with hit boxes about 20 percent smaller. Eyes, wisps, cores and sacs glow in the dark.
- **Magic circle** under the mage, tinted by the colour of your strongest spell. It adds layers as you level (hexagram, glyph ring at lvl 8, octagram at 18, a second hexagram at 32, outer ring with orbiting sparks at 48) and flares on every cast.
- **Spells grow with their tier** (levels 1, 5, 12, 25, 40): bigger glow, trails and afterimages, sparks, rune circles around bolts and blasts, white-hot cores, forks on lightning, and so on.

**New spells (9) and combos (3)**
| Spell | What it does |
|---|---|
| Gravity Well | Pulls foes in, ticks, then collapses in a heavy implosion |
| Light Spears | Spears of light fall from the sky onto enemies |
| Dark Spears | Piercing shadow lances; hit foes are branded (take extra damage) |
| Blood Tendrils | Lashes that hit everything on a line, make foes bleed and heal you a little |
| Blood Rite | A blood rune on the ground; it erupts, bleeds and heals you |
| Reaper Harvest | Ghost scythe sweeps an arc; executes weak foes |
| Spectral Swords | Swords hover around the mage, then fly at enemies |
| Dawnbreak | Wave of holy light: stuns, lights the whole screen |
| Shadow Grasp | Claws rise from the floor, hold and crush |
| Twilight Lances (Light + Dark Spears) | Alternating light and dark spears |
| Crimson Harvest (Harvest + Blood Rite) | Blood scythe plus a rite |
| Blade Vortex (Swords + Gravity) | Swords spiral into a gravity well |

Total: 33 base spells and 11 combinations.

**Technical notes**
- The atlas is now 512x512 (1 MB) to fit the circle layers, light mask, swords and extra icons.
- `make render` / `make test` still work. `game_test_only` now takes a 64-bit spell mask (44 spells).
- The 30-minute bot run with every spell stays under 2,600 rects/frame (cap 6,000). I could not run it on real PSP hardware, so check frame rate on a device. If it dips, `deco_left` in `draw_world` (the glow budget) is the first thing to lower.
