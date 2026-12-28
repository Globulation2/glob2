# Custom-game setup

## On this page

- [Behavior](#behavior)
- [AI behavior and rule corrections](#ai-behavior-and-rule-corrections)
- [Adding or tweaking a ruleset](#adding-or-tweaking-a-ruleset)
- [Reproduce verification](#reproduce-verification)

The native lobby has Map, Players & Teams, and Game Rules tabs. The fixed footer
keeps the match summary and launch action available while dense content scrolls.

## Behavior

Matches support up to **16 colonies and 16 controllers**. Shared human/AI control
uses two controller slots for one colony. Individual landscapes can impose lower
limits when their homes, resources or routes need more room.

- Start on a random map with four colonies in a free-for-all: you plus three Numbi AIs
  (the premade library, a tab away, preselects FourSquares1 the first time
  it is opened). A saved lobby restores whichever mode it was left in.
- Unix map libraries separate installed and user roots. Windows/shared-root
  installations show one combined library so shipped maps remain accessible.
- Select a premade map or generate a random world. Random maps start at
  256×256 unless saved settings say otherwise. Random previews appear
  automatically after a 500 ms edit debounce, with generation deferred during a
  drag or open choice menu. The displayed snapshot is the map that launches.
  Randomize, under the preview, rolls the same settings again with a new seed.
- The Map tab asks for the three things every random match needs. The landscapes
  fill its left side as a gallery of real maps at the current size and colony
  count, sorted alphabetically by localized name, under their tag filters;
  selecting one plays the map its card shows. Width, Height and Colonies sit under
  the preview on the right and are set separately, so maps can be rectangular.
  Landscapes that cannot be made at that size and colony count (checked up front,
  before any preview rolls) leave the grid for a collapsed group at its end;
  opened, each shows why and a button that switches to the nearest colony count
  or square size it supports.
- Windows too narrow for the gallery, phones included, show a Landscape card
  instead. It opens the same gallery as a sheet (`LandscapeGallery` is the one
  component behind both, and behind the editor's new-map picker), which adds
  Regenerate all (fresh seeds), Randomize parameters (every landscape's own
  controls drawn at random, redrawing any set the world refuses) and Reset to
  defaults. Use plays exactly the map shown: its seed, and the parameters it was
  rolled with, come back to the lobby.
- Customize, beside Randomize, opens the selected landscape's own parameters as a
  page of the lobby: Terrain, Resources and Layout on the left, the map they
  produce on the right (above them on an upright phone). Resource amounts are
  percentages of the landscape's own default (100). On/off switches are checkbox
  rows: click one, or press Space or Return while it has focus. Reset to defaults
  returns width, height, colony count and the landscape's controls to their
  defaults; Random parameters draws every one of the landscape's controls at random
  (size, colony count and workers stay). Some combinations make no map: a draw the
  generator refuses is redrawn on the spot, and one the world refuses is redrawn
  when the preview fails, up to six times, so the first set that generates a valid
  map is the one shown. Done keeps the edits; Cancel or Escape puts back the
  parameters the page opened with. Starting workers belong to Game Rules; premade
  maps retain authored units.
- Repeat map, last on the Customize page (and under a premade map's preview), tiles
  the map shown side by side. It keeps the roll, so the result is played as a
  premade map.
- Under a generated map's preview the lobby shows its start quality: the fairness
  (the worst colony's start over the best) and the score it ranked its candidate
  rolls by, with an (i) that opens the breakdown, one row per colony with what was
  measured (the walk to wheat and to wood, the ground's fertility, deposits and
  building sites within reach, distance from rivals), each factor's score and the
  weights.
- Each colony has a numbered color swatch, controller, AI/difficulty and team.
  You, AI, shared You + AI, and Closed are explicit choices. Shared control uses
  two of the sixteen controller records; the UI explains unavailable combinations.
- The Teams choice above the colonies offers every shape the open colonies can
  take: FFA, each two-team split from the most even down to one against all, and
  each split into three or more equal teams (8 colonies: 4 vs 4, 3 vs 5, 2 vs 6,
  one vs all, 2 vs 2 vs 2 vs 2). One against all, and the smaller side of an uneven
  split, are built around your colony, or the first open colony when you only watch
  ("Red vs all"), so testing one AI against the rest is a single choice. The
  selection is always read back from the alliances, never stored: changing
  controllers keeps the name, and teams set colony by colony read as their shape or
  "Custom teams". Online rooms use the same choice and names, plus Humans vs AI and
  without one against all. Reducing map capacity retains hidden assignments for a
  later larger map.
- AI for all computer colonies changes the strategy of every active AI or shared
  You + AI colony together. It shows Mixed when their strategies differ. Human,
  Closed and retained assignments beyond the current map capacity keep their
  strategies. Individual AI choices remain available below. A colony switched to
  AI later restores its own retained strategy. For an eight-Nicowar FFA, switch
  your colony to AI, then choose Nicowar in this shared choice.
- AI profiles explain strategy, strengths and suggested counterplay. Cortex is
  Medium difficulty. All eight native AI implementations are retained.
- All-AI matches launch live watching, with whole-map visibility, optional colony
  viewpoints, pause/speed/inspection, and no gameplay orders from the viewer.
- Game Rules starts from a ruleset (Standard, Quick clash, Blitz, Sandbox and the
  others in `content/data/rulesets.json`) and lets the player tweak any rule from there.
  - The tab names the ruleset and how many rules differ from it ("Blitz + 2
    changes"). Each changed rule says, in words, what the ruleset had ("Changed from
    Blitz: 8") and has a Reset; a second Reset restores the whole ruleset. Undoing an
    edit removes the change: the count is derived, not a sticky "Custom" state.
  - Summary, the default view, shows the Match rules and any rule set away from
    Standard or from the ruleset, and says how many others it leaves out. All rules
    shows every rule in four groups: Match, Start, Economy and Combat.
  - Windows at least 900 points wide list the rulesets beside the rules. Narrower
    ones show the current ruleset as a card that opens the list as its own screen;
    phones and short landscape screens also show All rules one group at a time.
    Segmented choices become menus when they would not fit on one line.
  - Turning Combat off dims the combat rules it makes moot and says so once, under
    Combat. A setup that cannot end (combat off, conquest only, no time limit, no
    probability victory) shows a warning, as does a 30-minute limit.
  - Session speed is restored when the match ends.
- Prestige victory and probability victory are independent rules. Disabling
  prestige victory prevents the prestige threshold from ending local, online or
  headless matches. Conquest can still eliminate a colony before every unit and
  building disappears, when it has no useful units or production capable of
  recovery; reserved feeding or healing protects a recovering colony.
- The in-game win/loss popup shows the outcome and its reason: colony elimination,
  opponents defeated, an allied victory, prestige, scenario rules, the time
  limit, or the win-probability threshold. The results screen uses the same reason;
  it can also explain when opponents left.
- When the sudden-death timer or prestige goal ends a match with non-allied teams
  tied for the most prestige among surviving colonies, the tied players and live watchers see **Draw**
  instead of a win. Allies that win together still see a win, and teams below the
  tie still lose. This is presentation only: the engine still marks every tied
  team as won, so saves, replays and result files are unchanged.
  Colonies nobody plays -- empty or locked seats in an online room, which run as
  AI `none` and stay alive and idle -- never share a win, so one player outlasting
  everyone else still sees a win; the platform records results by the same rule.
- [Experimental features](../experimental-features.md) are not lobby rules: they
  come from Settings → Experiments and are baked into the header of every game the
  lobby starts. When any are enabled the footer summary lists them, so a player
  sees what the match will carry.

The lobby automatically saves choices to `custom-game-settings.txt` in the game's
writable configuration directory, after edits and when leaving or starting a
match. Returning to the lobby or restarting the app restores map mode and library,
premade selection, all generator controls, controller/AI/team assignments
(including hidden colonies) and rules. Random mode
creates a fresh preview using the saved parameters; temporary maps and seeds are
not stored as preferences. Generator controls that have a field in the legacy
map descriptor are saved there; every other control, including every switch and
resource amount, is saved in an `options` section after it. Files written before
that section existed still load, with those controls at their defaults, and an
option the game no longer has is ignored. Missing premade maps retain the draft
and show the existing load error. Malformed or unsupported settings files, or an
option value outside its control's range, fall back to the normal four-player
setup. Writes replace the old file atomically.

Preference format 3 also retains every economy and combat rule, the starting unit
level and the time limit. Formats 1 and 2 remain readable; they did not store
these choices, so those rules load at their normal defaults. Format 4 counts the
colony records, format 5 adds custom AI library identities and format 6
probability victory. Format 7 stores the
ruleset's id instead of its English name: older files load "Quick clash", "Open
book" and "Last colony standing" as those rulesets and "Custom" as Standard, keeping
the saved rule values, so they show as changes. An id this build does not have also
loads as Standard rather than discarding the draft. Changing a rule only changes
that control; it must not implicitly toggle another.

## AI behavior and rule corrections

Native controllers retain their standard tuning, but remove unavailable training,
building upgrades, starvation recovery and combat plans from their decision process.
With no regrowth, farming plans cannot rely on replenishment. Healing, repairs,
swarm production and useful fruit behavior remain independent capabilities.
Peaceful conquest-only games may reach a tick cap without a winner. These gates
prevent unavailable work and impossible waits; they do not tune a new optimal
strategy or add a new victory strategy for each variant.

| Rule change | Planning assumption that changes | Capabilities retained |
| --- | --- | --- |
| Upgrades off | New schools, racetracks, swimming pools and barracks cannot improve units; higher training levels cannot unlock later phases | Initial construction, repairs, healing and the starting army's actual levels |
| Hunger off | Feeding capacity and starvation recovery cannot constrain expansion | Wheat delivery for swarm births, healing and useful fruit behavior |
| Peaceful mode | Attacks, military staffing and training investments cannot produce combat results | Economic expansion and existing prestige behavior |
| Regrowth off or scarcity increased | Empty catchments cannot recover without regrowth; renewable yield estimates must reflect scarcity | Searches for standing resources and production while finite stock remains |

Other modifiers retain existing tuning where the engine's effective statistics
already provide valid decisions. Instant construction and stockpiles do not create
new phase or training requirements. Fearless units, immortality, glass cannon and
building strength can change outcomes without requiring a separate strategy profile.

Turning **Upgrades** off now disables both unit training and building upgrades.
The stable rule id remains `unitTraining`; existing saves remain loadable, with
this rule's behavior intentionally broadened. Starting unit levels and existing
higher-level buildings are preserved. Units restored while walking to training
cancel the visit; those already inside leave without gaining levels. Native AIs
also release obsolete
training staffing and queued work. Cabino restores saved warrior reservations into
the same recruitment level used by its current no-upgrades decisions, so old
higher-level reservations can be released safely.

Two engine corrections accompany this behavior: farms with regrowth disabled
can harvest their final finite seed, and touch construction controls compare
against effective fortress HP when choosing between repair and upgrade. The
latter keeps healthy fortress buildings from appearing damaged.

When adding a rule, update planning and prerequisites inside each AI as well as
engine enforcement. `src/ai/AIRules.h` records shared capability checks;
JavaScript controllers can query effective match settings through `game.rules()`.
User scripts must use that information in their own strategy; engine enforcement
prevents disabled training and upgrades but cannot rewrite a script's plans.

Rule-aware planning must cover more than the final order: check utility scores,
budgets, staffing, construction prerequisites, phase transitions and restored
queues. Read capabilities from `GameHeader` or the controller observation instead
of adding saved rule state. Inactive gates must preserve default decision order
and random-number consumption. Add a regression for any newly impossible wait or
stale saved commitment, alongside authoritative engine checks.

## Adding or tweaking a ruleset

Rulesets live in `content/data/rulesets.json`, in display order. Each entry lists only the
rules it changes from Standard; every other rule keeps its Standard value. Blitz,
abridged:

```json
{
  "id": "blitz",
  "name": "[Blitz]",
  "description": "[ruleset blitz description]",
  "rules": { "speed": "2x", "workers": 8, "unitLevel": "veteran", "timeLimit": "45", "winProbability": "97" }
}
```

- `id` is stable: preferences store it, so renaming one resets players who chose it
  to Standard. `standard` must exist, change nothing, and is always listed first.
- `name` and `description` are text keys. Add each to `content/data/texts.keys.txt`, with
  English in `content/data/texts.en.txt`, a blank line in every other catalog and the key in
  `content/data/texts.pending.txt` (see the [UI framework](../../development/ui-framework.md)).
  `content/data/check_translations.py` fails on a key the file uses but the catalogs lack.
- Rule ids and values come from the registry in `src/game/rules/CustomGameRules.cpp`. Toggles
  take only `true`/`false` (`combat`, `hunger`, `revealTerrain`, `alliancesChange`,
  `instantConstruction`, `woundedRetreat`, `unitsCanDie`, `unitTraining`); `workers`
  takes 1 to 8; the others take an option id: `victory` (`prestige`, `conquest`),
  `timeLimit` (`off`, `30`, `45`, `60`, `90`), `winProbability` (`off`, `95`, `97`,
  `99`), `speed` (`1x` to `40x`, `max`), `unitLevel` (`standard`, `veteran`, `elite`, `legendary`), `stockpile` (`none`,
  `50`, `150`, `300`), `regrowth` (`normal`, `slow`, `very-slow`, `rare`, `none`),
  `glassCannon` (`off`, `x2`, `x3`) and `buildingStrength` (`normal`, `x5`, `x10`).
- The game skips an invalid entry and reports why on standard error; a file that
  does not parse loads only Standard. A `version` other than 1 is reported, and the
  file is still read. The `CustomGameSetup` harness requires the shipped file to
  load without errors and to use every rule in some ruleset.

Rulesets only choose values for rules that already exist, so adding or editing one
changes no simulation code and needs no `SIM_REVISION` bump. Online rooms carry
every rule except game speed, starting workers, unit level and probability
victory (`CustomGameRules::InRooms`); the room editor hides the ones it cannot
carry. A room reads as the first ruleset whose carried rules it matches, plus its
changes, so Quick clash reads as Standard and an unmatched room as "Standard + N
changes". A new *rule* is different: it needs a field in the setup and header, a
registry entry, save and replay versioning, and a simulation version bump.

Save/replay encodings are unchanged. Generated maps use owned temporary snapshots
outside the map library; saves and replays remain self-contained after cleanup.
All 32 non-English language tables include localized lobby labels, AI profiles,
and help text. Older English fallback labels were audited as well. Translations
were machine-assisted, edited in a separate three-agent review, and checked
for terminology, placeholders, paragraph structure, and bundled-font coverage.
They have not received human native-speaker review. Standard key legends,
proper names, and shared vocabulary remain unchanged. A regression test rejects new English
fallbacks outside the documented shared-vocabulary allowlist.

## Reproduce verification

Run from the repository root on a machine with the native dependencies:

```sh
python3 tools/dev_build.py -j8 release=1 engine-tests glob2
python3 test/run_tests.py --filter 'CustomGameSetup/*'
python3 test/run_tests.py --filter 'GameSpeed/*'
python3 content/data/check_translations.py --strict
python3 test/test_translations.py
python3 test/test_font_coverage.py
```

The custom harness covers model validation and restoration, canonical map catalog
identity, stable selection/scroll/focus, inline choices and dismissal, controller
limits, automatic previews/debounce, failure recovery, exact map serialization,
AI order routing, save/load and replay playback. The UI mode drives production
SDL event loops through human, shared-control and AI-only launches.

The Linux workflow runs the headless harness and native compact UI checks under
Xvfb. macOS desktop event injection was unreliable during development; see
[the automation guide](../../development/testing/lobby-automation.md) for the working SDL approach
and the distinction between game-side input coverage and physical OS input.
