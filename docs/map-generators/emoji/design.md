# Emoji

## On this page

- [The two modes](#the-two-modes)
- [Controls](#controls)
- [Colour is a palette of rules](#colour-is-a-palette-of-rules)
- [Monument](#monument)
- [Island](#island)
- [Play contract and limits](#play-contract-and-limits)
- [Balance validation](#balance-validation)
- [Adding a character](#adding-a-character)
- [Reproduction](#reproduction)

Emoji draws one character in full colour from the terrain catalogue. Revision 14 replaced the
grass, sand and water drawings of revision 13 and their outline styles.

## The two modes

| Mode | What it is | Where colonies live |
| --- | --- | --- |
| **Monument** | The character stands on an island in a round lagoon at the middle of the map. A paved ring road circles the lagoon, boardwalk bridges cross it, and grass islets beside each bridge hold the prizes. | In identical homes in the country outside the ring |
| **Island** | The character, drawn larger, is the only land in a sea that deepens offshore. Features inside it are lakes. | On the character, at sites chosen on the finished art |

Both outline styles of revision 13 are gone. The inverse outline seated every colony on a rim
ribbon a dozen tiles wide, and the start beside a facial-feature junction lost every rotation
game; the regular outline is what Monument's lagoon and bridges now do.

## Controls

The character and the mode default to **Random**. Each resolves from its own named map-seed
stream, so the same seed and request reproduce the same map, and the resolved choices are in the
JSON telemetry (`emoji.character`, `emoji.mode`). Changing abundance does not reroll the drawing,
the roads or the homes.

| Control | Values |
| --- | --- |
| `character` | 0 Random; 1 Smiley; 2 Sad face; 3 Winking face; 4 Surprised face; 5 Heart eyes; 6 Sunglasses; 7 Heart; 8 Star; 9 Neutral face; 10 Sleeping face; 11 Grinning face; 12 Kissing face; 13 Angry face; 14 Tongue out; 15 Skull; 16 Flower; 17 Four-leaf clover; 18 Teardrop; 19 Cloud; 20 Gem; 21 Apple; 22 Speech bubble; 23 Shield; 24 Sun; 25 Crescent moon; 26 Fire; 27 Pumpkin; 28 Ghost; 29 Mushroom; 30 Snowman; 31 Watermelon |
| `inverse` | The mode: 0 Random; 1 Monument; 2 Island. It keeps revision 13's id and values: Regular became Monument and Inverse became Island. |
| `crossings` | Monument's bridges: 2, 4 (default), 6 or 8, rounded to a whole number per colony and never fewer than one each |
| `outline` | Retired: read by nothing and shown nowhere. It stays registered because a saved request that names an unknown option is refused. |
| resource amounts | Ambient wheat, wood, stone, algae and fruit; 100% is normal |

An explicit `character` stores its position in the list, so new characters are appended.

## Colour is a palette of rules

Every terrain look is also a rule, so a character's colours decide how it plays. The glyph table
(`EmojiGlyphs.cpp`) gives each character up to four layers, each in one look:

| Layer | What it is |
| --- | --- |
| Body | The silhouette |
| Rim | The body within a set distance of its own edge (the faces' yellow band) |
| Ink | Eyes, mouths, facets, seeds |
| Accent | A second colour: a tongue, a leaf, a stem, a molten heart |

The design is drawn in the canonical terrain of each look's rule group, every placement and
repair reads that, and the looks are painted last (`writeLayeredTerrain`). No palette uses two
looks of one group, and the lagoon's beach, the ring road and the country take the character's
own sand, paving and grass where it has one, so a map holds one look per rule group. That is why
the skull's ring road is white and the clover's country is lush. A bridge's boardwalk is the one
exception. The contract checks the rule on every character in both modes.

Three choices are worth knowing before changing a palette:

- **The faces.** Plain sand is the catalogue's only emoji yellow, and nothing can be built on
  sand. A face is a band of sand, 22% of the radius wide, round a core of weathered sandstone
  (Barren: buildable, and the nearest buildable look). The eyes and mouth are pumice, the
  walkable black.
- **Nothing grows on most characters.** Barren, paved, sand, rough and ice ground hold no
  deposit. Only the clover's leaves, the watermelon's rind and a few stems are Fertile. The
  prizes are therefore on [islets](#monument), not on the drawing.
- **Lava and ice are rules too.** The heart's and the fire's molten middles cannot be walked,
  and the teardrop and the gem are ice, which is slow and wears units down.

In Island mode the body is grass that colonies live on, in the grass look nearest the
character's colour (dry grass for the yellow characters), inside a beach of the palette's sand.

## Monument

The character's radius is 24% of the map's width. Round it lie, in shares of that radius, the
lagoon (to 1.22), the lagoon's beach (to 1.25) and the ring road (at 1.34).

**Homes** stand evenly round the ring at one distance from the middle. The map wraps, so a home
far out along an axis is a short walk across the seam from the home opposite; in the first
version, with homes halfway to the seam, four colonies had a neighbour 46 tiles away and the
two seam neighbours fought each other out of every rotation. The phase and the distance are now
the pair that keeps the nearest two homes farthest apart, across the seam as well as round the
ring (about 120 tiles for four colonies at 256, 89 for eight; `emoji.homes.nearest-neighbour-tiles`).
Every home is the same: grass 16 tiles round the swarm, a paved core of six, a pond ten tiles
away, 48 wheat and 48 wood either side of the pond and stone beyond it. All homes of a map face
the same way, because AIs scan along the map's axes and mixed facings made colonies grow
unevenly on other landscapes. A paved spur joins each home to the ring road.

**Bridges** are keyed to the homes. Every colony has one where its spur meets the ring, and the
`crossings` setting adds the same number between each pair of neighbours. A bridge runs inward
to the first of the character's ground a unit can stand on. Where the character is hollow on
that side (the crescent moon's bay), the bridge carries on through the middle to the far side.
A map whose bridges cannot all land is refused.

**Prize islets.** Either side of each bridge is a grass islet up to six tiles in radius, as big
as the lagoon is wide there and never closer than two and a half tiles to the character or the
bank. The clockwise islet holds a fruit grove and the other a stone heap. The islets make every
character worth crossing to, whatever its own ground can hold.

**The country** outside the ring has ambient wheat, wood, stone and fruit, and ponds on a ring of
sites beyond the homes wherever one is clear of every home, so the hinterland is watered.
Revision 13's country was dry, and Maxima starved on it. With eight colonies at 256 the homes
fill the country and only their own ponds remain.

## Island

The character's radius is 38% of the map's width. The beach follows the sea only, two and a half
tiles wide by straight-line distance; lakes keep grass banks. The sea deepens eight tiles out.

Starts are chosen on the finished art and change no corner of it. A site needs roomy grass on
the largest land component within 14 steps of water, fertile grass round the town, and grass on
at least two fifths of the ground within twenty tiles, which keeps colonies off tails, stems and
points. Sites are dispersed, moved up to ten tiles to the best nearby growing ground and
building room, kept 28 tiles apart, and dealt to teams at random.

Each colony gets 48 wheat and 48 wood on fertile ground within 24 steps (at least 24 of each
must fit or generation fails with an explanation), including at 0% abundance, plus a close
supply of 24 wheat and 16 wood within ten steps. A six-tile clearing round the swarm takes no
crops and ambient deposits keep ten tiles away. After the ambient fields are planted, the
cramped-start repair clears deposits, never terrain, to find 48 building origins near each
colony, and the crop guarantee is checked again.

## Play contract and limits

Square maps of 256 and 512 tiles with one to eight colonies. Smaller maps and rectangles are
refused with an explanation. One colony is useful for exploring; combat needs two.

The validator rebuilds the design and compares every terrain vertex, looks included. It then
requires at least 32 free building origins and both crops within 24 steps of each colony, and
that every colony's workers can walk to the first colony's. A bridge plank turned to water, a
hole in an island and a filled home pond are each refused, and 2,000 growth passes close
nothing: roads and bridges are paved, and nothing grows on paving.

Known limits:

- Monument's homes are identical, but the character is not symmetric. A colony facing a hollow
  or a point has a longer bridge than one facing a broad side.
- Island seats are searched, not constructed. Opening crops are equal; expansion land is not.
- A long thin body seats Island colonies in a chain. On the crescent moon with four colonies one
  middle seat, 65 tiles from its neighbour, was eliminated in 13 of 16 rotation games and won none.
  Prefer Monument, or fewer colonies, for a fair game on the moon.
- Cortex and Cabino overgrow a small island and collapse late on Island (final populations of a
  few dozen on the moon and the clover). Revision 13 showed the same collapse; it is an AI
  behaviour, not a start.
- The sun's rays and the fire's tip can still seat an Island colony on a point when the body is
  small.
- Colour follows the catalogue. There is no buildable yellow, no walkable red brighter than
  laterite, and the only walkable blue is ice.

## Balance validation

Generation checks and populated play answer different questions. Check both modes separately,
with complete seat rotations and resource extremes, and distinguish capped matches from decisive
ones. Reproduce measurements against the current engine and AIs; see
[generator verification](../verification.md) and the
[fairness tournament](../fairness-tournament.md).

Revision 14 was checked with four colonies at 256, one map seed, full seat rotations and four
AIs (16 games a map). Monument's most eliminated start went out in 7 of 16 games on the smiley,
4 on the moon and 5 on the clover, and no start was weakest for every AI. Island's weakest start
went out in 9 of 16 on the smiley (11 on revision 13) and 6 on the clover (12 on revision 13),
with mean peak populations about 70% higher than revision 13's.

- Island seats are searched, not constructed. Opening crops are equal; expansion land is not.
- A long thin body seats Island colonies in a chain. On the crescent moon with four colonies one
  middle seat, 65 tiles from its neighbour, was eliminated in 13 of 16 rotation games and won none.
  Prefer Monument, or fewer colonies, for a fair game on the moon.
- Cortex and Cabino overgrow a small island and collapse late on Island (final populations of a
  few dozen on the moon and the clover). Revision 13 showed the same collapse; it is an AI
  behaviour, not a start.
 cannot sustain a colony, an AI stalls on the paved or barren
ground, a bridge or the ring road closes, the character becomes unreadable, or one start keeps
winning whoever plays it. When an AI misreads the map's rules, fix the AI, not the map.

## Adding a character

Add a row to `kGlyphs` in `EmojiGlyphs.cpp`, last in the table, with a silhouette function, an
optional features function and a palette, and add its label to the translation catalogues.

- Draw in units of the radius with y downward, inside the unit circle.
- Keep ink and accents inside the body unless they are meant to be land of their own (a stem).
  In Island mode ink inside the body is a lake and ink outside it is land.
- Use one look per rule group across body, rim, ink and accent. `paletteIsOneLookPerGroup`
  tests a palette and the contract tests the finished map.
- Give yellow characters `DRY_GRASS` as the Island look.
- Render both modes and run the contracts (`GLOB2_CONTRACTS=emoji`), which read the character
  count from the table.

## Reproduction

```sh
python3 tools/dev_build.py perf=1 glob2 engine-tests map-generator-golden-test
build/linux/client/perf/src/glob2 map generate emoji --seed 7 --teams 4 \
  --set character=1 --set inverse=1 --output artifacts/emoji/smile.map \
  --report-file artifacts/emoji/smile.json
build/linux/client/perf/src/glob2 map render artifacts/emoji/smile.map.gz \
  --output artifacts/emoji/smile.png
GLOB2_CONTRACTS=emoji build/linux/client/perf/test/glob2-engine-tests \
  --test-case="catalog generation contracts*"
```

`map render` draws the map with the game's own renderer, which is the only view that shows the
looks. Keep the request JSON beside a saved map; the map alone does not retain the generator's
options or telemetry.

Related: [map generators](../README.md).
