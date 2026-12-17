# NPCs: factions, perception, movement, brains and squads

**Status:** steps 1-2 built (factions, perception and memory; health, a
rifle, walking, the goal brain and a militiaman patrolling the outpost);
steps 3-6 are the plan. All of it is game code in the sandbox; nothing here
is engine API.

How the game's NPCs are put together so they can walk and drive around the
world, notice things, fight as a team and take sides, without one system
having to know how the others work. This is game code (`sandbox/src/ai/`),
built on engine features the game already has: the navmesh
(`ve::NavMeshSurface`, `ve::NavAgent`), physics queries, `ve::Vehicle`, road
splines, world streaming and the debug draw.

## The shape

```
   Perception ──► Memory ──► Brain (picks a goal) ──► Actions ──► Mover
       ▲                       ▲        ▲                          │
   Factions             Squad orders   Faction table        foot / vehicle
```

Each box only talks to its neighbours through plain data:

| Part | Knows about | Does not know about |
|---|---|---|
| Factions | who is on which side, and how each side feels about the others | who is near whom |
| Perception | what an NPC can see and hear, and what it remembers | what the NPC will do about it |
| Brain | the NPC's memory, its squad's orders, its own state | how it moves, who the player is |
| Mover | how to get from here to there on foot or by vehicle | why it is going there |
| Squad | its members' shared memory and the group's goal | how each member carries out an order |

## 1. Factions (built)

Every actor that takes sides has a `Faction` component naming its faction.
That includes the player, NPCs, and later occupied vehicles and outposts.
The table of factions and how they feel about each other is data:
`sandbox/assets/ai/factions.json`.

```json
{
  "factions": [
    {"id": "player", "name": "Drifter", "combatant": true, "color": [0.3, 0.7, 1.0]},
    {"id": "ridge_volunteers", "name": "Ridge Volunteers", "combatant": true, "color": [0.9, 0.6, 0.2]}
  ],
  "relations": [
    {"from": "ridge_volunteers", "to": "player", "reputation": -10}
  ]
}
```

- **Reputation** runs from -100 to 100: how `from` feels about `to`. It is
  one-way, so a gang can hate the militia while the militia only distrusts
  the gang. A pair that isn't listed is 0 (neutral). A faction is always
  friendly to itself.
- **Stance** comes from reputation: hostile at -50 or below, wary below 0,
  neutral from 0 to 49, friendly at 50 or above. Wary NPCs watch, and hostile
  ones attack on sight.
- **Non-combatants** (`"combatant": false`, the villagers) are never a
  threat. Others leave them alone even when they dislike their faction.
- **The player isn't special.** The player is just an entity of faction
  `player`. "Search for the player" becomes "search for the last known
  hostile", so a patrol meeting a rival outpost, or two factions fighting
  each other without the player, needs no extra code.
- **Reputation can change** with `FactionTable::adjust`, for example when
  someone shoots at a faction. Saving it with the game comes with step 4.
- **Grudges.** An NPC that is attacked marks its attacker hostile in its own
  memory, whatever the faction table says, so a provoked villager or a
  friendly-fire incident are handled locally.

## 2. Perception and memory (built)

`Perceivable` marks anything that can be noticed and where to look at it.
`Perception` gives an NPC senses and a memory.

**Sight** runs every `interval` seconds, not every frame, at a different
point in the interval for each NPC so they don't all run on the same frame:

- It looks at `Perceivable`s within `sightRange` and inside the view cone
  (`fov`). The `peripheralFov` around it notices at a third of the rate.
- It casts a line-of-sight ray from the eye to the target's centre. Hitting
  the target's own body counts as seen; hitting anything else in front of
  it counts as blocked.
- **Seeing is gradual.** Each known entity has an `awareness` from 0 to 1.
  While the target is in view, awareness rises at
  `visibility × angle × distance / detectTime` per second. It reaches 1
  ("spotted") in about `detectTime` seconds up close, slower at the edge of
  the view or far away. This is the stealth hook: crouching or darkness
  lower the target's `visibility`. Awareness under 1 falls back when the
  target leaves view.

**Hearing.** `Perception::emitSound(scene, Stimulus)` reaches every NPC
within the stimulus's range: gunshots, engines, explosions, footsteps.

- A sound with a known source raises that source's awareness, by more the
  closer the listener is, and updates its last known position.
- A sound with no source becomes the NPC's latest **disturbance**,
  something to investigate (step 3).

**Damage.** `Perception::onAttacked(attacker, from)` makes the attacker
fully known and hostile (a grudge).

**Memory** is the list of known entities. Each entry keeps:
- the entity's id and faction;
- its last seen position and velocity;
- the time it was last perceived;
- its awareness and confidence;
- whether it can be seen right now, how it was noticed, and whether it is
  hostile (the faction table or a grudge).

Confidence fades from 1 to 0 over `memorySeconds` after the entity was last
perceived, and then the entry is forgotten. `bestThreat()` returns the
spotted hostile combatant that is the most recent and closest. The brain
acts on memory, not on the world:
- "Search" means going to an old entry's last position.
- "Investigate" means going to a disturbance.

**Cost.** One sphere query and one ray per candidate per interval. An NPC
that sees 10 others at a 0.2 s interval costs 50 rays a second.

**Debug overlay.** Turn on the "AI perception" channel in the F1 overlay's
debug draw section. It draws:
- each NPC's view cone, coloured by its faction;
- a line to each entry in its memory: red for hostile, yellow for wary,
  grey for neutral, green for friendly, fading with confidence, solid when
  spotted;
- each entry's awareness as text.

## 3. The brain: goals picked by score, small scripts inside (built: step 2)

The brain scores a handful of goals every few hundred milliseconds from
memory and context, and runs the best one. A goal only takes over when it
beats the current one clearly (hysteresis), so NPCs don't flicker between
goals.

| Goal | Score | When |
|---|---|---|
| Patrol | 0.1 | always: walks the route's waypoints, pausing and looking around at each; without a route, stays home |
| Watch | 0.35 | a wary (not hostile) stranger is in view within 25 m: stops and keeps an eye on them, for 12 s unless they come within 6 m |
| Investigate | 0.5 | a noise with no source, or a half-seen hostile or wary figure (awareness 0.25-1): walks there and looks around |
| Search | 0.7 | a threat seen earlier is out of view for 1.5 s: runs to where it was heading, then checks a few navmesh points around it, then gives up |
| Engage | 0.9 | a threat is in view or was in the last 1.5 s: aims, closes in beyond `engageRange`, fires after a reaction time |
| TakeCover, Flee | | not built yet (planned: under fire or reloading in the open; outmatched, or a civilian facing any threat) |
| FollowOrder | | the squad's order (step 3) |

The brain thinks every 0.25 s; a goal takes over only when it beats the
running one by 0.05, or when the running one says it's done. The goals are
in `Goals.cpp`; `makeGoals()` lists them.

**Aim.** A shot's error (cone half-angle) is the archetype's `accuracy` +
1° per 40 m + 1.5° per m/s of the target's speed, plus the rifle's own
`spread`. At 22 m that gives the militia about a 45 % hit rate and the
raiders about 15 %.

Each goal runs a short, linear script of actions such as moveTo, aim, fire,
reload or play animation; a tiny state machine is enough inside a goal.
Adding a behaviour means adding one goal class and its scoring.

NPC types are archetypes, entries of `sandbox/assets/ai/archetypes.json`:
faction, model, uniform colours (by material name), health, senses, rifle
and skill (`accuracy`, `reactionTime`, `engageRange`, walking and running
speeds, `canDrive`). A rifleman and a raider differ only in data. Two exist:
`militia_rifleman` and `gang_raider`.

Why not one big behaviour tree or GOAP:
- Reactive interrupts (shot at mid-patrol) turn a single tree into
  spaghetti.
- GOAP plans are hard to debug and tune.
- Scored goals keep each behaviour self-contained and the choice between
  them visible: the overlay prints the scores.

## 4. Movement: one interface for foot and vehicle (foot built: step 2)

The brain only ever says "get me there". It never knows whether it is
walking or driving.

```cpp
struct Mover {
    virtual void moveTo(glm::vec3 target, Urgency urgency) = 0;
    virtual MoveState state() const = 0;   // moving, arrived, blocked
};
// FootMover    -> ve::NavAgent
// DriverMover  -> drives a ve::Vehicle along a route
// Passenger    -> does nothing; the driver moves it
```

- **The route planner chooses foot or vehicle.** It compares walking with
  walking to a vehicle, driving and walking the rest, and picks the cheaper.
  Archetypes say whether an NPC may drive (`canDrive`).
- **Getting in and out are actions that swap the Mover.** They reuse the
  `DriveSeat` the player uses, so mounting is the same code for both.
- **Vehicle paths** run on a road graph built from the road splines, with a
  coarse navmesh baked for a car-sized agent for short off-road stretches.
  The jeep's driving controller is its first user.

## 5. Squads (next)

A `Squad` is an object of its own, not a leader NPC. It owns:

- **Shared memory.** A member's sighting reaches the others after a short
  radio delay. That gives a gameplay hook: take out the radio operator.
- **The group's goal and orders:**
  - patrol a route;
  - engage, with roles such as suppress, flank and cover;
  - search the points spread around the last known position
    (`NavMeshSurface::randomPointNear`);
  - retreat and regroup.
- **Attack tokens.** Only N members fire at once, which keeps fights
  readable and cheap.

A member's FollowSquadOrder goal usually wins, but survival goals such as
TakeCover can override it. That gives teamwork without every NPC reasoning
about every other NPC.

## 6. Routes and sites (next)

**Routes** are data placed in the scene and authored in the editor or
generated (as `game_outpost.py` places the road sign):

- waypoints, each with an optional action (wait, look around, dismount,
  check a building);
- a mode (foot or vehicle);
- loop or back-and-forth;
- the squad that walks it.

Vehicle routes follow the road splines. An interrupted patrol resumes at
the nearest waypoint.

**Sites** (outposts, camps) have:
- a faction;
- an alarm state;
- a garrison squad;
- the routes of their patrols.

A patrol that perceives a hostile site compares its own strength with the
site's and chooses: attack, report and go around, or call reinforcements.

## 7. Off-screen simulation (later, planned for now)

- Squads near the player run in full: bodies, senses, brains.
- Far squads are tokens moving along the route and road graphs, and their
  meetings are settled by comparing strength.
- When the player comes near, a token becomes a full squad again (world
  streaming already does this for terrain and foliage).

Making the squad the unit of simulation from the start keeps this cheap to
add later.

## Build order

Each step is playable and tested (`SAVANNA_AUTOTEST=ai`):

1. **Factions, perception, memory, debug overlay.** Built (below).
2. **Health, a rifle, FootMover, and a brain with Patrol, Watch,
   Investigate, Search and Engage; one militiaman patrolling the outpost.**
   Built (below).
3. Squads with shared memory and orders; patrol routes on foot.
4. Vehicle driving, getting in and out, and the route planner choosing
   between foot and vehicle; saving reputations.
5. Sites and the outpost garrison.
6. Off-screen simulation.

## What is built

| File | What |
|---|---|
| `sandbox/src/ai/Faction.hpp/.cpp` | `FactionTable` (loads `ai/factions.json`, reloads when it changes; stance, hostility, `adjust`) and the `Faction` component |
| `sandbox/src/ai/Perception.hpp/.cpp` | `Perceivable`, `Perception` (sight, hearing, attacks, memory, `bestThreat`), `Stimulus`, the "AI perception" debug channel |
| `sandbox/src/ai/Combat.hpp/.cpp` | `Health`, `Weapon` (a hitscan rifle: rate, magazine, reloading, a muzzle flash, every shot heard), `applyDamage` (NPC health or the player; a grudge, and the victim's faction likes the attacker's 15 less per hit) |
| `sandbox/src/ai/Mover.hpp/.cpp` | `Mover` (moveTo, stop, state) and `FootMover` (the NavAgent, walking or running; a move fails after 3 s without progress) |
| `sandbox/src/ai/Brain.hpp/.cpp`, `Goals.hpp/.cpp` | the brain and its goals |
| `sandbox/src/ai/Npc.hpp/.cpp` | `Npc`: the body (the villager model as a stand-in, recoloured, with a stand-in rifle in its right hand and the arm aimed by IK), its parts, the archetype, routes, dying (it lies down; others forget it), the "AI brains" debug channel |
| `sandbox/src/ai/Route.hpp` | `Route`: next to a Spline, makes it a patrol route (foot or vehicle, loop or back and forth, the pause at each waypoint) |
| `sandbox/src/AutoTestAi.cpp` | the `ai` autotest steps |
| `sandbox/assets/ai/archetypes.json` | `militia_rifleman`, `gang_raider` |
| `sandbox/assets/ai/factions.json` | the factions: `player`, `ridge_volunteers` (the outpost's militia), `salt_road_gang` (raiders, hostile to everyone), `villagers` (non-combatants) |

The player is a `player` combatant and the villagers are `villagers`
non-combatants, both `Perceivable`. The player's footsteps are heard 6 m away
(15 m sprinting) and their shots (V) 120 m away; a shot that hits an NPC
does 25 damage.

**In the outpost.** `game_outpost.py` adds a navmesh over the site
(`Navigation`, 160 m square), a `Perimeter patrol` route inside the fence
and `Rifleman Dube` (`militia_rifleman`) walking it. Militia are wary of the
player: he watches you, and fights back if you shoot him.
`SAVANNA_AI_LOG=1` logs every NPC's goal changes and waypoints (`[ai]`
lines); F1 > Debug draw > "AI brains" and "AI perception" show them in
the world.

**Tests.** `SAVANNA_AUTOTEST=ai` (steps 92-93, no GPU, 4 s).

Step 92 puts a
militia observer 300 m above the camp, so nothing of the world is in the
way, with:
- a raider in front;
- a militiaman and a villager in front;
- a raider behind it;
- a raider behind a wall.

It checks:
- **Factions:** stances and non-combatants.
- **Sight:** spotting is gradual and lands on time; the right stances; that
  it sees nothing behind it or through the wall.
- **Hearing:** a gunshot from the raider behind makes it known; a noise with
  no source becomes a disturbance.
- **Grudge:** being attacked by the villager makes it hostile.
- **Memory:** a raider gone from view is remembered at its last position,
  then forgotten after `memorySeconds`.

Step 93 puts a militiaman on the camp's navmesh, with a three-point route,
the player out of the way. It checks that he:
- patrols the route (3 waypoints);
- investigates a noise behind him: goes there and looks around;
- sees a raider and engages it, and kills it (factions fighting without the
  player);
- hears a second raider fire, comes and engages; when it vanishes, searches
  its last position and around, then gives up;
- hears the player sprint up, watches them and holds fire;
- when the player shoots him, is hurt, holds a grudge and fights back (the
  militia's reputation with the player drops to -35).
