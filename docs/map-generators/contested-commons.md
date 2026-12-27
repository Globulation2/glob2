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
  cove between each two of them. Swimmers come ashore only there.
- **No corner has everything.** The commons is a patchwork of wheat fields, copses, orchards, quarries,
  ponds and open ground, joined by paved lanes.
- **Homes match.** One home design serves the whole map, with the same crops, stone and room for
  everyone. Only the outer coast differs, at equal area.

## What the terrain does

| Ground | Where | Rule used |
| --- | --- | --- |
| Boardwalk, overgrown road, brick (Paths) | Causeway decks, lanes, the yard round each swarm | Twice the speed, open to building, no crop grows on it |
| Mudflat (Rough) | Causeway banks, landings, ditches round fields and copses | Slow, no building; holds a crop in without slowing it |
| Cliffs (Obstacles) | The commons' coast | Nothing passes or shoots through |
| Ridge rock (Ridges) | Beside each landing, quarry knolls | Nothing passes, towers shoot over |
| Loam (Fertile) | The heart of each field, pond margins | Crops regrow away from the sea |
| Lush grass, pale sand | Homes, fields and orchards; beaches | Look, and a shore for algae |

Wood spreads without limit where it can, so every field and copse is shut in by a ditch or a lane two
vertices wide.

## How it is built

`src/map/generator/generators/ContestedCommonsGenerator.cpp`; the comments on the constants record why
each value was chosen.

| Stage | What happens |
| --- | --- |
| Budget | Homes at even steps round an oval commons. When they don't fit, the commons and the moat shrink first, then the homes; a ring too short for its homes grows the commons instead. |
| Homes | A cove, a spring or a brook, stamped by quarter turns to face the commons. The outer rim wanders at equal area. |
| Coast | Cliffs, one landing and causeway to each colony, coves between them. |
| Patches | Warped cells, 9 to 28 of them. More colonies get more and smaller patches. |
| Deal | The roles are dealt and improved by swaps, for even walks from every landing to the nearest wheat, wood, stone and fruit, and for neighbours that differ. |
| Lanes | Every landing is joined to the middle along the patches' borders, with some extra loops. |
| Ground | Loam hearts, knolls, ponds, ditches, then the islets. |
| Look | `paintClimate` paints the temperate look over the finished rules. |
| Resources | Matching home kits, then the patches, moat algae and islets. |

