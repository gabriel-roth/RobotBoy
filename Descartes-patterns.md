# How Descartes makes its patterns

This is a plain-language guide to what happens inside [Descartes](Descartes.md): where the drums come from, how the percussion decides when to play, and what the randomness and the fills do. For what each control does, see the [manual](Descartes.md).

In short, the drums are read from a map. The percussion listens to the drums and plays what suits them. Fills rework whatever is playing at the time.

## The drums: a map of rhythms

The kick, snare and hat come from Mutable Instruments Grids. Picture a map with a different drum pattern at each landmark. **X** and **Y** choose where you stand. Between landmarks you hear a blend of the nearest ones, so moving slowly changes the groove gradually.

The map doesn’t simply say “hit here, rest there.” It says how important each hit is to the groove. The density knobs decide how far down that list to go: turned low, you hear only the essential hits, and as you turn up, the less important ones join in. That’s why a pattern still makes sense when it’s very sparse.

## The percussion: listening to the drums

The two hands, the bell and the shaker don’t have patterns of their own stored on the map. Descartes works out their parts from what the drums are doing.

To make this possible, we analyzed a large collection of drum recordings and songs stored as MIDI. We looked at where percussionists tend to play: on which part of the bar, and with or without a kick, snare or hat at the same moment. Descartes contains a summary of those habits, not the recordings or any pattern copied from them.

Each part learned from its own family of instruments:

| Part | Learned from |
|---|---|
| **HAND HI** | High bongos, congas and timbales |
| **HAND LO** | Low bongos, congas and timbales |
| **BELL** | Cowbells, agogo bells, claves and wood blocks |
| **SHAKER** | Shakers, tambourines, maracas, guiros and triangles |

You can patch any sounds you like; these are just where the rhythms come from.

As the bar plays, each percussion part considers two things at every step: where it is in the bar, and which drums are playing right now. If that’s a moment when its kind of instrument would typically play, it does.

The map still matters. The habits were learned separately for each area of it, so the same kick and snare can get different percussion in different places.

## How that differs from Grids

| | Drums | Percussion |
|---|---|---|
| **Where the rhythm comes from** | Read from the map | Worked out from the drums, the place in the bar and the area of the map |
| **If you change the kick’s density** | The snare and hat stay the same | The percussion can change to suit |
| **If you move X or Y** | The pattern blends toward a neighboring one | The percussion follows the new drums, and its habits shift too |

Because the percussion responds to the drums, a small change to the kick, snare or hat can rearrange the parts around it. Nothing random is involved: with **CHAOS** and **VARY** all the way down, the same settings always give the same pattern.

## Sharing the space: RATIO and INTERPLAY

**RATIO** decides how much of each group you hear. At 0% there is no percussion, and the drums play as they would on Grids. As you turn it up, the drums drop their less important hits and the percussion fills in, until a few main drum hits support a busy percussion section.

**INTERPLAY** decides where the percussion goes, not how much there is. Turned down, the parts pay less attention to one another and pile up on the same steps more often. Turned up, they leave more room for the drums and take turns with each other, so it sounds more like a conversation.

## Two kinds of randomness: CHAOS and VARY

Both make changes that are different each bar, but they work on different parts and in different ways.

**CHAOS** makes the drums busier by surprise. In each bar, the kick, snare and hat each get a random push, which brings in hits that were just below the surface and can add accents. It only ever adds to the drums; it never takes a hit away. Since the percussion listens to the drums, it often shifts in response.

**VARY** loosens up the percussion and leaves the drums alone. It makes some hits more likely and others less likely, so a part can gain a hit in one place and lose one in another. The hits that suit the moment best tend to survive, so a little sounds like a player who never repeats a bar exactly, and a lot sounds like someone improvising.

- For a steady beat with lively percussion, turn up VARY and leave CHAOS down.
- For drums that throw in extra hits, with percussion reacting to them, turn up CHAOS.
- If you like a bar that comes up, press **FREEZE** to keep repeating it.

## Fills

Fills aren’t stored patterns. When one is due, Descartes takes the bar that’s playing, including anything CHAOS and VARY have done to it, and reworks the end of it. So the same type of fill comes out differently over different grooves.

The types work in a few ways:

- **Looping or repeating what’s there:** Repeat, Rush, Echo, Ratchet and Double.
- **Giving the rhythm to other parts:** Swap.
- **Adding to what’s there:** Gaps puts hands where the kick and snare are silent, and Build piles up parts toward the next bar.
- **Replacing the drums with a set figure:** Cut, Threes and Roll.

If the groove is already busy, several of these clear some parts out first so you can hear the fill. With **TYPE** on Random, you never get the same type twice in a row.

The main pattern keeps its place underneath, so when the fill ends the groove picks up on the next downbeat as if nothing had happened. The [manual](Descartes.md#fills) describes each type.

## Euclidean mode

Euclidean mode doesn’t use the map or the learned habits. Each drum plays evenly spaced hits in a loop of its own length, and each percussion part fits into the gaps of one of the drums. CHAOS sets the length of the hat’s loop here, so the only randomness comes from VARY, which nudges some percussion hits to a neighboring step.
