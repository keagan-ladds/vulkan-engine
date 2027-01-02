# Audio: music moods and ambience

The engine supplies the machinery: buses, zones, music moods, ambient layers and
parameters. The game decides what is happening, such as a fight starting or the
player reaching the camp, and supplies the sounds.

## Buses
Every sound plays through a named bus (`SFX`, `Ambient`, `Weather`, `Music`,
`UI`, or any new name). Each bus has a volume and a low-pass filter.
`AudioZone`s change the buses they list while the listener is inside. Savanna's
huts muffle `Weather` and `Ambient`, but not `Music`.

## Music (`ve/audio/Music.hpp`)
A **mood** is a playlist: tracks, shuffle, a random silent gap between tracks,
a volume and a crossfade time. One mood plays at a time:
- **The base mood:** `setMood("Explore")`, or `MusicPlayer::mood`.
- **Pushed moods override the base:** `pushMood("Combat", 10)` /
  `popMood("Combat")`.
  - The highest priority wins; on ties, the latest push wins.
  - Pushes are counted, so two zones plus a fight don't fight each other.
  - Popping crossfades back to the mood underneath. If that mood's track
    stopped less than about 20 s ago, it resumes where it left off.
- **Stingers:** `stinger("audio/victory.ogg")` plays over the music, which
  ducks under it.

```cpp
// Game code: a fight.
void onCombatStarted() { ve::Engine::get().audio().music().pushMood("Combat", 10, 1.0f); }
void onCombatEnded()   { ve::Engine::get().audio().music().popMood("Combat", 4.0f); }
```

A mood is an asset: a `.mood` file (Assets > New > Audio > Music mood) with its `tracks`,
`volume`, `shuffle`, `gap` and `fadeIn`. Scenes share it. In a scene:
- **`MusicPlayer` component** (Create > Audio > Music player; one per scene): `moods` lists the
  files the scene plays (a mood is called by its file's name), `mood` the one it starts with. When its scene is closed the track
  fades out and nothing is the base mood any more; if the next scene's player has a mood of the
  same name with that track, it plays on. Game code finds it and changes the mood:

```cpp
if (auto* music = ve::MusicPlayer::find(scene())) {
    music->setMood("Night");            // the base mood
    music->pushMood("Combat", 10, 1.0f); // over it, until popMood("Combat")
}
```

- **`MusicZone` component:** pushes `mood` while the listener is within
  `radius`. With `height > 0` the zone is a vertical cylinder. `exitMargin`
  stops it flapping at the edge.

`audio().music()` (`MusicSystem`) is what plays; code without a scene's player adds moods
to it with `addMood`.

Tracks are streamed from disk. The debug panel (F1, Audio) shows the current
mood and pushes, and has buttons to switch mood or skip a track.

## Ambience (`ve/audio/Ambience.hpp`)
A layer (`AmbientLayer`) is a looping bed and/or random one-shots around the listener. It is an
asset, a `.ambience` file (Assets > New > Audio > Ambient layer). The scene's **`AmbiencePlayer`**
component lists the `layers` it plays and has one `volume` for all; game code switches single ones:
`ve::AmbiencePlayer::find(scene())->setLayerOn("Crickets", false)`.

Its level is `time × biome × parameters`, smoothed over `fadeTime`:

| Field | Meaning |
|---|---|
| `fromHour`, `toHour`, `hourFade` | Plays between these hours (wrapping past midnight), fading over `hourFade` hours. Uses the `timeOfDay` parameter. |
| `biomes`, `biomeRadius` | The Terrain's biome weights around the listener, with the same syntax as vegetation: `"Savannah:1, Swamp:-1"`. |
| `parameters` | `"rain:-1, wind:-0.5"` gives `1 + Σ weight × value`. `"*:0, danger:1"` plays only when `danger` is set. |
| `loop` | A 2D streamed loop at `volume × level`. |
| `oneShots`, `interval`, `distance` | Random clips placed `distance` m from the listener (3D). Lower levels make them rarer, not just quieter. |

Layers play on the `Ambient` bus by default, so zones muffle them indoors.

## Parameters
`audio().setParameter(name, value)` / `parameter(name)`: named floats.
- **Effects module:** `DayNightCycle` sets `timeOfDay` (hours) and `night`
  (0..1). `Weather` sets `rain`, `storm` and `wind` (0..1).
- **Game code:** sets its own, e.g. `danger`.

You can view and edit them in the debug panel.

## In the editor
Edit mode plays ambient layers and sources, heard from the editor's camera. Music waits
for the game: the engine calls `audio().music().setHeld(true)`, and moods can be set and
pushed but open no track. Play and Stop call `audio().restart(scene)`: one-shots, tracks and
pushed moods end, then the sources, layers and the player's `mood` start as in a
scene just opened. While the game runs standalone (its own window), `audio().setPaused(true)` holds
every bus but `AudioSystem::kToolBus` ("Tools", for previews).

A `ve::ClipPlayer` plays one sound that can be paused, moved through (`seek`, `position`, `length`, in
seconds) and stopped: the Assets panel's player, or a tape recorder in a game. It reads the whole file.

## Savanna
- **Music:**
  - Moods `Explore` (base), `Camp` (a `MusicZone` 20 m around the campfire)
    and `Combat`.
  - Press M to start or stop a stand-in fight.
  - `Combat` reuses `ambient_01.wav` until there's a real fight track.
- **Ambience:**
  - Crickets at night.
  - Frogs in the swamp from dusk to morning.
  - Daytime insects.
  - Birds at dawn and during the day (quiet in the rain).
  - Distant hyenas at night.
- **Placeholder sounds:** these are synthesized by
  `tools/generate_ambience.py` into `assets/audio/ambience/`. Replace the files,
  or point the layers at other files in the editor.
- **Tests:** `audio.clip_player`, `audio.music` (moods pushed and popped), `audio.scene_music`, `audio.scene_ambience` and
  `audio.zones` in the testbed.

## Scenes from before 2027
Moods and ambient layers were components (`MusicMood`, `AmbientLayer`) on objects of a scene. Make
files of them once; the scenes sound the same afterwards:

```
python tools/convert_audio.py <project>/assets --check    # says what it would do
python tools/convert_audio.py <project>/assets
```
