# ARCANE ENDLESS  (PSP homebrew)

An endless magic-survival game in the style of Magic Survival / Survivor.io, written in plain C for the PSPSDK.
Static memory use is well under 1 MB (no malloc anywhere), so it is comfortable on a 32 MB PSP-1000/1004.

## Build
1. Install the PSP toolchain (https://pspdev.github.io, `psp-config` must be on your PATH).
2. In this folder run `make`  -> produces `EBOOT.PBP`.
3. Copy the folder to your memory stick as `ms0:/PSP/GAME/ArcaneEndless/` (needs custom firmware / homebrew enabler).
4. Optional desktop sanity test of the game logic (no PSP needed): `make test && ./arcane_test 0 0 30 1`
   (args: character, stage, minutes, seed - a bot plays it and prints survival time and performance).

## Controls
- Move: analog stick or D-pad. Attacks are automatic.
- Level-up: Up/Down + X.   Start: pause.   Triangle in pause: give up.
- Menu: Up/Down rows, Left/Right change, X or Start begins.
- Hidden: hold L+R and press Square on the menu to unlock everything.

## Spells (16, all auto-cast, no level cap)
Magic Missile, Fireball, Frost Nova, Lightning, Arcane Orbs, Meteor Rain, Holy Ground,
Wind Blades, Ice Lance, Poison Cloud, Void Singularity, Arcane Beam, Earth Spikes, Inferno Trail,
Prism Burst, Spirit Guardians.
Passives (also uncapped): Power, Haste, Swiftness, Reach, Vitality, Magnet, Ward, Regen.

### Visual evolution
Every spell has 5 visual tiers (reached at spell level 5, 12, 25 and 40). Each tier adds glow, longer trails,
extra rings, sparks, branches or bigger shockwaves, so a maxed spell looks far more spectacular than a fresh one.
The level-up card shows EVOLVES when the next level reaches a new tier, and FUSES when it crosses the entity cap.

## How lag is kept under control while power is unlimited
- Every spell has an entity cap (e.g. Magic Missile 5 bolts, Fireball 3, Orbs 6, Lightning 8).
  Levels past the cap FUSE: you get that many bolts but each is bigger and stronger
  (total damage x1.25 compared with the extra bolts you would have had). Shown as `+` in the HUD / FUSED in pause.
- Cooldown, area and speed bonuses past a limit turn into damage instead of more casts / bigger shapes.
- Pools are fixed size. If a pool is full, new projectiles merge into existing ones, extra gems merge value,
  and extra enemy spawns merge into gold-outlined elites (more HP, same cost).
- Effect sizes are capped (clouds, holes, meteors, auras...). Anything over the cap becomes extra damage.
- Far-away enemies update every other frame. Rendering is flat colour rectangles.
- A render governor measures how many rectangles the last frame needed and automatically drops decorative
  glow/trails (and thins rings and beams) when a frame gets heavy, then restores them. A hard cap keeps the
  PSP display list from ever overflowing, even with all 16 spells maxed.

## Content
- 6 characters with perks (unlocked by your best survival time): Elara, Kael, Mira, Zeph, Solene, Oryn.
- 5 stages (Whispering Woods, Sunken Crypt, Ash Plains, Frozen Abyss, Void Rift). Later stages start at that
  minute of difficulty with a higher-level mage. They unlock when your best time reaches the stage start.
- 8 enemy types (bat, zombie, skeleton, wisp, brute, spitter, wraith, golem), swarms every 45 s,
  and a boss every 3 minutes (Lich King, Bone Colossus, Inferno Drake, Frost Queen, Void Eater, then repeating, tougher each time).
- Relics: every boss drops a random relic; duplicates raise its level (no cap). Equip 3 before a run.
  Crimson Talisman (damage), Jade Charm (life), Moon Pendant (casting speed), Gale Feather (speed),
  Sage Eye (XP), Void Shard (area), Phoenix Ash (revives), Golden Scarab (pickup range).
- Progress (best time, relics, selections) is saved to `arcane.sav` next to the EBOOT.

## Files
game.c / game.h  - all game logic and drawing (platform independent)
psp_main.c       - PSP layer: GU sprite batching, controls, exit callback, 333 MHz clock
test_main.c      - desktop bot test harness (optional 5th arg = max out all spells to that level, godmode)
render_test.c    - desktop tool that renders one frame to a PPM image to eyeball visuals

## Building with GitHub (no local toolchain needed)
1. Create a repo and upload the contents of this folder to its root (game.c, psp_main.c, Makefile, `.github/`, ...).
2. Open the repo's Actions tab. The "Build PSP EBOOT" workflow runs on every push, or press "Run workflow".
3. When it finishes, open the run and download the `ArcaneEndless` artifact (a zip).
4. Copy the `ArcaneEndless` folder inside it to `ms0:/PSP/GAME/` on your memory stick.
5. Optional: push a tag such as `v1.0` and the EBOOT is also attached to a GitHub Release.
If the build fails, open the failed step's log and send me the error text.
