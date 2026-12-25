# Fractal maps and recursive geometry

## On this page

- [Play contract](#play-contract)
- [Shared primitive interfaces](#shared-primitive-interfaces)
- [Worked reuse examples](#worked-reuse-examples)
- [Reproducible validation and pilot](#reproducible-validation-and-pilot)
- [Implementation source](#implementation-source)

## Play contract

**Sierpiński Gardens 2.0** (`sierpinski-gardens`, ID 49, revision 11) repeats the
central third of each district at smaller scales. A rectangular lake surrounds a
formal sanctuary. When there is room for another usable island, a second lake and
island repeat the pattern inside it. Smaller pools finish the motif. Straight avenues
continue across the water on the same axes. One pair crosses on one axis, two
form a cross and three form a central avenue and two perpendicular parallels.
The outside route wraps across both seams.

Start with a private court, then choose between developing an unoccupied estate,
controlling the outer districts and advancing on the sanctuary. The island offers
fertile ground, fruit, stone and building room as space and resource settings allow.
The mirrored gardens remain viable with fruit disabled.

| Garden design | What changes |
| --- | --- |
| Random (0) | The seed selects one of the eight designs below. |
| Royal (1) | Broad avenues meet at open courts. |
| Water (2) | Canals separate the outer beds. Cross at causeways or train swimmers. |
| Terraced (3) | Ridges channel traffic while towers can fire across them. |
| Orchard (4) | Fertile plots and ordered fruit trees flank the avenues. |
| Labyrinth (5) | Staggered hedges shelter indirect approaches from tower fire. |
| Sunken (6) | Narrow gates connect enclosed courts. |
| Promenade (7) | Fast paved circuits link districts and the perimeter. |
| Mosaic (8) | Repeating beds distribute different supplies across the map. |

Each map reflects terrain vertices about both axes and mirrors deposits including
their amounts. Four estates serve two to four colonies. Five to eight colonies use
eight estates and require at least one axis of 256 tiles. Empty estates remain
stocked. Candidate sets are scored using wrapped separation and differences in
distance to vacant estates. For two or four colonies the engine also checks the
symmetry of the finished swarms and workers. Other counts have flexible occupancy.
Default online matchmaking includes the 128 × 128 duel. Four-player custom
games do not imply eligibility for online 2v2.

**Hilbert River** (`hilbert-river`, numeric ID 50) follows a continuous
Hilbert curve. Broad pockets between folds hold colonies. Walking around the river
ends and across map seams remains possible; direct bank crossings shorten those
routes, and swimming offers further alternatives. Orchards sit by the mandatory and
regional crossing courts.

Revision 11 gives the river the appearance of a **Grand Canal** through formal
Royal Gardens. Pale sand and clay outline the water against lush lawns. Spring
meadow highlights the planted beds, and moonstone paving marks the estates.
The canal follows the same curve and crossing rules as before. Plantings,
paths and the choice of which spare estate to leave empty can change for the same seed. Players harvest the
gardens like any other crop, so the formal pattern can change during play.

![Hilbert River before Royal Gardens, with four colonies](images/hilbert-river.png)

This earlier preview shows the underlying curve. To compare the Royal Gardens
on the same seed, run the [map tools](cli.md) with the default controls.

```sh
"$GLOB2_BIN" map generate hilbert-river --seed 20001 --width 256 --height 256 \
  --teams 4 --preview artifacts/hilbert-river.png --output artifacts/hilbert-river.map
"$GLOB2_BIN" map render artifacts/hilbert-river.map.gz --output artifacts/royal-gardens.png \
  --render-max-pixels 2048
```

Both maps favor establishing an economy before contesting expansion. Defaults
are 256×256 and four colonies. Each axis supports 128–512 tiles, with 2–8
colonies subject to fit. Keep rejected requests in studies.

### Controls

| Gardens control | Range | Default | Meaning |
| --- | --- | --- | --- |
| `garden-design` | 0–8 | 0 | Random or a named design from the table above |
| `fractal-complexity` | 1–4 | 3 | Upper limit on playable nesting and repeated details |
| `sanctuary-size` | 26–42, step 2 | 34 | Percentage of each map axis for the central lake |
| `water-abundance` | 1–4 | 2 | Width of moats and scale of pools |
| `avenue-width` | 2–4 | 2 | Half-width in vertices before shoreline transitions |
| `garden-density` | 1–4 | 3 | Planting and ornamental bed density |
| `fortification` | 0–4 | 2 | Higher settings narrow gates and enclose courts |
| `major-crossing-pairs` | 1–3 | 2 | Mirrored sanctuary approaches |

Revision 11 replaces `maximum-nesting`, `minimum-district-side` and `lake-size`.
Use the new keys when recreating a request. Seeds reproduce the same map within
a revision on the same platform. The generator reduces nesting as space runs out.
If the estates or requested approaches cannot fit, reduce sanctuary size for more
estate room, or reduce avenue width or crossing count for a small island.

Each estate has a 22 × 22 central court, four corner pools, two fertile wheat
strips, two timber strips and a small quarry. A grass strip beside the wheat
leaves room for inns within sight of the swarm. Paving contains growth. The five
amount controls adjust stock. Opening food, timber and stone remain even at
zero, while zero fruit and algae remove those resources.

| River control | Range | Default | Meaning |
| --- | --- | --- | --- |
| `maximum-fold-depth` | 1–4 | 3 | Maximum uniform Hilbert order |
| `river-width` | 4–10 | 6 | Full stroke width in vertices |
| `minimum-land-spacing` | 24–40, step 2 | 28 | Bank separation before beaches |
| `local-crossings` | 0–2 | 1 | Optional shortcuts per eligible recursive parent |
| `major-shortcuts` | 0–4 | 2 | Optional regional shortcuts over the whole map |

Hilbert always retains one direct bank crossing with both optional budgets at zero.
It is mandatory by the map's play contract, although the open-ended river does not
necessarily disconnect land without it. Optional crossings must improve graph
travel; counts are upper budgets and reported shortfalls are possible. At 256×256,
spacing and homes commonly reduce order 3 to order 2.

### Hilbert River economy

Hilbert uses the same five 0–300% resource controls. Home wheat/wood retain
an opening minimum at zero; ambient bank crops do not. Home stock density ranges
from 50% to 100%, and ambient bank density from 0% to 100%. Opening quarries retain
six tiles per module at zero stone amount. Objective-court fruit, shore wheat spots,
ambient copses, distant quarries and algae scale with their amounts. Plot area and
permanent lanes do not grow with abundance.

#### Garden beds and the open land

The generator reserves the estates, crossings and orchards first. It fits the
remaining gardens on two grids that line up across the map seams.

- **Knot gardens** sit at avenue junctions every 64 tiles where space permits.
  Each has an octagonal border, radiating walks and a central pool. The first
  radius is half the minimum land spacing plus three. If that footprint is
  occupied, the generator tries radii of 13, 10 and 7 at the same centre.
  The smallest garden has a dry moonstone inlay. If even that would overlap
  another feature, the junction stays open.
- **Bank beds** repeat every 16 tiles, starting eight tiles from a bend or
  segment boundary. Facing beds share an axis. Each side independently tries
  a 13 × 11 bed and then a 13 × 7 bed, with clipped corners, a clay diamond,
  wheat and timber. Beds leave four tiles clear beside home reservations for
  expansion. A bed that does not fit leaves a gap in the pattern.
- **Spring meadow** is fertile, buildable ground. It helps irrigate the beds.
  Wheat and timber follow the resource controls and can be harvested normally.
- **Ambient copses** are sparse: timber on one cell in eight of the same 8-lattice the
  objective courts use, scattered rather than gridded, and only on dry ground where the
  growth probe can never find water, so a copse stays the size it was planted — something
  to go and take, not something that takes the map. On fertile ground there is simply no
  copse. Renewable food stays inside the sand-contained plots and the shore wheat spots
  described below. The gaps are also what keep each module's expansion anchors
  available, which the finished-world check requires.
- **Stone** is not scattered at all. A handful of quarries — two plus half the colony
  count — go as far from every home as the map allows, each a clump the size of a
  building court, typically sixty tiles or more from the nearest module. The six-tile
  opening quarry inside every module is what keeps a colony from being stuck before it
  gets there. **Fruit** fills the objective courts instead, at full density: a court
  sits beside a crossing, which is where a prize worth
  fighting over belongs. Scattering both across the whole map read as confetti and gave
  neither of them anywhere to be.

Inside a module, the two irrigation strips are five rows deep and continuous: the sand
aisles that limit crop width stop at the crops, where they used to run on through the
water and leave each strip as four short ponds. The southern strip was once two rows deep,
which read dry and fed its plot slowly, since regrowth depends on nearby water.

#### Garden paths, causeways and shorelines

Straight avenues follow the same 64-tile grid in both directions. Each has a
three-vertex centre with two vertices of clay on either side. The centre is
normally pale sand. Within six tiles of an estate reservation it becomes
moonstone paving, so a walk through a narrow strip of lawn still leaves room
for buildings. The four-bed estate leaves its flanks open for longer approaches.

Clay and moonstone both stop crops and allow construction. Moonstone uses the
path rules, so units travel faster on paved sections and on the inlaid parts
of the construction court. Bridge spans remain ordinary walkable, unbuildable
sand. The last shoreline pass restores sand beside water before the terrain
artwork is applied. Wheat can grow in 3 × 3 patches on unclaimed banks, at
least twenty tiles apart.

#### Home gardens

Hilbert draws its homes in one of four formal garden designs
(`HomeDesign`, from the `fractal-home-design` stream, recorded as `fractal.homes.design`).
Every home on the map gets the same design; the next map may draw another. All four are
tidy and square, mostly wheat with a little timber, and all keep the same 24×24
construction court, the service apron with wheat along its north edge, the starting point
and the 56-tile footprint. Reservation, settlement and the finished-world checks are
therefore the same for every design.

| Design | Drawing |
| --- | --- |
| Parterre | Long canals north and south of the court, crops on their inner banks, timber bays at the ends of the north bed |
| Horseshoe | One canal bent round the north, east and west, crops inside the bend, timber at the tips of its arms, a causeway north across it, and open lawn to the south |
| Cloister | A canal all the way round, crops on its inner bank, timber in the southern corners, a causeway across it on each side, and the quarry as a well in a corner of the court |
| Four beds | A short north canal feeding the wheat along the apron, and a square pool bed in each corner of the module, one of them timber |

![The four home garden designs on revision 10 of Sierpiński Gardens (top) and Hilbert River (bottom)](images/fractal-home-designs.png)

The horseshoe and cloister canals are narrower than a parterre's and keep two corners of
lawn outside their sand, with a causeway beside the starting point. A home in a tight
pocket between Hilbert's folds builds its first expansion on the ground round the module's
edge. A canal out to the rim, with no northern way out, left such a home no expansion room
within the 48-step check, where the open parterre had passed. Each design's crops are
checked on the design itself: a flood over pure grass from its crops must stay inside the
home's reservation, or the map fails. The opening quarry's tiles are held like an objective
court, so a garden path running in to meet the court across open lawn cannot pave them
first.

#### Home and start policy

`generators/FractalMapSupport` contains Hilbert River’s economic policy; it is deliberately outside the neutral geometry toolkit. A home module
occupies roughly 56×56 corners. It contains a 24×24 buildable construction court, a
garden of wheat with a little timber in one of the designs above, harvesting aisles, a
quarry, and access to outside building ground. Sand caps contain most crop edges.
A grass service apron directly beside wheat fits feeding buildings. Wheat may grow onto the
apron as farmland does, but a single row of sand corners along its foot keeps it out of the
court below. The near timber bays shorten inn construction and upgrade deliveries. No
emergency resource clearer may carve another crossing.

A bounded maximin search tries up to 64 initial anchors, with toroidal separation.
Hilbert reduces the entire order when necessary
for homes, preserving entry/exit continuity. One spare module may be furnished
where it fits without reducing order. It becomes an expansion farm/court.

After terrain and resources are finished, start selection checks actual renewable
harvesting frontage, quarry access, expansion anchors, and walking/swimming contact
using engine movement predicates. It exhausts the small set of ways to omit a spare,
favoring the weakest economy and more even nearest-rival walking distances. Selected
sites are then randomly dealt to team indices. The completed world must connect
all colonies and fit ten separate 4×4 buildings per home on a six-tile grid, leaving
two-tile circulation lanes. A separate alternative layout must fit at least six full
6×6 upgrade envelopes with circulation; smaller initial buildings can occupy those
reserved cells without blocking their future growth. Counts of overlapping anchors
alone are not this proof.

## Shared primitive interfaces

### Reusable operations on existing toolkit modules

The generators compose these operations; home sizes, crop budgets, resource guarantees,
scoring weights and rejection messages belong to each generator.

| Module | New operation | Reuse example |
| --- | --- | --- |
| `Geometry` / `Drawing` | Half-open `RegionBounds`; exact wrapped `fillRectangle` | District reserves, crop beds, canals, masks |
| `BalancedStarts` | `selectSeparatedSites`: bounded deterministic maximin selection over legal tile candidates | Space city plazas or reservoirs before assigning owners |
| `Grid` | `groundUnitTiles(map, canSwim)` | Compare walking and swimming routes with the same engine predicate |
| `Resources` | `resourceFrontages(map, flood, range, fertility)` | Score quarry access or renewable harvesting faces using a previously computed catchment |
| `Growth` | `cropSpreadEnvelope(map)` | Prove sand-contained farmland cannot overrun a building court |
| `Room` | `potentialBuildingTiles`, `arrangeBuildingGrid` | Prove a city district fits separate buildings and access after all proposals are built |

`selectSeparatedSites` returns candidate indices, search attempts, and a failure reason;
it consumes no RNG and does not retry seeds. Shuffle the input explicitly when wanted.
Its limits are 4096 candidates, 32 requested sites, and 64 first-anchor attempts.

`BuildingGrid` specifies unwrapped bounds, rectangular footprint size, gap, and inset.
The arrangement considers every complete footprint in fixed row-major order, blocks
all of them in the walking mask, and requires a reachable cardinal face for each from
the supplied entrances. It reports failure if circulation is lost. This is a feasible
layout check, not a maximum-packing optimizer. The caller supplies the minimum count.
`potentialBuildingTiles` ignores mobile units but retains resources and existing buildings;
it describes future room rather than permission to place a building immediately.

The growth envelope floods pure grass from wheat/wood across seams, ignoring buildings
and current fertility. It deliberately overestimates spread, so containment survives
building demolition and fertility changes as long as the terrain remains. Generated maps
contain crops with terrain only; there is no helper for the engine's saved no-growth flag,
which is forbidden on generated maps. An engine-growth fixture checks that a sand ring
really holds irrigated wood back, including across the map's seams.
Frontage counts describe edges, not unique resource deposits or concurrent worker slots.

### `RecursiveGeometry.h`

`RegionBounds` are integer half-open `[x0,x1) × [y0,y1)` bounds in unwrapped tile
coordinates. `partitionRegions(bounds, divisions, maximumDepth, minimumSide, stop,
maximumNodes)` supports divisions 2 and 3. It computes shared boundaries once per
parent, distributes integer remainders without gaps, and assigns breadth-first IDs.
Each flat-tree node records its parent, children, depth, bounds, and terminal stop
reason. IDs belong to geometry, never to a team number.

The callback may return `Home`, `Spacing`, or `Caller`; the helper adds `Depth`,
`Size`, and `Limit`. A stopped region still covers its entire rectangle. The result
reports actual depth and an explicit failure. Defaults cap output at 16,384 nodes;
public arguments have separate safety limits. A limit failure is not a valid partial
map. Existing generators have not been migrated to these helpers.

`hilbertPath(bounds, maximumOrder, minimumSpacing, orientation)` returns ordered
points, segments, and its binary region tree. Segment IDs are path order; segment
hierarchy is the endpoints' lowest common ancestor. Eight global rotations/reflections
are supported. The decoder preserves recursive entry/exit continuity. Uniform order
is reduced until cell spacing on the shorter axis fits. Coordinates are transformed
before rectangular scaling; callers pass their own tile-unit widths to `strokePath`.
The helper never wraps a segment onto a shorter unintended route.

### `HierarchicalCrossings.h`

`selectCrossings(torus, regionCount, existingEdges, requiredRegions, candidates,
localPerParent, majorBudget, separation, seed, compatible)` accepts at most 256 graph nodes and
2,048 candidates. Each candidate carries a stable ID, two region IDs, endpoint
positions, level, parent, and travel length. Generators propose legal geometry.
Level zero uses the global major budget; higher levels use per-parent local budgets.

The selector joins required components first, then greedily maximizes the reduction
in all-pairs graph distance. It recomputes marginal benefit after each selection.
Mandatory crossings do not consume optional budgets. Stable integer seed/ID mixing
breaks ties without drawing generator RNG. Midpoint separation uses toroidal distance.
The result includes crossings in selection order, their benefit estimates, counts,
shortfalls, and connectivity failure. This is a bounded greedy heuristic, not an
optimal constrained-network solver; separation choices can prevent later connections.

Hilbert’s coarse graph includes seam and end-around routes. A final walk checks
that beaches, resources and settlements preserved the connections.

## Worked reuse examples

```cpp
// Recursive city districts: reserve the administrative/home quarter before zoning.
auto city = partitionRegions({0, 0, 256, 512}, 2, 4, 24,
    [&](const RecursiveRegion &r) {
        return reservedDistrict(r.bounds) ? RegionStop::Home : RegionStop::None;
    });
// Each terminal's complete bounds become a district. Use its parent for regional roads.

// Nested reservoirs: thirds share exact boundaries even on a 128×512 torus.
auto reservoirs = partitionRegions({0, 0, 128, 512}, 3, 3, 24);
// Paint the central opening only in eligible nonterminal regions; preserve a land rim.

// Folded roads: geometry moves with the rectangle, road width stays three tile units.
auto road = hilbertPath({-32, 0, 224, 512}, 4, 30, 5);
std::vector<StrokePoint> stroke;
for (auto p : road.points) stroke.push_back({p.x, p.y, 1.5});
strokePath(roadMask, torus, stroke);

// Candidate bridges across canals: sampling does not assign owners or edit terrain.
auto proposed = transverseCrossings(road.segments, {0.5, 0.25, 0.75}, 8, 12);
// Filter candidates against protected masks with strokeIntersectsMask, then build
// crossingEndpointGraph(torus, passableTiles, legalCandidates). Its edges include
// ordinary streets, river ends and seam routes.
auto bridges = selectCrossings(torus, districts, streetEdges, requiredHomes,
                              legalBridgeCandidates, 1, 2, 12, seed);
if (!bridges.failure.empty()) return bridges.failure;
// Stamp bridges, finish terrain/resources, then check engine walking predicates again.
```

Keep hierarchy through rasterization: it distinguishes a shortcut inside one parent
from a regional connection, allows home reservations to stop only their descendants,
and makes achieved-depth/omission telemetry interpretable. Flattening everything to
an unlabeled bitmap throws away those decisions.

## Reproducible validation and pilot

`python3 -m tools.fractal_maps.plan --bundle BUNDLE --output PLANS` reads the immutable
bundle catalog and prepares training/held-out geometry, control boundaries, all-AI
mirror games, and four-colony Nicowar/Maxima blocks. Execution uses the existing
`tools.tournaments` coordinator and disposable local worker profiles. It creates no
alternative runner. Geometry studies disable candidate selection.

Use [recursive verification](recursive-verification.md) for geometry/gameplay checks
and coverage limits. Record fresh build identity and results in review evidence.
Cross-platform equivalence requires actual matching checksum runs; local results
do not establish it. Human enjoyment remains a playtest judgment.

### Operational validation notes

Read numeric IDs from the current registry or the immutable bundle catalog used
for a study. Retired IDs remain reserved; prototype bundle IDs cannot identify
current generator implementations.

The analyzer normalizes omitted control defaults and lists distinct successful and
rejected seeds per configuration in `support.csv`. Duplicate baseline/grid jobs do
not become independent evidence. Mixed seed outcomes require investigation.

The optimized custom-setup harness generates both maps at seed 20001, runs a real
match, and plays its replay with normal engine checksum assertions. The toolkit
harness independently checks zero-ambient-resource map serialization. These are
local platform checks; they do not establish cross-platform execution equivalence.

`crossingEndpointGraph` builds a coarse graph directly from a passable raster and
candidate endpoints, assigning endpoint-region IDs while retaining feature hierarchy.
Its wrapped floods include river ends and seams; it refuses blocked endpoints.
`strokeIntersectsMask` checks proposed corridors with the exact drawing raster against
reserved masks. `selectCrossings` also accepts a pure symmetric compatibility predicate
for constraints beyond midpoint separation (for example, keeping both shores of an
opposing causeway pair distinct). These operations support roads, canals, and bridges
without embedding either fractal map's layout.

`transverseCrossings` proposes perpendicular crossings along caller-supplied recursive
segments at stable fractional sample slots. Span and end clearance are tile units;
segment hierarchy survives in each candidate. It keeps coordinates unwrapped and
omits samples too near bends, with explicit size/input limits. Raster legality stays
with the caller. Hilbert initially samples midpoints, then tries fixed interior
fractions only when every midpoint court conflicts with homes. This also supports
bridges across canals or junctions along folded roads.

## Implementation source

[SierpinskiGardensGenerator.cpp](../../src/map/generator/generators/SierpinskiGardensGenerator.cpp) owns this landscape's construction, controls and validation.
See the [catalog](catalog.md) for its stable command and legacy IDs.

Related: [map generators](README.md).
