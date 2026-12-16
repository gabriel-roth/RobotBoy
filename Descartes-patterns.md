# How Descartes makes its patterns

For what each control does, see the [manual](Descartes.md).

In short:

- the drums are read from a map,
- the percussion listens to the drums,
- fills rework whatever is playing.

## The drums

The kick, snare, and hat patterns come from Mutable Instruments Grids. Picture a map with a different drum pattern at each landmark. **X** and **Y** determine where you stand. Between landmarks you hear a blend of the nearest ones, so small moves make small changes to the groove.

The patterns on the map don’t just say where the hits go — they say how important each hit is to the groove. The density knobs decide how far down that list to go: with a part’s density turned low, you hear only the essential hits, and as you turn it up, the less important ones are added.

## The percussion

The two hand drums, the bell, and the shaker don’t have patterns of their own stored on the map. Descartes determines their parts from what the drums are doing. To make this possible, we analyzed a large collection of drum performances and songs in MIDI format. We looked at where percussionists tend to play: where in the bar, and which drums they play along with.

Each part learned from its own family of instruments:

| Part | Learned from |
|---|---|
| **HAND HI** | High bongos, congas, and timbales |
| **HAND LO** | Low bongos, congas, and timbales |
| **BELL** | Cowbells, agogo bells, claves, and wood blocks |
| **SHAKER** | Shakers, tambourines, maracas, guiros, and triangles |

(You can patch any sounds you like; that’s just where the rhythms come from.)

Note:

- The percussion habits were learned separately for each area of the map, so the same kick and snare pattern can get different percussion at different X and Y settings.
- The percussion works differently from Grids: changing the kick density doesn’t affect the snare or the hat, but it can change where the percussion lands.
- The percussion patterns aren’t random: with **CHAOS** and **VARY** all the way down, the same settings always give the same pattern.

## How drums and percussion interact

**RATIO** determines how much of each group you hear. At 0% the percussion channels don’t trigger and the drums play as they do on Grids. As RATIO increases, the drums drop their less important hits and the percussion fills in, until a few main drum hits support a busy percussion section.

**INTERPLAY** determines how much the percussion parts avoid the drums and each other. At low values, they land on the same steps more often. Turned up, they leave more room.

## Randomness

**CHAOS** and **VARY** add randomness to the drum and percussion parts, respectively, but they work in different ways.

**CHAOS** makes the drums busier. In each bar, the kick, snare, and hat each get a random push, which brings in hits that were just below the surface and can add accents. It only ever adds hits; it never takes a hit away. The percussion shifts in response to the additional drum hits.

**VARY** makes some percussion hits more likely and others less likely, so a part can gain a hit in one place and lose one in another. The hits that suit the moment best tend to survive, so a little sounds like a player making small changes on the fly, and a lot sounds like improvising.

If you like a bar that comes up, press **FREEZE** to lock it in.

## Fills

A fill in Descartes is not a stored pattern but a set of instructions for changing a pattern. When a fill is due, Descartes takes the bar that’s playing and applies those instructions. So most types of fill come out differently over different grooves.

The types are:

| Type | What it plays |
|---|---|
| **Cut** | Silence, then two snare hits |
| **Swap** | The hat and shaker rhythm on snare and hands, and the kick rhythm on the bell |
| **Threes** | Snare and kick in groups of three sixteenths |
| **Repeat** | The first eighth note of the fill, looped |
| **Rush** | The opening of the bar, in shorter and shorter loops |
| **Echo** | Repeats of the snare, hands, and bell, three and six sixteenths later |
| **Gaps** | The hands, on every sixteenth the kick and snare leave empty |
| **Ratchet** | Snare and hat hits repeated two, three, then four times per sixteenth |
| **Roll** | A snare roll that doubles in speed at the end, with no kick |
| **Double** | The pattern at double speed, on top of the pattern itself |
| **Build** | Sixteenths on the hat, joined by the low hand, the snare, and the kick |

If the groove is already busy, several of these clear some parts out first so you can hear the fill.
