# Contested Commons

**Contested Commons** (`contested-commons`, numeric ID 9) is a pastoral archipelago: small home islands
round one large island, the commons, that is about eight times a home's size. Homes can feed an
economy but have little room and little stone. Everything worth more is on the commons, and every
colony has its own causeway to it.

## How it plays

- **Rivals meet inland.** Each colony walks its own causeway to its own landing, so the first contact
  is over the commons' patches, not on a shared bridge.
- **No causeway can be walled shut.** The paved deck runs down the middle of a mud bank. The deck is
  quick and can be built on; the mud is slow and cannot, so there is always a way past.
- **A held landing can be flanked.** The commons' coast is cliff, broken by the landings and by a sandy
  cove between each two of them. Swimmers come ashore only there. On a coast too crowded for a cove
  between every two landings, such as eight colonies at 128×128, there are none.
- **No corner has everything.** The commons is a patchwork of wheat fields, copses, orchards, quarries,
  ponds and open ground, joined by paved lanes.
- **Homes match.** One home design serves the whole map, with the same crops, stone and room for
  everyone. Only the outer coast differs, at equal area.

## What the terrain does

| Ground | Where | Rule used |
| --- | --- | --- |
| Boardwalk, overgrown road, brick (Paths) | Causeway decks, lanes, the yard round each swarm | One and a half times the speed, open to building, no crop grows on it |
| Mudflat (Rough) | Causeway banks, landings, ditches round fields and copses | Slow, no building; holds a crop in without slowing it |
| Cliffs (Obstacles) | The commons' coast | Nothing passes or shoots through |
| Ridge rock (Ridges) | Beside each landing, quarry knolls | Nothing passes, towers shoot over |
| Loam (Fertile) | The heart of each field, pond margins | Crops regrow away from the sea |
| Lush grass, pale sand | Homes, fields and orchards; beaches | Look, and a shore for algae |

Wood spreads without limit where it can, so every field and copse is shut in by a ditch or a lane two
vertices wide, and so is the copse of every home with a radius of 16 tiles or more.

## How it is built

`src/map/generator/generators/ContestedCommonsGenerator.cpp`; the comments on the constants record why
each value was chosen.

| Stage | What happens |
| --- | --- |
| Budget | Homes at even steps round an oval commons. When they don't fit, the commons and the moat shrink first, then the homes; a ring too short for its homes grows the commons instead. |
| Homes | A cove, a spring or a brook, stamped by quarter turns to face the commons. The outer rim wanders at equal area. |
| Coast | Cliffs, one landing and causeway to each colony, coves between them. |
| Patches | Warped cells, usually 9 to 28 of them. More colonies get more and smaller patches. |
| Deal | The roles are dealt and improved by swaps, for even walks from every landing to the nearest wheat, wood, stone and fruit, and for neighbours that differ. |
| Lanes | Every landing is joined to the middle along the patches' borders, with some extra loops. |
| Ground | Loam hearts, knolls, ponds, ditches, then the islets. |
| Look | `paintClimate` paints the temperate look over the finished rules. |
| Resources | Matching home kits, then the patches, moat algae and islets. |

`validateWorld` refuses a map unless every colony walks to the commons and to the next colony by a
causeway that cannot be built shut, swimmers enter only by landings and coves, homes are stocked alike,
no crop can leave its patch, and the longest inland walk for one of every kind of resource is at most
twice the shortest plus 12 tiles.

## Controls

Measured at 256×256 with 4 colonies: two seeds, every other control at its default (low / default / high).

| Control | Range (default) | Effect |
| --- | --- | --- |
| Home island size | 20–35 (25) | Home radius 20 / 25 / 33 tiles; the commons and the moat scale with it. |
| Commons size | 250–500 (400) | Commons 6.0k / 15.4k / 24.2k tiles. Grows past the setting when the homes need a longer ring. |
| Moat width | 20–50 (35) | 8 / 14 / 20 tiles, never less than 6, which a level 3 tower cannot cross. |
| Moat bridges | on / off (on) | Off, nothing crosses the moat: the commons is reached by swimming. |
| Causeway width | 3–7 (3) | The deck, on a mud bank wider still. |
| Home design | Random, Cove, Spring, Brook | The home's own water. Homes under 12.5 tiles in radius have none. |
| Home crops | 50–150% (100) | Home wheat 98 / 197 / 296 tiles. Small homes hold no more than fits beside the town. |
| Commons centre | Random, Quarry, Lake, Orchard, Open ground | The middle patch. |
| Patch size | 50–200% (100) | 43 / 21 / 11 patches. |
| Waviness | 0–60 (40) | How far the patches' borders wander. |
| Open ground | 0–60% (20) | 4×4 building sites 4.5k / 6.4k / 9.9k. |
| Quarries, Orchards, Ponds | 0–6 (2, 3, 2) | Patches of each, up to three in ten; open ground and a quarter for crops come first. |
| Pond size | 50–175% (100) | |
| Fertility | 0–100 (50) | The loam in each field. |
| Paved roads | on / off (on) | Off, the borders keep their ditches but no lanes. |
| Loops | 0–100% (10) | Extra lanes along borders: 1.4% / 1.6% / 3.7% of the map. |
| Ditches | on / off (on) | Off, crops spread from patch to patch. |
| Coves | 0–3 (1) | Between each two landings; twice as many with two colonies, three times with one. |
| Cliff walls | on / off (on) | Off, the whole coast is open and there are no coves. |
| Islets | 0–2 (1) | To each colony, with a little stone and wood, only where every colony's fit. |
| Jagged coastlines | on / off (on) | |
| Wheat, wood, stone, algae, fruit amount | 0–300% (100) | The commons' and the sea's; home kits are not scaled. |

Bridge count is retired: old requests that name it still load, and it does nothing.

## Limits

- **64×64 is too small for more than two colonies.** Three or four are often refused, six or more
  always. 128×128 and up take up to twelve.
- **Long strips are uneven.** The colonies at the ends of a 512×128 map walk further, and with a small
  commons most such maps are refused.
- **Holding a landing is untested by AIs.** They cross the causeways and settle the commons, but none
  garrisons a landing.

## Verification

The source definition and its world validator define accepted settings and finished-map guarantees. Run
the focused `MapGeneratorDefaults` contracts, inspect small maps, large maps and rectangles, then play
populated games with complete seat rotations. See [generator verification](verification.md).

## Implementation source

[ContestedCommonsGenerator.cpp](../../src/map/generator/generators/ContestedCommonsGenerator.cpp) owns this landscape's construction, controls and validation.
See the [catalog](catalog.md) for its stable command and legacy IDs.

Related: [map generators](README.md).
