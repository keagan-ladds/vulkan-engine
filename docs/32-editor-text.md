# Words and layout in the editor

How panels, fields, menus and messages are written, so that the whole editor
reads as one product. It holds for the engine's own types and for a game's:
both are shown by the same inspector.

## Names

- **Sentence case**: "Cast shadows", "Field of view", "Add component". Only names
  of things keep their capitals (Vulkan, Ogg Vorbis).
- **Say what it is to someone placing it**, not how it is stored: "Field of view",
  not "Fov degrees"; "Draw distance", not "Far plane". One to three words.
- **The same thing has the same name everywhere**: *Draw distance* (how far it is
  drawn), *Shadow distance*, *Cast shadows*, *Brightness* (of a light),
  *Strength* (0 to 1 of an effect), *Random seed*, *Fade distance*, *Color* for
  a plain colour and *Tint* for one that multiplies.
- American spelling in what users read ("Color", "Gray"), as in the code's names.
- No unit in a name: `.unit("m")` shows it in the field. Short forms only: m, s, °,
  m/s, °/s, /s, /m, kg, ×.
- **Numbers people can picture.** An angle stored in radians is shown in degrees
  (`.radians()`), a slope as an angle (`.asSlope()`), and a frequency as the size of
  what it makes, in meters (`.asSize()`). What is stored stays the same.
- **A 0 that means something is shown as that word**: `.zero("Off")`,
  `.zero("Automatic")`.
- **A field without effect is greyed out**, not explained: `.usableIf<T>(...)`.
- A field's name in code is its name in scene files: never change it for looks.
  `.label("...")` is what people see; leave it out if the name in words is right
  ("castShadows" is shown as "Cast shadows").
- On/off values read as a statement that is true when ticked: "Cast shadows",
  "Loop", "Start automatically". Never a negative ("Disable...").

## Tooltips

- **Every field and every button without an obvious result has one.**
- One sentence, two at most, starting with a capital and ending with a full stop.
  About 120 characters; never more than 200.
- It adds to the name: what changes when the value goes up, what 0 means, when to
  use it. "Brightness of the light." under "Brightness" says nothing;
  "Brightness of the light. A new lamp has 10, a car's headlight 60." does.
- Special values are spelled out: "0 turns it off.", "Empty uses the model's own."
- Plain words. No class names, shader channels or file formats unless the user
  has to supply them ("Green is roughness, blue is metallic.").

## Groups

- Up to five fields need no group. More are put in groups of two to seven with
  `.header("...")` on the first field of each; what is used most comes first.
- Usual names, in this order where they apply: what the thing itself is about
  (no heading), **Shape**, **Appearance**, **Movement**, **Shadows**,
  **Distance** (draw distances, fading, levels of detail), **Advanced**.
- **Advanced** comes last and is closed at first: `.header("Advanced", true)`.
  Put there what has a good default and is changed once in a project: biases,
  seeds, debugging, limits.
- Fields are shown in the order they are registered; moving a line changes
  nothing in scene files.

## Types

- `.title("...")` if the name in words isn't clear, `.about("...")` always: one
  sentence on what it is for, shown in the menus and over its heading.

## Commands, buttons and messages

- A command starts with a verb: "Save scene", "Package game". "..." at its end
  means it asks for more before it does anything.
- A question's buttons say what they do ("Delete", "Keep"), not "Yes" and "No".
- An error says what happened, then what to do about it. No blame, no codes alone.
- An empty panel says what it is for and how to fill it, in one or two lines.
