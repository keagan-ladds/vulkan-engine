# NPCs: factions, perception, movement, brains and squads

**Status:** steps 1-6 built (factions, perception and memory; health, a
rifle, walking, the goal brain; squads; driving, getting in and out, walk or
drive, saved reputations; sites with an alarm, reserves and reinforcements,
patrols that size up hostile sites; at the outpost a section on foot, a jeep
patrol on the road and a gate guard; squads far from the player run
off-screen as tokens). All of it is game code in the sandbox; nothing here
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
| Engage | 0.9 | a threat is in view or was in the last 1.5 s (in a squad of two or more, 4 s: `suppressTime`): aims, closes in beyond `engageRange`, takes cover, fires after a reaction time; pinned down, keeps to cover and holds fire (below) |
| Retreat | 0.95 | its squad is falling back (`Squad::retreating`): runs to its place round the regroup point, facing the threats, and doesn't fire |
| Flee | 0.97 | a civilian (no rifle) knows of an armed enemy, or heard a shot, within `fleeRange` (50 m) in the last `calmAfter` (8 s); or an armed NPC with no squad mates left is below `woundedBelow` (30 %) of its health with a threat about: runs `fleeDistance` (40 m) away from it, and again while it is still near (once running, it keeps on till the threat is 1.6 × `fleeRange` away) |
| Follow | 0.2 | a squad member other than the leader: keeps its place in the wedge behind the leader (runs when more than 8 m off); stops and looks around when the leader stops |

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
speeds, `canDrive`). A rifleman and a raider differ only in data. Three
exist: `militia_rifleman`, `gang_raider` and `villager` (unarmed: an
archetype without a `weapon` is a civilian, who runs from danger).

Why not one big behaviour tree or GOAP:
- Reactive interrupts (shot at mid-patrol) turn a single tree into
  spaghetti.
- GOAP plans are hard to debug and tune.
- Scored goals keep each behaviour self-contained and the choice between
  them visible: the overlay prints the scores.

## 4. Movement: one interface for foot and vehicle (built: steps 2 and 4)

The brain only ever says "get me there". It never knows whether it is
walking or driving.

```cpp
struct Mover {
    virtual void moveTo(glm::vec3 target, Urgency urgency) = 0;
    virtual MoveState state() const = 0;   // idle, moving, arrived, failed
};
// Traveller    -> the NPC's Mover: picks foot or vehicle for each trip
// FootMover    -> ve::NavAgent
// DriverMover  -> drives a ve::Vehicle along a navmesh path
```

- **The Traveller chooses foot or vehicle** (`Driving.hpp`). Trips shorter
  than `driveDistance` (40 m) are walked. For a longer one, an NPC that may
  drive (`canDrive`) takes the squad's vehicle or the nearest free one within
  `vehicleSearch` (35 m), if getting there isn't half the trip. It walks to
  the door, gets in, waits up to `boardWait` (15 s) for its squad, drives,
  gets out near the target and walks the rest. A vehicle route
  (`Route::Mode::Vehicle`) is always driven, and the driver stays aboard
  between waypoints.
- **Getting in and out** (`Npc::enterVehicle`, `exitVehicle`) use the same
  `DriveSeat` the player uses. It now has an NPC driver's seat and three
  passenger seats (`board`, `leave`). Seated NPCs leave the navmesh and
  physics, sit (thighs and shins posed over the Idle clip), and only turn
  their heads. Getting out puts them on the navmesh beside their door.
- **Passengers.** A squad member whose leader is at a wheel walks to a free
  passenger door and gets in while the vehicle stands. Passengers get out
  when it has stopped and the driver has gone, or there's a fight.
- **Contact.** Nobody gets in with a threat in sight. A driver who meets one
  stops, and everyone gets out and fights on foot; nobody fires from a seat.
- **In a vehicle's way** (`Knockdown.hpp`). An NPC on foot sees a vehicle
  that will pass over it within 1.5 s, and after 0.35 s runs aside
  (`FootMover::stepAside`), then goes on with what it was doing. One that is
  hit at 1.5 m/s or more falls as a `ve::Ragdoll`, thrown to the side it was
  on, lies a moment and gets up (there is no clip: a crouch is posed over
  Idle). From 8 m/s there is blood. It isn't hurt and holds no grudge.
  Its capsule still doesn't collide with vehicles: the hit is a query.
  A grenade (`blast`, Grenade.hpp) throws those near it the same way and they
  lie longer; further off, or behind a wall close to it, they are stunned:
  bent over, doing nothing for a few seconds (`Npc::stun`). Those in a
  vehicle aren't affected.
  `SAVANNA_NPC_DODGE=0` makes them stand there, to try it with
  `SAVANNA_DRIVE`.
- **Roads.** The roads are a network (`RoadNetwork`, ai/Roads.hpp): every
  `TerrainSpline` at least `roadWidth` (2.5 m) wide, tracks included
  (narrower ones are footpaths), joined where two meet (an end of one beside
  another, a T, or two crossing, an X). A driver keeps to the network when a
  road passes within `roadReach` (25 m) of where it starts and one within
  25 m of where it is going, they are connected, and the road part is 20 m
  or more: it leaves the navmesh onto the nearest road, merging at an angle,
  takes the shortest way along the centre lines (Dijkstra over the ends and
  junctions; several roads if need be), and takes the navmesh off it at the
  end, going round anything on a road on the navmesh. Otherwise it drives the
  navmesh path across country.
- **The vehicles' navmesh.** A scene can have a second `NavMeshSurface`
  with a 1.2 m agent radius ("Vehicle navigation" in the savanna and the
  outpost: half a jeep's width and a little more, 0.4 m cells), so drivers'
  paths keep clear of walls and don't squeeze through gaps people use.
  Drivers and riding off-screen tokens use it
  (`NavMeshSurface::find(scene, kVehicleClearance)`), the walkers' one where
  it has nothing near the destination.
- **Turning round.** When where it's going is behind it (more than 100
  degrees off the nose), the driver checks once a trip for room for a U-turn:
  the half circle its middle sweeps on full lock must stay on the road it is
  on and `turnMargin` (1 m) of verge, or, off a road, on the vehicles'
  navmesh. With room, it turns in one arc (and doesn't replan while it
  swings off the path). Without, it turns in three points: stops, forward on
  full lock until the front reaches the edge, back on the other lock until
  the rear does, and forward again (more points if need be, up to 7 legs;
  `threePointTurns` counts them).
- **A long walk takes a vehicle when it can.** A trip set out on foot for
  want of a vehicle, or during a fight, is looked at again every 2 s.
- **Driving** (`DriverMover`): the path, followed by pure pursuit. It
  steers onto the arc through a point `lookAhead` (5 m, plus 0.5 s of
  travel) along the path. It slows for that arc, for bends up to 30 m ahead
  and for the end; replans when 6 m off the path; and backs up the other way
  round when stuck (`stuckTime`).
- **NPC capsules** are kinematic, on a collision layer of their own ("NPCs")
  that doesn't collide with the Default layer, so walking into a parked jeep
  doesn't shove it. Rays (shots, sight) still hit them.

## 5. Squads (built: step 3)

A `Squad` is an object of its own, not a leader NPC. Members name it in
their `squad` field; the first one alive leads, and when it dies the next
one does. It owns:

- **The route.** The squad's `route`: the leader walks it (Patrol) and the
  others keep their places in a wedge behind it, `spacing` metres apart
  (Follow).
- **Shared memory (the radio).** What a member sees or hears reaches the
  others `radioDelay` (1 s) later, at most once a second per entity, marked
  `Sense::Radio` (`Perception::share`). A member that can't see the enemy
  still knows where it was, and joins the fight or the search. A gameplay
  hook for later: take out the radio operator.
- **Attack tokens.** Only `attackTokens` (2) members fire at once, each for
  `tokenTime` (4 s). One without a token works round to its own side of the
  target, aiming, ready to take over. A member whose token ran out lets one
  that has been waiting go first, so all of them get a turn.
- **The search.** Each member searches its own sector round the last known
  position (`Squad::searchPoint`), so the squad spreads out.

Nobody shoots a friend: before each shot `Weapon::friendInLine` checks the
cone of fire, before and beyond the target, for anyone the shooter is
friendly with. If one is there the shooter holds fire and steps a few metres
aside.

**Cover** (`EngageGoal`, built after step 5). In a fight, with the target in
sight, an NPC looks for cover within `coverRadius` (12 m) every 2 s: a spot
on the navmesh where a ray at chest height (0.9 m) towards the target's eyes
meets something static within 2 m, while one at eye height (1.55 m) is clear
all the way, so it can see and fire over it. Low walls, sandbags, a rock or
the lie of the land count; a building it can't see past doesn't. It takes the
nearest such spot that is no closer than 8 m to the target, within
`engageRange`, not much further away than where it stands, and not held by a
friend. It runs there without firing, then fires from it. A spot the target
can now see round is given up for another; one it can't reach in 6 s is
skipped for 15 s. Squad members only take an attack token when they can use
it (the target in sight, not running to cover or stepping out of a friend's
line), so the tokens keep going round; one that can't use its token (a
friend in its line, the target out of sight) gives it back at once
(`Squad::returnToken`). A wall put up in play needs
`NavMeshSurface::rebuild(area)` before the navmesh goes round it.

**Suppression** (built after step 6). Every round, the player's too, pins
down the NPCs it hits or passes within 2.5 m of (`suppressAlong`,
`Npc::nearMiss`): their `suppression()` rises by 0.2 a round and falls by
0.6 a second, so one rifle (about 3 rounds a second) can't pin anyone down
on its own but two can. At 1 or more an NPC is suppressed: in a fight it
looks for cover even while closing in, and once it has a spot it keeps its
head down there and holds fire; with no cover it fires back, wider (+4°).
A near miss also tells it where the shot came from. Rounds from its own side
that hit it are taken as accidents, not grudges.

**Suppressing fire.** A squad member with an attack token whose target ducks
out of sight keeps firing at where it was last seen, for up to
`suppressTime` (4 s) and within `engageRange`, a little wider (+3°); the
others close in on the spot. Then Search takes over, as before.

**Falling back and regrouping** (`Squad::tactics`, twice a second awake).
When the members alive are at most `retreatBelow` (half) of the most it has
had, and the threats its members know of (alive, perceived in the last 10 s)
are at least as many, the squad falls back: to its home if that lies away
from the threats and not much further, else `retreatDistance` (40 m)
straight back, on the navmesh. Its members run there (Retreat) without
firing; once all are there, or after `regroupTime` (20 s), it regroups
(`regroups`) and fights on, counting its most members afresh. It drops an
order as it falls back; a squad without a route then holds the regroup
point till it has been quiet, and goes home.

**Calling for help.** A squad (not a reserve) that the threats outnumber, or
that falls back, calls its faction's nearest site within that site's
`helpRange` (`Squad::callForHelp`): the site goes on Alert and sends its
reserves to the squad's position (`Site::sendReserves`), at most once per
`callCooldown` (60 s). A squad standing inside one of its side's sites doesn't
call: that site's own alarm already sends the reserves.

Not built yet: crouching (the villager stand-in has no crouch animation, so
an NPC in cover or pinned down stands).

## 6. Routes and sites (built: steps 3-5)

**Routes** are data placed in the scene and authored in the editor or
generated (as `game_outpost.py` places the road sign):

- waypoints, each with an optional action (wait, look around, dismount,
  check a building);
- a mode (foot or vehicle);
- loop or back-and-forth;
- the squad that walks it.

Vehicle routes follow the roads (the driver keeps to a road between
waypoints near it). An interrupted patrol resumes at the nearest waypoint.

Built: routes (`Route`, step 3; vehicle routes, step 4) with a mode, loop or
back and forth, and a pause at each waypoint; drivers keep to roads between
them; a driver at the end of a road route turns round in three points
(section 4, "Turning round").

**Waypoint actions** (`Route::actions`) say what the patrol does at a
waypoint instead of looking round for the route's `pause`: entries
`"<waypoint>: <action>"`, `;` between, waypoints counted from 0:

| Action | What the patrol does |
|---|---|
| `wait <s>` | stays `<s>` seconds, looking round |
| `look <deg> [<s>]` | faces a compass heading (0 north = -Z, 90 east = +X) |
| `dismount [<s>]` | (vehicle routes) everyone gets out and looks round, then gets back in and drives on |

For example `"1: look 90 10; 3: dismount 20; 4: wait 30"`. An off-screen
token waits the action's time too. Malformed entries are skipped with a
warning.

**Sites** (`Site`, step 5) are outposts and camps: a GameObject with a
`Faction`, a `radius`, and its garrison, the squads named in `squads`.

- **Alarm.** Calm, Alert or Combat, assessed every 0.5 s from what the
  garrison perceives. A threat any member has perceived in the last 3 s puts
  it in Combat: the threat is shared with every member of the garrison (as by
  radio), the site's reserve squads are sent to it, and friendly sites within
  `helpRange` (400 m) send theirs. Something odd (a disturbance under 10 s
  old, or a hostile half-noticed) makes it Alert. Combat drops to Alert after
  10 s quiet, Alert to Calm after `calmTime` (45 s).
- **Reserves.** A squad with `reserve` set doesn't patrol; it stands at the
  site until sent. An order (`Squad::order`: Assault or Reinforce, with a
  point) is carried by the leader's `Order` goal (score 0.55, above Watch and
  Investigate, below Engage): the squad runs there, makes a noise there so
  every member investigates, and the order is done. A fight on the way takes
  over, as usual.
- **Going home.** A squad without a route that has carried out an order (a
  reserve) holds the order's point as its post (`post()`): it stands there.
  Once none of its members has perceived a threat for `holdTime` (30 s), its
  post goes back to `home()` (where it was first seen) and it walks home
  (`returns` counts these). This happens asleep too: the token walks home.
- **Sizing up.** A patrolling squad (one with a route and no order) that
  perceives a member of a hostile site within the site's `noticeRange`
  (100 m) compares strengths once per site: its strength (live members)
  against `courage` (1.0) times the site's (live garrison). Stronger or equal,
  it takes an Assault order on the site; weaker, it goes around (keeps its
  route) and reports the site to its own faction's nearest site, which goes
  Alert. (`assaults` and `bypasses` count both.)

A patrol also calls reinforcements to its own position when outnumbered
(section 5, "Calling for help").

- **Changing hands.** With none of its garrison alive on its ground (within
  1.5 × `radius`: dead, run off, or sent away as reserves), a site goes to an armed squad hostile to it (or any armed squad, if it has no
  faction) that holds its ground within `radius` for `captureTime` (5 s),
  awake or as a token: its `faction` becomes the squad's, its `squads` that
  squad, and it goes Alert (`captures`, `takenBy()`). A squad sent to
  assault it that finds nobody defending it stays to hold it until it
  changes hands (`OrderGoal::holdForCapture`, 30 s at most) rather than
  calling the order done; a fight on the way (one running off, say) still
  comes first. The squad drops its
  route and order and stands at the site from then on (`Squad::takePost`).
  Unarmed squads (villagers) never take one. Its old side's patrols size it
  up like any hostile site, so they may come back for it.

## 7. Off-screen simulation (built: step 6 and after)

- Squads near a player run in full: bodies, senses, brains.
- Far squads are tokens moving along their routes, and their meetings are
  settled by comparing strength.
- When a player comes near, a token becomes a full squad again.

The `Director` (`sandbox/src/ai/Director.hpp`, one per game) decides, twice a
second:

- **Sleep.** A squad further than `sleepRange` (300 m) from every player, with
  no member that has perceived a threat in the last `quietTime` (20 s), and
  either all on foot or all in the vehicle its leader drives, goes to sleep
  (`Squad::sleep`). Its members are hidden (`setActive(false)`): no updates,
  senses, navmesh agent or physics body, and nobody can see or hear them. The
  squad keeps counting them (`members()`, `strength()`), so sites still know
  their garrison.
- **The token.** A sleeping squad moves as a point along its route (from the
  nearest waypoint on, pausing at each, looping or back and forth as the route
  says), to its order's point (then the order is done), or back to its post,
  at `walkSpeed` (1.4 m/s), or at `driveSpeed` (8 m/s) if its leader was
  driving; then its vehicle is hidden and moved along with it, braked and
  still. It goes the way an awake squad would: riding, the way a driver plans
  (`planRoadPath`: onto the nearest road, along it, off it; `tokenRoad()`
  names the road); on foot, a navmesh path; straight only where there is
  neither. It still sizes up hostile sites, so a raid can decide to attack
  while nobody is watching.
- **Taking a vehicle.** A sleeping squad on foot whose leader can drive, with
  a trip longer than the leader's `driveDistance` (or a route for vehicles),
  looks for its own vehicle within 100 m or a free one nobody has claimed
  within 35 m (a vehicle is claimed by the object a squad's `vehicle` name
  finds, so another one with the same name is still free). Its token walks
  there and the squad gets in, all of them or none: the leader at the wheel,
  the vehicle hidden (`boardings` counts these). Then it rides as above. An
  unloaded squad doesn't take one.
- **Unloading.** A sleeping squad further than `unloadRange` from every player
  is unloaded (`Squad::unload`): each member is written down (id, name,
  archetype, route, health, seat) and destroyed, and its seat freed; the
  squad stays, a token with a count and a strength (`unloaded()`). Within
  `loadRange` they are made again (`Squad::load`), with the same ids, asleep,
  in their seats. Both ranges come from the world's streaming
  (`WorldStreamer`: loaded within its `loadDistance` but at least `wakeRange`
  + 20 m; unloaded beyond `loadDistance` times its `unloadFactor`, but at least
  `sleepRange` + 20 m); with no streamer nobody is unloaded. A scene can set
  them on its `AI director`. Unloaded squads that lose a meeting lose records;
  persistent members are kept out of a save's removed list while unloaded.
- **Meetings.** Hostile squads within `meetRange` (40 m) of each other, one of
  them asleep: if both are, it's settled by strength (`Director::settle`,
  Lanchester's square law: the stronger, A against B, wins with
  sqrt(A² - B²) left). The losers wake dead round the token, killed by the
  winners' leader; the winners lose their last members first, the rest of the
  loss coming off one member's health. If one is awake, the sleeper wakes and
  they fight in full; neither may sleep again for `quietTime`.
- **Wake.** A sleeping squad within `wakeRange` (220 m, below `sleepRange` so it
  doesn't flicker) of a player wakes round its token (`Squad::wake`), if there
  is navmesh under the token (`canWake()`; a scene with no navmesh at all wakes
  anywhere); otherwise it carries on as a token till there is. On foot
  the leader there and the others in the wedge behind; riding, its vehicle
  there, facing the way it was going, with them in their seats. They start with
  a fresh brain and an empty memory, and stay awake at least `quietTime`. The
  leader's patrol carries on to the waypoint the token was going to
  (`PatrolGoal::resumeAt`), and a squad going to sleep starts its token from
  the waypoint its leader was patrolling to, so neither turns back to the
  nearest one.
- NPCs of no squad sleep and wake where they stand.

A scene can place its own `AI director` object to set the ranges (a small
map, say); otherwise the game spawns one with the defaults. The navmesh should
reach past `sleepRange` round the player, so awake NPCs always have one: the
militia outpost streams its navmesh tiles 320 m round the camera
(`NavMeshSurface::streamRadius`). The trace records the tokens (an unloaded
one too) and the replay draws them (below).

## Build order

Each step is playable:

1. **Factions, perception, memory, debug overlay.** Built (below).
2. **Health, a rifle, FootMover, and a brain with Patrol, Watch,
   Investigate, Search and Engage; one militiaman patrolling the outpost.**
   Built (below).
3. **Squads with shared memory, attack tokens and a spread search; patrol
   routes on foot; the outpost's perimeter section.** Built (below).
4. **Vehicle driving, getting in and out, the Traveller choosing between
   foot and vehicle; saving reputations; the outpost's jeep patrol.** Built
   (below).
5. **Sites with an alarm, reserves and reinforcements; patrols that size up
   hostile sites; the outpost's site and gate guard.** Built (below).
6. **Off-screen simulation: the Director, sleeping squads as tokens, fights
   settled by strength, waking near a player.** Built (above).

## What is built

| File | What |
|---|---|
| `sandbox/src/ai/Faction.hpp/.cpp` | `FactionTable` (loads `ai/factions.json`, reloads when it changes; stance, hostility, `adjust`) and the `Faction` component |
| `sandbox/src/ai/Perception.hpp/.cpp` | `Perceivable`, `Perception` (sight, hearing, attacks, memory, `bestThreat`), `Stimulus`, the "AI perception" debug channel |
| `sandbox/src/ai/Combat.hpp/.cpp` | `Health`, `Weapon` (a hitscan rifle: rate, magazine, reloading, a muzzle flash, every shot heard), `applyDamage` (NPC health or the player; a grudge, and the victim's faction likes the attacker's 15 less per hit), `suppressAlong` (rounds pin down the NPCs they pass) |
| `sandbox/src/ai/Mover.hpp/.cpp` | `Mover` (moveTo, stop, state) and `FootMover` (the NavAgent, walking or running; a move fails after 3 s without progress) |
| `sandbox/src/ai/Brain.hpp/.cpp`, `Goals.hpp/.cpp` | the brain and its goals |
| `sandbox/src/ai/Npc.hpp/.cpp` | `Npc`: the body (the villager model as a stand-in, recoloured, with a stand-in rifle in its right hand and the arm aimed by IK), its parts, the archetype, routes, dying (it lies down; others forget it), the "AI brains" debug channel |
| `sandbox/src/ai/Squad.hpp/.cpp` | `Squad`: members, the leader, wedge slots, the radio, attack tokens, search sectors, orders, reserves, sizing up hostile sites |
| `sandbox/src/ai/Driving.hpp/.cpp` | `DriverMover` (drives a vehicle to a point) and `Traveller` (the NPC's Mover: walk, or take a vehicle) |
| `sandbox/src/ai/Site.hpp/.cpp` | `Site`: an outpost or camp, its garrison, the alarm, sending reserves, reports; the "AI sites" debug channel |
| `sandbox/src/ai/Director.hpp/.cpp` | `Director`: which squads sleep off-screen, moving their tokens, settling their fights, waking them |
| `sandbox/src/ai/Trace.hpp/.cpp` | `AiTrace`: records the NPCs for `tools/ai_replay.py` (`SAVANNA_AI_TRACE`) |
| `sandbox/src/ai/Route.hpp` | `Route`: next to a Spline, makes it a patrol route (foot or vehicle, loop or back and forth, the pause at each waypoint, waypoint actions) |
| `sandbox/src/ai/Roads.hpp/.cpp` | `RoadNetwork`: the TerrainSpline roads, joined where they meet; the shortest trip over them |
| `sandbox/assets/ai/archetypes.json` | `militia_rifleman`, `gang_raider` |
| `sandbox/assets/ai/factions.json` | the factions: `player`, `ridge_volunteers` (the outpost's militia), `salt_road_gang` (raiders, hostile to everyone), `villagers` (non-combatants) |

The player is a `player` combatant and the villagers are `villagers`
non-combatants, both `Perceivable`. The player's footsteps are heard 6 m away
(15 m sprinting) and their shots (V) 120 m away; a shot that hits an NPC
does 25 damage.

**In the outpost.** `game_outpost.py` adds a navmesh over the site
(`Navigation`, 160 m square), a `Perimeter patrol` route inside the fence
and the `Perimeter section` squad walking it: `Rifleman Dube`
(`militia_rifleman`) leads and `Rifleman Khumalo` follows. The `Road patrol
section` (Corporal Mokoena at the wheel, Rifleman Sithole beside him) takes the
parked `Jeep` out of the gate and drives the `Road patrol` route (a vehicle
route) up and down the road, 110 m end to end, stopping 6 s at each end. The
`Gate guard` (Riflemen Ndlovu and Zulu) is a reserve squad standing at the
gate. All three squads are the garrison of the `Ridge outpost` site, so a
fight anywhere in the outpost puts it in Combat, tells everyone, and sends
the gate guard. Militia are wary of the
player: they watch you, and fight back if you shoot one of them.
`SAVANNA_AI_LOG=1` logs every NPC's goal changes and waypoints (`[ai]`
lines); F1 > Debug draw > "AI brains", "AI perception" and "AI sites" show
them in the world.

**Watching it.** `SAVANNA_AI_TRACE=<file>` records what the NPCs do
(`AiTrace`, `sandbox/src/ai/Trace.hpp`) and `tools/ai_replay.py` turns that into
a top-down video:

```
cd build/bin
SAVANNA_AI_TRACE=/tmp/npcs.jsonl \
  SAVANNA_AI_TRACE_SECONDS=90 VE_NULL_GPU=1 VE_FIXED_DT=0.0333333 xvfb-run -a ./veplayer ../../sandbox --scene scenes/militia_outpost.json
python3 ../../tools/ai_replay.py /tmp/npcs.jsonl npcs.mp4 --title "Ridge outpost" --speed 2
```

The map is the navmesh seen from above (a 160 m square round the first Site;
`SAVANNA_AI_TRACE_AREA=x0,z0,x1,z1` for another), with the roads and the
patrol routes. NPCs are dots in their faction's colour, vehicles boxes, sites
circles in their alarm's colour, and shots tracers. Squads asleep off-screen
are hollow diamonds (a box when riding) with their size, and the player is a
yellow diamond inside the Director's wake and sleep rings. A side panel shows
every NPC's goal and health (or "off-screen"), the squads off-screen, and the
log lines as they come (`Npc::log` and the Director's). It runs
headless with no GPU (90 s of the outpost records in a few minutes, and the
video renders in about a minute and a half), so it is also a quick way to see
what a behaviour change does.
`--frame <s>` writes one PNG.

**Saved games.** The reputation changes (`FactionTable::adjust`) are saved
with the game (F5) in the save's `game` section and restored on loading (F9)
(`FactionTable::saveAdjustments` / `loadAdjustments`, Hud.cpp).
