---
name: robotboy-panel-design
description: Use when designing, editing or recoloring a RobotBoy module panel (anything in panel-specs/), including choosing plate colors, title treatment, labels, spacing or control groupings. Gives RobotBoy's house style; use alongside vcv-panel-gen's vcv-panel skill, which covers the tool and general layout math.
---

# RobotBoy panel design language

vcv-panel-gen is style-neutral. This file is the style: what makes a panel look like
RobotBoy. Where it gives a number, it wins over the starting numbers in the
`vcv-panel` skill.

It describes what the specs in `panel-specs/` do, so it is a record of habits, not a
list of laws. When a panel and this file disagree, the panel's spec is the truth for
that panel. For a new panel, start from the newest relatives (Lyrebird, Weaver,
Skylark, Mockingbird, Descartes) rather than the older ones (Loooop, Löp, MF-20).

## Base

- Dark grey background `#3d3d3d`, white upper-case Futura labels, dark screws:
  `panel-specs/theme.yaml`. Vespid's gold edition is the one different background.
- Title in Shuttleblock Demi, color `#e8e8e8` (white at 88% over the background, so it
  sits softer than the labels). Set `title_color` in the spec's `theme:` block.
  Descartes and Comte use Shuttleblock Bold.
- `screws: none` when the module widget draws its own corners.

## Plates

Controls are grouped on **plates**: rounded background rects (`zones:`), one per
function. This is RobotBoy's main grouping device.

- 1.5 mm from the panel edges, 2.0 mm between plates, `rx: 2`.
- On the newer panels, plates start at y 17 (below the title band) and end at y 123.
- Two kinds of fill:
  - **Tint**: a muted color at about 0.55 opacity over the background.
  - **Opaque**: a color at opacity 1, often an old tint's effective color mixed in
    advance. Use it where plates touch or overlap, since stacked translucent fills
    would show a seam, or for a stronger color.
- Pick tint colors composited over `#3d3d3d`, never as a bare hex: `#cf99a5` at 0.5 is
  a muted rose, not pink. vcv-panel-gen's `picking-panel-rect-colors` skill does this;
  set its `CONFIG` to `bg: '#3d3d3d'`, `labelColor: '#ffffff'`.
- The older 0.14–0.25 tints (Loooop, Löp, MF-20, Onbetap, Ondes) are an earlier style.

Colors in use:

| Role | Fill | Opacity | On |
|---|---|---|---|
| Outputs, neutral grey | `#9a9a9a` | 0.55 | Skylark, Lyrebird, Mockingbird, Descartes |
| Slate blue | `#7f9fb3` | 0.55 | Skylark, Lyrebird, Comte, Tune |
| Sage | `#9aa883`, `#8a9a83` | 0.55 | Skylark, Descartes, Lyrebird |
| Tan | `#b98f6a` | 0.55 | Skylark |
| Plum | `#713957` | 0.65 or 1 | Mockingbird, Cuckoo, Comte, Weaver |
| Opaque slate | `#61737e` | 1 | Mockingbird, Cuckoo |
| Opaque olive | `#928652` | 1 | Mockingbird, Chick |
| Magenta | `#b8466a` | 1 | Lyrebird |
| Lavender | `#9a8fb0` | 0.4 | Lucarne |
| Rose | `#cf99a5` | 0.5 | Particules |
| Display background | `#0c0e10` | 1 | Lyrebird, Mockingbird, Cuckoo |

## Title

- On the bird-family panels: size 9.5, tracked out (2.3 to 3.7), centered vertically
  in the 17 mm band (`dy: 2.75`), ink flush left at 1.5, level with the display's or
  plate's left edge.
- Sibling panels share a title baseline so they line up in the rack (Particules,
  Retours and Lucarne: size 6.35, `dy: 1.211`).

## Spacing

Center to center, in mm:

| Relationship | Spacing |
|---|---|
| Knob beside its jack | 10.5 |
| Button beside its jack | 8.5 |
| Knob stacked over its CV jack | 12 |
| Previous / center / next buttons | 8.7 apart, chevrons 4.5 outside |
| Stereo L/R jacks | 9.7, one shared label at the midpoint |

- Labels go above controls inside a plate. In the I/O row they go below the jacks.
- Within a plate, blocks and margins are spaced by equal gaps computed from drawn
  widths (glyphs and chevrons included), not by equal centers.
- Rows and plate edges line up with neighbouring plates and sibling panels where they
  can.

## Recurring details

- A knob or button stacked over its jack gets a connector bar on most panels. Pairs
  side by side usually don't (MF-20 and Onbetap's Drive rows do, drawn as thin zones).
- The main output jack can sit in a ring: a white 10.7 mm circle with a `#707070`
  9.2 mm circle inside (Skylark, Weaver, Lyrebird).
- CV trims with a random/feedback function carry end-of-travel glyphs, 4.0 out and
  1.9 down from the trim (Skylark, Weaver). Reuse `panel-specs/glyphs/` before drawing
  new ones.
- Signal flow between plates is shown with small triangles folded into the plate's own
  outline, in its own fill: zone `arrows:` at the tool's default size (3.0 wide, 1.4
  deep), pointing into the 2 mm gap. Center them on the edge or on the row they target.
  Where an arrow targets a specific jack row on the next plate, cut a matching
  `notches:` into that plate instead. Don't use separate glyphs, chevrons or larger tabs.
- Small displays and readouts inside a rounded plate get square corners (`rx: 0`), so
  there is no rounded rect within a rounded rect. Main displays on the bare panel keep
  rounded corners to match the plates.
- Large tone-on-tone plate names (size 5.0, 18% darker than the plate) are Lyrebird's.

## Spec habits

- Record each position's derivation in the spec's comments, so it can be recomputed
  rather than re-tuned.
- Judge a concept before its placements. Lyrebird's INPUT plate went through five
  rounds of fieldset placements before the fieldset itself was rejected.
- After settling a new convention with the user, add it here, not to vcv-panel-gen.
