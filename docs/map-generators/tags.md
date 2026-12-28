# Landscape tags

Every playable generator carries catalog tags in its `GeneratorDefinition::tags`, each
`category:value`. The landscape picker builds one filter per category from them, and
`glob2 map generators --format json` and `glob2 info catalog --format json` list them. The first
also lists the vocabulary as `tagVocabulary`, which [the gap analysis](tag-gaps.md) reads.
The vocabulary lives in
[GeneratorTags.h](../../src/map/generator/core/GeneratorTags.h); a built-in generator
that uses an unknown tag, or misses a required category, fails the registry test.
Imported JavaScript packages may use any `category:value`.

Tags describe a map made with the generator's **default controls** at 256×256 with four
colonies. A control that can remove a feature does not remove its tag. Maps wrap at the
edges, so "the centre" means the focal middle of the layout as the preview shows it.

When a default control is Random between variants that would be tagged differently, a
single-valued category takes the value most default maps show, and `feature` lists what
any default variant can produce.

## Required categories

Each playable generator has every one of these.

| Category | How many | Values |
| --- | --- | --- |
| `terrain` | one | The overall theme. `natural` reads as wilderness; `urban` as streets, plots, canals or other built ground; `arena` is an evidently designed, symmetric battleground; `stronghold` is built around fortified positions to besiege; `novelty` is a shape, picture or joke. |
| `style` | one or more | How it plays. `wide-open` has broad land and long fronts; `tight-building` makes building room the constraint; `sprawling` spreads a colony over many separate pockets or islands; `expansion` rewards claiming more land or resources over time; `siege` is about breaking prepared defences; `fortified` gives homes ready-made defences. |
| `water` | one | Share of the map that is water. `scarce` under 5%, `moderate` 5–25%, `abundant` 25–50%, `dominant` over 50%. |
| `land` | one | Whether colonies share a landmass. `connected`: every colony starts on the same landmass. `shared-islands`: several landmasses, and at least two colonies share one. `separate-islands`: every colony starts on a landmass of its own. Water decides this; forest or stone in the way does not. |
| `access` | one or more | How a colony reaches its rivals at the start. `open`: broad land fronts. `chokepoints`: land routes pinched by passes, gates, bridges, fords, corridors or causeways. `swimming`: some or all rivals can only be reached across water. `clearing`: some or all rivals can only be reached by cutting through forest, wheat or other resources. |
| `homes` | one | The ground a colony starts on. `open`: nothing marks where one colony's land ends. `defined`: terrain gives each colony a recognisable territory of its own (a valley, basin, island, cell, plot or wedge). `walled`: the home is enclosed by walls or an equivalent hard barrier with a few entrances. |
| `center` | one | What the middle of the layout is. `none`: nothing distinguishes it. `prize`: resources concentrated there for colonies to fight over. `open-ground`: shared land between the homes with no particular prize. `water`: a lake, sea or river channel. `barrier`: impassable mountain, wall, lava or void. `stronghold`: a colony or fortress occupies it. |
| `fruit` | one or two | Where the fruit (cherry, orange, prune) is. `none`: there is none. `home`: each colony has fruit close to its start. `scattered`: spread across the map with no pattern a player could rely on. `contested`: placed between colonies, away from every home. `central`: concentrated in the middle of the layout. Use two values only when both are a deliberate part of the design, such as a home orchard and a central one. |
| `vegetation` | one | How green and wooded the land is. `barren`: mostly sand, rock, ice or lava with little growing. `sparse`: open ground with thin, isolated woods. `moderate`: ordinary mixed grassland and woods. `lush`: forest or crops cover much of the land. |
| `economy` | one or more | Supply of the basic materials compared with other landscapes. `balanced`, or any of `scarce-wheat`, `rich-wheat`, `scarce-wood`, `rich-wood`, `scarce-stone`, `rich-stone`. As a guide, by share of map tiles: wheat scarce under 1.5% and rich over 10%; wood scarce under 0.8% and rich over 8%; stone scarce under 0.06% and rich over 0.8%. A design that deliberately starves or floods a material takes the tag whatever the measurement. |
| `layout` | one | The geometry behind the map. `organic`: noise or simulated nature with no visible construction. `radial`: arranged around a centre in rings, spokes or wedges. `grid`: a lattice of repeated cells, plots or blocks. `banded`: parallel strips or a gradient across the map. `recursive`: fractal or self-similar subdivision. `figurative`: the map draws a picture or object. |

## Optional categories

| Category | Values |
| --- | --- |
| `feature` | Every notable thing a player would look for; any number. Water: `lakes`, `river`, `ocean`, `canals`, `moats`, `fords`, `swamp`, `tidal`, `oases`. Land: `islands`, `mountains`, `cliffs`, `canyons`, `craters`, `plains`, `desert`, `snow`, `volcanic`, `caves`, `chasms`, `terraces`. Growth: `forest`, `orchard`, `farmland`, `hedges`. Built: `stone-walls`, `roads`, `bridges`, `causeways`, `maze`. Shape: `hexagons`, `novelty-shapes`. |
| `fairness` | Only when homes are fair by construction: `exact-symmetry`, `repeated-wedge`, `stamped-lattice`, `solved-rope`, `solved-catchment`. |
| `special` | `editor-only` marks a generator that is not offered for play. |

`feature:islands` means the map has islands; `land:separate-islands` means every colony
lives on one. `feature:lakes` means enclosed bodies of water; `center:water` means
water fills the middle. `terrain:arena` is the designed-battleground theme; `center:prize`
and `center:open-ground` mark a contested middle on any theme.

## Changing the vocabulary

Reuse a value before adding one. To add a value or category, add it to
`GeneratorTags.h` and to the tables above in the same change, then tag every generator
it applies to. A new required category must be given to every playable generator.
