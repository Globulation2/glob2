# Touch gameplay controls

Inspect colonies, manage work and use flags/zones through the compact gameplay interface.

## Gameplay controls

### Read a tooltip

Hold a toolbar button, a top-bar counter or a statistic still for 600 ms to
read its explanation. Lift your finger to keep reading. Tap **More info** for
the next part of a long explanation. Tap anywhere else, including on the text,
to dismiss the tooltip without giving an order.

Existing gestures still take precedence. Holding the minimap opens the larger
map, and dragging a brush or allocation dial still adjusts it. The Tools button
explains the minimap gesture.

### Inspect resources

Tapping a resource in the touch HUD opens an information header with its
localized name, resource sprite and current/maximum material stocks. Compact
resource inspection uses the shared building identity header below the top stats,
with the same icon, centered text and close button layout. Close dismisses it;
choosing Build, Flags or Tools replaces it with that toolbox. A depleted resource
closes its inspector. Resource headers do not dispatch tactical commands.

### Objectives and teams

Objectives/Hints and Teams dialogs leave at least 16 screen points around the
painted panel inside the safe, keyboard-adjusted area. Short objectives and hints
size to their content; long pages scroll within the available height, with the
action button kept reachable. The Teams table, heading and explanations scroll
together in both touch and classic presentation, leaving its footer visible even
on short desktop windows. Touch widths are capped at 560 points for
Objectives/Hints and 640 for Teams.

### Pan the map

Gameplay map drags start after 8 screen points of travel. Release momentum requires
16 points of net travel within the last 100 ms of continuous movement, plus more
than 3 points within the final 40 ms. A movement gap longer than 40 ms starts a
new velocity history. Small finger-lift movements after a stop cannot inherit
fling eligibility from the earlier drag. These distances are independent of map
zoom and display density; deliberate swipes retain the configured momentum.

### Toolbar and statistics

The gameplay toolbar opens build choices, flags/zones, tactical tools, objectives,
alliances and the session menu. Its six cells share a continuous themed surface,
with display-density outline icons and labels rather than desktop sprite buttons.
Open build, flag and tool panels have a gold indicator above their icon. Replay
pause/play and fast-forward use the same stroke style. The last cell of the stat
grid holds the game-speed
chevrons and the simulation tick rate: a tap steps through 1x, 2x, 4x, 8x and
maximum and wraps to 1x (the desktop top bar has the same control, where a right click steps
back down). The rate is a rolling three-second average refreshed once per second,
with one decimal below 25, and the cell is outlined when it falls under 75% of the
speed's target. Network games have a fixed speed, so the cell shows the rate alone.
The prestige cell pairs an open book (the school, the only source of prestige) with the player’s score. When prestige
victory is enabled, a thin gold line beneath it grows with the combined score of
all teams against the match threshold; there is no empty track behind it. The win chance cell pairs a trophy with the local side's live
win probability as two digits (00 to 99, with a certain win shown as 99); it
never shows other players' chances. The conversions cell shows two Glob images joined by
a directional arrow. The left Glob uses the local team’s colour and the right
Glob uses a neutral colour representing other teams. A green arrow points toward
the local team for recruits; a red arrow points away for defectors. These cumulative changes of
allegiance are not births or deaths. Portrait puts speed above the minimap,
gives prestige and conversions a larger second row and win chance a third row
under prestige, still within the minimap's height; landscape gives these two
readouts more width. Primary icons share a size and primary values share a type size and
baseline across the HUD. Values sit to the right of their icons with a consistent
gap and left alignment; each complete icon-and-value group is centred in its cell.
Narrow layouts scale the shared icons and type together to keep the groups inline.
Secondary prestige progress stays below that shared primary row. The continuous
opaque surface keeps the figures clear over busy terrain. The stats and the minimap
keep the same 4-point gap from both screen edges, from the top and from each other.
The desktop top bar shares the same Glob-and-arrow conversion renderer, with
left-aligned totals beside each icon group. Its speed control follows the wider
conversion readout, and its mouse hit area uses that same position.

### Minimap and lenses

The minimap is a separate top-right HUD component.
Tapping it centres the camera there; dragging keeps steering the camera and clamps
at the minimap's edge when the finger leaves it. A still 400 ms press on it, or the
map lens, opens a map peek: a large minimap over the dimmed map that steers the
camera while dragged, with Done, zoom out and zoom in (nearest the thumb) below
it (beside it, zoom in lowest, on landscape screens); a tap outside, Done, focus
loss or rotation closes it. On compact layouts the
Tools button opens a lens strip opposite the thumb corner instead of the tactical list:
No overlay and the four overlays (mutually exclusive), health bars, statistics,
the map peek, message history, map marks and chat, each running the same
`menuAction` as the list. Once the strip closes, a legend in the thumb-side corner names
the active overlay and shows its intensity ramp (`OverlayArea::colorOf`). The
statistics lens opens a sheet above the toolbar with the end-of-game chart for the
player's own team only (opponents' histories stay hidden until the match ends),
metric arrows under the thumb and current counters; × or pulling it down closes
it. Replays and the legacy Spacious panel (`GLOB2_TABLET_HUD=panel`) keep the
tactical list; palettes float over the camera on phones and tablets (see
[Tablet layout](#tablet-layout)). Both preserve the camera framing and
leave the world visible below short panels. In-game surfaces use `InGameTouchTheme.h`, and dialogs over a match use the
matching `inGameTheme()`; frontend paper styling remains independent. A completed tap on empty map space dismisses open toolboxes,
statistics and inspection together, without reopening a previous palette. An
outside tap on the map peek likewise dismisses its underlying tools; its explicit
Done button can return to them. Tapping another object switches selection;
panning, cancelled gestures and taps inside the inspector do not dismiss it.
Painting and placement keep their tool-specific map gestures. Choosing Build,
Flags or Tools explicitly replaces the current inspector; deferred restoration or
selection invalidation cannot override that toolbox choice on the next frame.

### Tablet layout

A touch HUD is a tablet when the player chose the Tablet interface (wherever its
spacious layout fits), or, unless they chose Phone, when its window's shortest
side is at least 600 points, in both orientations (Android's sw600dp convention).
The window is measured before system bars and cutouts, so a 7-inch tablet such
as a Nexus 7 (600 × 960 points) keeps the tablet HUD in landscape, where its status
and navigation bars leave about 544 points of height. Tablets are held by both side edges, or rest flat or in a stand: thumbs
reach the side edges from mid-height up, and the index finger works the map in the
middle. So the tablet HUD splits its controls across both edges rather than one
thumb corner:

- The six toolbar buttons become a navigation rail: a floating dock centred down
  the toolbox edge (left by default, opposite the Thumb side setting), with the
  open tab marked by a raised pill. The map runs beneath the rail; only the dock
  takes touches.
- Build and Flags palettes open beside the rail as 84-point tiles with each
  building's name under its icon. The Tools lens strip and the zone brush strip
  sit beside it too.
- Contextual controls dock to the thumb edge, centred in the band below the
  minimap: the building inspector card (identity, stocks, workers, priority and a
  Destroy button separated by a 24-point gap; tablets use these rows instead of
  the phone dial), placement OK above Cancel, and the zone choices above Done.
- While placing a building or painting zones, the rail shows the tool's name and
  its exits (OK and Cancel, or Done), so either thumb can finish. OK keeps the
  building armed: each further copy is a map tap and OK; Cancel returns to the
  palette.
- The minimap grows to 160 points on screens at least 600 points tall, and the
  stats keep one row in portrait.

`GLOB2_TABLET_HUD=panel` restores the earlier Spacious touch layout, with panels
floating at the top right, for comparison.

### Card visuals

Touch controls are drawn as anti-aliased cards (`TouchCard.h`): rounded corners,
a soft shadow, a gentle top-lit gradient and a thin rim, in tones derived from the
in-game theme. Panels and docks are surfaces, ordinary buttons are raised, the
chosen option has a gold rim, confirmation is gold with a check, and cancel and
destroy are red with a cross or trash glyph. Each shape is rasterised once per
size, tone and display density, like the dial's sectors, so a frame costs one
surface draw per control. Phones use a compact preset (two-thirds of the radius,
tighter shadows). Edge-attached bars (the phone toolbar and status strip, the
placement and zone bars) stay flat, with their choices floating on them as pills.
Hit areas are unchanged: cards are painted inside them.

### Zoom with one finger

The game is playable with one thumb. A completed map tap that does not dismiss
a panel arms one-finger zoom for the next contact that lands within 300 ms of the
release and 24 points of the tap.
Dragging that contact vertically zooms about the point where it landed, doubling
per 180 points of travel, with the factor shown above the finger; releasing it
without travel doubles the current zoom there, capped at 3×. The tapped world
point stays under the finger, including across map seams. A contact that sets off
mostly sideways pans instead, so a quick tap followed by a pan still pans. The drag direction
follows the platform's map app (Android: drag down zooms in; iOS and desktop:
drag up zooms in) unless the One-finger zoom setting overrides it. A second finger,
focus loss or rotation ends the gesture and keeps the zoom reached so far;
pinching still adjusts zoom continuously. Touches on controls do not arm zoom, and
placement taps never do. In paint mode a single tap is held for the same window
before it paints, because it may be the first half of a zoom; drags paint on
release as before. A held tap lands when the window closes, when any other contact
begins, or on interruption, and is dropped only if its brush is no longer active.

### Select units and flags

In the mobile/touch interface, flags on the flat map also accept selection within 30 screen points of their
centres, independent of zoom, growing linearly to 36 points within 96 points of a
screen edge. Points follow the platform's density-independent unit. The larger edge reach
keeps near-edge flags easier to select. The constants
live in `InGameTouchTheme.h`. Exact flag hits retain priority; the extra halo
does not override direct unit/building hits and chooses the nearest flag.
Desktop mouse selection retains its original exact-tile hit area.
Unit taps also accept a 30-point radius around the interpolated unit centre,
independent of zoom. Picking uses the last drawn Scene and its smooth-motion
fraction, then validates the unit identity against the live simulation; a stale
sprite cannot select a replacement unit. Exact unit hits win over nearby units; otherwise the nearest
visible unit wins (ties use its ID). Building hits, discovered resource hits and
existing flag targets keep their priority. Hidden units cannot be selected through fog. Unit selection uses the same icon/name/owner header below the top stats as
buildings and resources. A separate opaque statistics panel presents health,
food, speed and abilities in alternating rows with label and value columns,
using the published Scene. The statistics title stays above the scrollable
body; the shared identity header owns the close button. Unit and resource
inspectors share read-only inspection dismissal: close, a
blank-map tap or an invalidated selection closes the card without restoring an
older toolbox. Presentation tracks the last shown read-only card so invalidation
in a threaded client step also closes it before rendering. Dragging near a unit
still pans the map.

### Carry flags

On touch, a contact that lands on one of the player's flags, or within that
same reach, carries the flag instead of panning the map, including straight
after a tap. Below the tap threshold it is still a tap and selects the flag.
Past it the flag follows the finger at the offset it was grabbed, so a grab
beside the flag never makes it jump. It pans the map at a world edge and lands
with one dropped move order on release. Over the HUD the flag waits where it
last was. A second finger, focus loss or rotation returns it to where it was
grabbed and ignores the rest of the touch. Spectators and replays only pan.
The torus view keeps panning, as its selection has no touch reach.

### Build and flag palettes

On compact layouts the build and flag palettes are a rail rising from the
bottom corner opposite the thumb: two columns of buildings in portrait (five in
landscape), flags and zones in one column (one row in landscape), filled
row by row from the toolbox corner. Every choice shows its translated name:
under the icon, or beside it in the portrait flag column. Long names shrink
slightly before wrapping (`drawFittedLabel`). Zones have no building to picture,
so each shows a patch of ground marked the way it looks on the map
(`drawZoneIcon`); the zone buttons shown while painting carry the same icon. While a building or flag is being
placed, its name floats above the OK/Cancel bar. The rail is inset from the side edge, and a
rail taller than its space reveals higher rows when dragged down. The Thumb side
setting puts these toolboxes on the left for a right thumb and
on the right for a left thumb. `ThumbSide::toolboxLeft()` supplies that opposite
side; the radial inspector and placement confirmation remain on the thumb side.

On first interactive launch with touch presentation, a hand-choice screen shows
a phone outline beneath mirrored grip silhouettes at thumb scale and asks which
hand holds the phone. The raised thumb targets and the two labeled buttons are
pressable choices. Choosing either hand saves the side before opening the main menu.
The prompt remains pending if saving fails. Existing saved thumb-side preferences
are respected; the side can be changed in Display & graphics settings.
Outside native mobile builds, and when no `GLOB2_MOBILE_UI` or `--interface`
override is in force, the screen also offers Use desktop layout for desktops
wrongly detected as touch devices. A confirmation dialog follows; confirming
saves the Desktop interface preference, applies it and opens the desktop main
menu without choosing a thumb side, so the prompt returns if the player later
picks a touch interface.
The prompt appears only for touch input, or when a `GLOB2_MOBILE_UI` override
requests phone controls. A mouse host in a frame too small for the spacious
layout, such as a web portal's 800×450 desktop embed, gets the compact layout
without being asked, since it has no thumb to place and a larger layout would
not fit.

### Building and flag inspectors

When safe-area gutters or a short viewport leave too little room for the minimum
thumb dial and all action chips below the material inventory (including
confirmation), the building inspector uses its scrollable row layout. Drawing and
input share this fit policy; allocation controls never expand over the minimap
to satisfy the minimum ring radius. Destruction confirmation shows only Confirm
and Cancel, keeping both choices visible even in a short row panel.

The statistics backdrop ends at the bottom of its counter rows; each row is
40 points high, including the prestige progress bar. Portrait stats share three
equal columns across the first two rows: prestige book, conversions gained and conversions lost
align with the population counters above, and the win chance trophy sits in the
first column of a third row whose backdrop covers only that cell. Each icon-and-value group is measured
and painted in the same normal font style and centered within its column. Compact selection titles
sit directly below the stats with a four-point gap.

The building title is followed by a material inventory grid. Every material with
positive building capacity shows its localized name and current/maximum stock,
including empty stocks. This includes construction requirements and the stored
food and fruit in completed buildings. Inventory is visible for allied buildings,
using the same disclosure rule as the desktop inspector; spectators and replay
viewers can inspect stocks for any selected building. Compact controls and
notifications reserve space below the grid; Spacious inspectors place it before
the scrollable action rows. Text wraps at the selected text size.

Live spectators and replay viewers see the selected building's complete
configuration in both dial and row layouts, including workers, priority,
production ratios and flag settings. These controls accept no touch or mouse edits and are omitted from
keyboard navigation. Scrolling the inspector and closing it remain available;
colony ownership is labelled by team rather than “Your colony”.

On compact layouts the building inspector is a thumb dial: concentric quarter
rings centred on the thumb's bottom corner. Their roles never move: workers
(0–20) outside, priority immediately inside them (Low at the bottom, High at
the top), and production proportions or flag range on the third ring. Priority keeps
its middle ring even when a building has no production or range control. Thinner bands, narrower gaps and a larger preferred radius move the
controls away from the corner. Worker and range sliders have −/+ pads and commit
once on release; a thin gold edge shows assigned workers. Normal priority uses
a neutral dot icon. The worker lane has a dark track and dark bronze target fill
with a unit icon, the word Workers and pale assigned/target counts embedded in the arc.
The selected priority reads “Priority: Normal”. The compact
“assigned / target” readout leaves room for larger numbers at every setting.

Swarm production is one arc divided into worker, explorer and warrior buttons.
Tap a button to cycle its weight through 0, 1, 2, 3, 5 and back to 0; other
weights stay unchanged. Each button occupies a fraction of the arc proportional
to its weight plus one, so zero remains visible and reachable. The buttons show
the actual weights. Each ratio button pairs its number with a team-colored unit icon; both follow the arc
and scale together to fit the sector. The unit's name joins them where the sector is
long enough to keep it readable; otherwise zero-weight buttons show only the centered
unit icon. The same rule (`TouchDial::Painter::fits`) decides the other worded readouts.
All dial lanes use display-density antialiasing, softly rounded sector corners
and subtle edge shading; a bounded inspector-owned texture cache reuses their
shapes between draws. Existing weights outside the presets
advance to the next higher preset, wrapping to zero above five. Each completed
tap sends one existing swarm-ratio order. Interruption or dragging away cancels
it. Setting all three weights to zero stops production; tapping any unit button
establishes a new mix. There is no separate Pause button. All arc labels, ratio numbers and −/+ icons follow their curved centerlines
and fit inside their buttons, including when the thumb side is mirrored. Worker
and range readouts also follow the arc; worker readouts stay inside their own
outer ring.

Flag requirements occupy the fourth ring as radio buttons: minimum warrior or
worker level, or exploration mode. Level buttons pair the number with a
team-colored worker or warrior icon, and read “Level 1” where that fits. Clearing materials occupy a fifth ring as
independent toggle buttons. Selected radio and toggle segments have a brass
fill with dark text and a brass accent along their inner edge. The rings use a larger preferred radius and sweep,
falling back to rows when the full control cannot fit. Upgrade, repair and cancel-construction occupy the fourth ring on buildings,
using the lane that flags reserve for level requirements. They share the same
validation and orders as the row layout. Destroy confirmation replaces all dial controls and readouts
with Cancel and Destroy arc buttons on the middle (third) ring, with
“Destroy this building?” on the next outer ring. The preferred radius is 388 points, with a 256-point
minimum before falling back to rows. Short landscape screens use a shallower
sweep to keep the arcs below the header readouts on either thumb side. The center circle shows a
trash icon captioned Destroy (the caption is part of the button) and opens the existing Destroy confirmation; the confirmation button
uses a stronger red fill and a curved trash icon. Cancel abandons it and
only a separate confirmed action sends the destruction order. Tapping outside
the two confirmation buttons cancels confirmation and consumes the tap, without
activating the restored controls or map beneath it. The identity
header's close button continues to dismiss the inspector.

The compact identity header sits below the stats, matching their width and
aligning its bottom with the minimap in both orientations, including when controls
use scrollable rows. On short screens with two stat rows, the minimap uses its
larger size so the header fits without overlap. Rings shrink
to fit small screens; the map stays visible and is tappable outside the controls. Thin bands retain
expanded touch areas, with the nearest band winning where targets overlap. `dialRegions()` is the single
source for drawing, hit testing, keyboard focus and the harness, and every change
uses the same requests and orders as the Spacious row inspector, whose rows group
production ratios side by side and share one set of action boxes for drawing, hit
testing and slider geometry.


## Gameplay responsibilities and action flow

- `GameGUITouch` composes explicit bounds, routes input ownership, presents the HUD,
  and restores the previous palette after explicit building-inspector closure
  (an empty-map tap dismisses both; read-only cards never restore a palette). It never draws the desktop
  sidebar or forwards touch controls to its pixel hit tests.
- `GameGUITouchPalette.cpp` reads available building/flag choices and draws artwork
  in the opposite-thumb rail (compact) or the side grid (Spacious). Zone entries enter painting mode instead of placement.
- `GameGUITouchView.cpp` draws independently bounded HUD components, the minimap,
  scenario messages, tactical panel and contextual headers. It shares primitives, not the
  desktop sidebar composition.
- `TouchInteractionSession.h` holds pointer identity, the originating palette,
  preview ownership, and buffered world-space stroke points. It contains no artwork,
  layout rules, or simulation mutations.
- `GameGUITouchPlacement.cpp` interprets palette taps and drags. Both commit through
  `GameGUIToolManager::confirmBuilding`, including its existing validation, defaults,
  ghost suppression, and order serialization. A valid drag release places once and
  restores the palette; a tap selects a movable preview with Confirm/Cancel. In the
  phone HUD, OK takes the right (thumb) half of the bar and Cancel the left; the
  legacy touch layout keeps OK on the left. `confirmRect()` and `cancelRect()` are
  the single source for drawing, hit testing and keyboard focus.
  Both patterns pan continuously while the owning finger stays near an exposed
  map edge. Speed is density- and zoom-aware, and the preview follows the camera.
  Release stops preview-mode panning without committing; a second contact,
  focus loss, rotation or selection change cancels the edge-pan contact.
  UI-covered edges do not pan.
- `GameGUITouchActions.cpp` presents the selected building identity and actions,
  reading pending values through `GameGUI::displayed*` and using shared request
  methods for allocation, priority, range, construction and destruction. Enemy
  and replay selections are read-only. Specialized controls share the same panel.
  Slider drags (workers or flag range) own a local
  allocation session and emit one command on release; a second contact, selection
  change, focus loss or rotation cancels the preview. `GameGUITouchDial.cpp` and
  `TouchDial.h` hold the dial's layout, regions and sector drawing.
- In-game dialogs (`GameGUIDialog.cpp`, `LoadSaveDialog.cpp` and the message
  history) are framework dialogs hosted by `GameGUI` on every presentation;
  touch and desktop render the same tree in the in-match theme. File operations
  keep their existing persistence and error/retry state machines.
- `EndGameScreen` owns an overview, a chart, the metric picker, team filters,
  expansion and replay export on both desktop and touch. The chart itself is
  `TeamStatChart`, shared with the compact in-match statistics sheet; what it draws
  comes from the metric catalog (`src/team/stats/`, see
  [gameplay measurements](../ai/gameplay-statistics.md#what-the-player-sees)),
  including the message for metrics a save has no coverage for. Wide layouts list the
  metrics by group beside the chart; compact layouts put a group and a metric
  drop-down and the team-filter entry point in one row, with scrollable filters over
  the plot. Axis labels stay outside the curves.

A session cannot commit after a second finger, focus loss, rotation, selection
change, or release over UI. While a zone stroke is held or a paint tap waits, the
HUD draws the exact cells it will paint, tinted like the zone (dark when erasing),
using `BrushCoverage`, the same helper the phone editor's preview uses; the
desktop hover cursor is hidden in the phone HUD because touch never moves it. Drag previews are lifted above the finger; edge panning
continues while held. Tap previews survive ordinary input suspension and require a
new confirmation gesture. Painting buffers an unfinished stroke; release applies
its existing brush operations, while interruption discards it. Completed strokes
are never undone by leaving the tool. Two fingers navigate instead of painting.

Zone painting is one-thumb too. The toolbar holds Forbidden, Guard, Clear (plus
Farm in a game with the farm-areas experiment) and Done (Done under the thumb), and a brush rail on the opposite edge holds the brush
sizes as detents (smallest lowest; touching one magnifies it beside the rail and
the thumb can scrub along it), Paint/Erase at its foot and Pan at its head. Pan
makes one finger move the map. A stroke held in the 24-point band along a map
edge pans (as placement does) and keeps painting under the still finger. For six
seconds after a stroke lands an Undo chip sits beside the rail foot: it sends
inverse zone orders for exactly the cells that stroke changed in the player's
displayed zones (in 32×32 blocks, after the stroke's own orders) and restores
those cells' displayed state; a stroke that changed nothing offers no Undo.
`BrushHUD` draws and hit-tests the rail for gameplay and the phone editor alike.

To add another interaction pattern, make it update the owned preview and call the
same commit operation. Keep gesture thresholds and sizing policies in the in-game
theme, add cancellation/order-equivalence cases to `GameGUITouchHarness`, and
capture the result through the production renderer. Do not duplicate construction
rules or adapt another presentation's composed screen.

[Mobile index](README.md) · [Documentation index](../README.md).
