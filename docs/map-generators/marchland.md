# Marchland: drawn country, solved rope

## On this page

- [The play contract](#the-play-contract)
- [What is drawn and what is solved](#what-is-drawn-and-what-is-solved)
- [What the search buys](#what-the-search-buys)
- [Envelope](#envelope)
- [What the controls do](#what-the-controls-do)
- [Cost and limits](#cost-and-limits)
- [Play test against revision 4](#play-test-against-revision-4)
- [What has not been done](#what-has-not-been-done)
- [Implementation source](#implementation-source)

## The play contract

Your homeland supplies the opening economy. A collar of barren ground contains its crops; beyond
it, the commons has grass, sparse wheat and wood, room to expand and one landform that shapes how
it is crossed. The prizes on the rope give colonies reasons to cross that collar: fruit groves,
stone quarries and oases. The search places each prize near a front between two colonies and limits
the difference in how many prizes, and how many of each kind, each colony can contest. These
walking cost checks do not establish equal starting economies or equal chances of winning.

Revision 5 ("Marchland 2.0") rebuilt the homelands, the look, the middle and the envelope and kept
the idea: drawn country, solved rope. Saved revision-4 seeds make different maps.

## What is drawn and what is solved

This is the point of the map, and the reason it exists alongside [Even Ground](even-ground.md),
which solves its terrain outright.

**Drawn, entirely from the shared toolkit** — because construction reaches these, and a search would
be a worse way to get any of them:

| Property | How |
|---|---|
| Spread-out homes | Farthest-point spread by straight-line distance over the mainland, jostled without closing on a neighbour |
| Equal homeland areas with irregular borders | Each colony claims the ground nearer to it than to any other by a margin, measured through a lobed distance field; every homeland is then cut to the same tile count |
| A march between homelands | The margin of that claim, so two homelands never share a border |
| A swarm at a depth inside each homeland | `regionHome`, the depth in proportion to the homeland |
| A private lake for each colony | `growLakeBeside`, sized to the homeland; a stamped pond when no lake will grow; the final check requires nearby water |
| Ambient fields that leave a clear town to build in | `plantCoverShare` outside a paved town core |
| One landform in the commons | See below |

**Solved** — one decision, because it is the only one construction cannot reach: *which candidate
sites in the march become the prizes.* That is a constraint over an N-colony by K-prize matrix of
walking costs on asymmetric ground with lakes, rock and borders in the way. It is scored with the
engine's own cost model (`Contact.h`) on the finished map, and it is cheap: each colony's cost field
is flooded once, so a move is a table lookup.

The `levelling` slider is how many moves that search gets, so its worth is measurable rather than
asserted.

### The look

Mechanics are drawn in the catalogue's canonical types and looks are composed last, so one upgraded
look serves every seed: lush grass on the homelands, a barren collar (buildable, and it stops crops
spreading as sand did), paths on fords, paved town cores, ridge rock with a scree skirt on ranges.
Lakes stay shallow throughout: deep water slows swimmers and nothing here wants that.

### One landform a seed

Each seed draws one landform for the commons, and the `landform` control pins it. A landform that
finds no room falls through to the next in the order range, lake chain, woodland, and the fallback is
recorded (`marchland.landform.no-room.*`).

| Landform | Construction | What it does to the middle |
|---|---|---|
| River | A closed wandering bed, chosen before the homelands are claimed and barred from them; both orientations and fourteen beds are rated on keeping out of the towns and touching the colonies evenly. `fordsToRejoin` keeps the country in one piece and extra fords are spread along it | A wall with crossings |
| Mountain ranges | A contour band of the relief field in the inner commons, broken by gaps, through `wallRanges`; passes are cut at the lowest saddles and every ridge wears a scree apron | Rock to go round or through a pass; towers shoot over it |
| Lake chain | Lakes strung along the fronts between homelands, parted by necks of land | Few, plain ways across |
| Woodland | A belt of dense wood along the fronts | A middle that is cleared over the game rather than crossed |

Over 120 seeds each, every seed got a landform and none failed:

| 120 seeds | River | Mountain ranges | Lake chain | Woodland |
|---|---|---|---|---|
| 256×256, 4 colonies | 27 | 40 | 24 | 29 |
| 128×128, 2 colonies | 32 | 35 | 24 | 29 |
| 128×128, 4 colonies | 22 | 44 | 25 | 29 |

The draw is even, so the surplus of ranges is the river's refusals: a river is refused when barring
its bed would cut a homeland below three quarters of its promised size.

The country stays one walkable piece under every landform, and the rope's candidates and the final
check are measured on the finished ground, so a landform cannot leave a prize uncontested without
the map being refused.

### Three kinds of prize

A mixed rope strings groves, quarries and oases in the proportion 2 : 1 : 1, starting with a grove;
`prize-mix` pins one kind.

- **Grove**: fruit, planted on every other tile so it is not a wall. Fruit grows nowhere else.
- **Quarry**: a face of stone about twice a home's own.
- **Oasis**: a pond in the dry march with wheat round it, which the pond keeps regrowing.

The search scores how evenly the colonies contend for the whole rope and for each kind, so a colony
that fights for as many prizes as its neighbour but for none of the groves counts as short. The
final check reads the prizes back off the finished map (fruit, stone on unowned ground, water the
design did not draw) and holds each kind to the same tolerance.

## What the search buys

Median of 16 seeds, in walking steps. *Contest* is how much nearer the closest colony is to a prize
than the next one along. *Share* is how unevenly the colonies' walks to the whole rope come out.
Each cell is dealt → solved.

| levelling | 256×256, 4: contest | share | 128×128, 4: contest | share | 128×128, 2: contest | share |
|---|---|---|---|---|---|---|
| 0 (dealt at random) | 8 → 8 | 15.5 → 15.5 | 8 → 8 | 8.5 → 8.5 | 8 → 8 | 3 → 3 |
| 20 | 8 → 6 | 15.5 → 0 | 8 → 3 | 8.5 → 0 | 8 → 1 | 3 → 0 |
| 50 | 8 → 5 | 15.5 → 0 | 8 → 3 | 8.5 → 0 | 8 → 0 | 3 → 0 |
| 100 (default) | 8 → 3 | 15.5 → 0 | 8 → 2 | 8.5 → 0 | 8 → 0 | 3 → 0 |

The dealt contest is lower than revision 4's 32 because only contested ground is a candidate at all;
what the search now buys is mostly the share: who gets to fight for how much.

The search counts contenders twice, within the contest margin and within the final check's wider
tolerance. Counting only the first, a rope it called level was refused by the check on a quarter of
seeds with eight colonies on 128×128.

The homelands have equal area, a lake sized alike and the same opening kit, but their finished
economies can differ. Growth potential within 48 steps of a swarm (`growth_potential.c`, 8 seeds)
is level with revision 4: 108 against 112 at 256×256 with four colonies, 153 against 142 at 128×128
with two, 123 against 130 at 128×128 with four. Within 24 steps it is 39 against 46, 44 against 46
and 34 against 31: a little lower where the paved town core takes the nearest ground.

## Envelope

Swept over seven shapes (64², 128², 256², 512², 64×256, 512×128, 128×512) against 2–8 colonies, four
seeds a cell: of 196 attempts 171 made a valid map, 24 were refused up front and one failed late
(64×256 with three colonies, one seed, the rope not shared out). Refused up front:

- fewer than two colonies (a march needs a country on each side);
- fewer than 2000 tiles of map per colony.

Revision 4 needed 3000 tiles a colony and refused maps longer than 2:1 with fewer than six colonies.
What moved the floor, each found by a failing sweep:

- **Homes spread by the distance the homelands are claimed by.** Spread by the walk, two colonies
  could land a lake's width apart; one crowded colony's claim then set every homeland's size (66
  tiles against a promised 3343 on one seed with eight colonies).
- **Home quarries kept wholly on the homeland.** A clump seeded at the edge of a small homeland
  spilled into the march, where stone is a prize only its owner reaches first.
- **Home lakes and swarm depths in proportion to the homeland**, with a stamped pond as the last
  resort.

Measured at 12 to 36 seeds a cell, 2048 tiles a colony (64×64 with two, 128×64 with four, 128×128
with eight) made a valid map on every seed; 1820 (128×128 with nine) on eight of twelve, short of
water again. Long maps with two to four colonies (512×128, 128×512, 256×64, 64×512) passed twelve
seeds of twelve.

## What the controls do

Every value of every control, eight seeds each at 256×256 with four colonies, plus both extremes on
a small, a large and a rectangular map: 925 maps, 923 valid. The two failures were 512×512 with six
colonies at `prizes` 12 and at `wood-amount` 300, the rope not shared out. Each control was given a
claim to answer, checked as a rank correlation against the value:

| Control | What it should move | ρ | Range |
| --- | --- | --- | --- |
| `prizes` | prizes strung on the rope | +1.00 | 2 → 12 |
| `march` | tiles of no-man's land | +0.90 | 27,472 → 43,119 |
| `march` | largest finished homeland | −0.93 | 8,279 → 3,692 |
| `levelling` | how unevenly the rope's walks are shared | −0.63 | 16.5 → 0.0 |
| `lakes` | water share | +0.94 | 2.7% → 26.2% |
| `wheat-amount` | wheat tiles | +0.94 | 88 → 27,265 |
| `wood-amount` | wood tiles | +0.89 | 72 → 18,273 |
| `stone-amount` | stone tiles | +1.00 | 45 → 187 |
| `fruit-amount` | fruit tiles | +1.00 | 3 → 135 |

![What each Marchland control does](images/constraint-solved/marchland-controls.png)

`march` sets the middle of the range a seed draws its homeland share from, so it is the size of the
commons rather than a minimum gap: the no-man's land grows by 57 per cent across the slider, against
12 per cent in revision 4. Prizes are planted by count rather than to a radius, so every step of
`stone-amount` and `fruit-amount` is a different map; in revision 4 thirteen steps landed on four
or five. The resource controls preserve the opening kit, and at zero a prize keeps one deposit
rather than vanishing.

`levelling` at 0 turns the rope search off outright, and the finished-world check is relaxed to
match, because a map that was never promised a level rope is not a broken one.

![Marchland landforms and seeds](images/constraint-solved/marchland-seeds.png)

## Cost and limits

- About 0.1 s at 256×256 with four colonies and 0.5 s at 512×512 with eight, on a perf build.
- **Not promised**: equal expansion room, equal defensibility, or equal starting economy beyond the
  equal area, lake and kit each colony is built with.
- Small crowded maps draw fewer rivers: a bed has to clear every homeland.
- A lake chain follows the fronts between homelands, and on a small map with four colonies the
  fronts are short and straight, so the chain can read as ruled.

## Play test against revision 4

Revision 5 against the revision-4 build, each on its own six maps (seeds 2001 to 2006) at 128×128,
with `tools.tournaments`: Nicowar, Cortex, Cabino and Maxima, every duel pairing from both starts and
both team slots (144 games a revision), and four-way games in four seatings on each of four
rotations (96 a revision). Games stop at a 95 per cent win probability; scores are the adjusted
win-probability trajectory score. *Start bias* is how far a start's mean score, over games that give
every AI that start equally, lies from an even share; the interval resamples maps.

| | Revision 4 | Revision 5 |
|---|---|---|
| Duels: start bias (even share 0.50) | 0.076 [0.050, 0.098] | 0.082 [0.068, 0.097] |
| Duels: swapped pairs won by the same AI / by the same start | 55 / 14 | 57 / 13 |
| Duels: median length, ticks | 27,650 | 24,866 |
| Duels: units and buildings a colony at the end | 120 / 24 | 120 / 24 |
| Four-way: start bias (even share 0.25) | 0.026 [0.015, 0.039] | 0.034 [0.021, 0.052] |
| Four-way: median length, ticks | 46,082 | 39,938 |
| Four-way: games reaching the 90,000-tick cap | 10 of 96 | 17 of 96 |
| Four-way: units and buildings a colony at the end | 82 / 19 | 85 / 20 |

The two revisions are not told apart by this: every interval overlaps, the AIs rank the same on
both (Maxima far ahead) and they build the same economy. So the new middle costs the AIs nothing
measurable in fairness or economy, and it is not shown to help them either. Six maps a revision is
a small sample, the AIs do not play for prizes or passes as a person would, and whether prizes
change hands is not something the results record.

## What has not been done

- No human play, so whether the rope produces back-and-forth, and whether each landform makes a
  better middle, is untested beyond the AI games above.
- The number of passes and fords is constrained only by the rope check, not by anyone playing
  across them.
- Map fingerprints checked on macos-arm64 only; this generator uses floating-point scoring
  throughout and cross-platform identity is not promised.

## Implementation source

[MarchlandGenerator.cpp](../../src/map/generator/generators/MarchlandGenerator.cpp) owns this landscape's construction, controls and validation.
See the [catalog](catalog.md) for its stable command and legacy IDs.

Related: [map generators](README.md).
