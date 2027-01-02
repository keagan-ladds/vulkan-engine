# AI agents in the editor (MCP)

The editor can be worked by an AI agent as well as by a person. Everything the editor does is offered as
an [MCP](https://modelcontextprotocol.io) server: an agent opens the project, reads and changes the scene,
its assets and the described land, builds the game's code, plays, sends input, and looks at the result in
pictures and videos. The window stays as it is: an agent's changes go through the same undoable operations
as yours, and you see them happen.

Why it is built this way: [decisions.md](decisions.md), D59.

## 1. Setting it up

`vemcp` is built with the editor and lies next to it. The agent's program starts it; it finds the project's
open editor, or starts one.

**Claude Code**, for everybody who works on the game: a file `.mcp.json` in the folder you start it in.

```json
{
  "mcpServers": {
    "veditor": {
      "command": "C:/path/to/vulkan-engine/build-vs/veditor/vemcp.exe",
      "args": ["C:/path/to/my-game"]
    }
  }
}
```

Or from the command line, for yourself:

```bash
claude mcp add veditor -- C:/path/to/build-vs/veditor/vemcp.exe C:/path/to/my-game
```

Without a folder `vemcp` takes the one Claude Code was started in (`CLAUDE_PROJECT_DIR`), else the current one.
Any other MCP client works the same way: a server on standard input and output, with that command.

**Let agents into the editor you have open.** It is off until you turn it on, once per computer account:

```bash
build-vs/veditor/veditor.exe --mcp on      # off again: --mcp off; how it is: --mcp
```

An open editor follows within a second. An editor that the agent starts itself (`editor_start`) lets that
agent in without this: whoever can start programs as you needs no permission from the editor.

Then ask for something: *"Open my game, put three torches around the well, and show me how it looks at night."*

**Without a window:** `editor_start` with `headless: true`. It draws, plays and records as usual, but nothing
comes up on the screen, and it ends 30 seconds after the last agent has gone (the unsaved scene and data files are kept for
the next start, as after a crash; the World Builder's land is not: save it).

## 2. What it allows

**An agent in the editor can run code on your computer as you.** It can write components into a scene, and the
game's code is built and loaded by the editor. Turn it on for agents you would let use a terminal.

| | |
|---|---|
| Who can connect | Only programs of your own user account, on this computer: a local pipe (a socket file on Linux), no network port. Web pages can't reach it |
| How they prove it | A random token, new with every start of the editor, in the project's `.ve/mcp.json`. Without it the connection is closed |
| Files | Tools read and write only inside the project's folder; links that lead out of it are refused. (A scene's fields can name a folder elsewhere, as by hand, and the game's code, once it runs, can do what any program can) |
| Your mouse and keyboard | Not touched. Input for the game goes to the game only |
| Packaged games | Nothing of this is in them, nor in `veplayer` or `ve.dll` (checked by `package` in `tools/test_editor.py`) |
| Two at once | You and several agents can work at the same time. What needs the view or the game's time (pictures, videos, input) takes turns, and while an agent films from a place of its own your view shows it. There is one undo history: an agent's `undo` can take back your change, and yours an agent's |

## 3. The tools

A few general tools, not one for each thing the editor can do: an agent looks up what there is
(`command_list`, `types`, `panel_read`) and uses it. `vemcp --tools` prints them with all their arguments.

| | |
|---|---|
| The editor | `editor_status`, `editor_start`, `command_list`, `command_run`, `dialog`, `panel_read`, `panel_act`, `wait`, `problems` |
| The scene | `types`, `scene_read`, `object_read`, `scene_edit`, `undo`, `scene_file`, `select`, `scene_query`, `terrain_edit` |
| Assets and land | `asset_list`, `asset_read`, `asset_write`, `world_read`, `world_edit` |
| Playing and looking | `play`, `input`, `camera`, `screenshot`, `video` |

- **Values are as files store them**, where people see them in handier units: `types` says how (`stored`: a hill size is `1 / size`),
  what the number is in (`unit`), what 0 means (`zeroMeans`) and that a field does nothing at the moment (`noEffectNow`).
- **`scene_edit`** takes a list of operations and does all of them or none; together they are one undo step.
- **`command_run`** runs any menu command. If it opens a dialog, a file dialog or a menu, the call comes back at
  once with what it shows, and `dialog` answers it. Nothing ever waits for a click nobody makes.
- **`panel_read`** and **`panel_act`** work any panel by its controls: project settings, import settings, the river
  profile, whatever has no tool of its own.
- **`wait`** until the scene is loaded, the code built, the game packaged, the land baked, or nothing is busy.
- **`screenshot`** gives a picture of the scene from any place, without moving your view, or of the running game. It
  waits until nothing loads or compiles.
- **`video`** records the scene or the game, with a camera path and input if wanted. The file is an `.avi` with Motion
  JPEG in `.ve/captures`; a few of its frames come back as pictures, since most agents can't watch a video.
  Every frame is the same step of game time, so a slow computer gets the same video.

`python3 tools/mcp_client.py <vemcp> <project> <tool> '<arguments as JSON>'` calls one tool by hand.

### What agents reach, and what they don't

Reached: all menu and toolbar commands, all panels and their controls, every object class, component and field
(the game's own too), prefabs, multi-selection, undo; splines, rivers and terrain brushes; data files and import
settings; the World Builder; project settings; code with its errors and faults; Play, Play standalone, packaging.

Not reached, or only in part:

- **The start window** (choosing or making a project): `vemcp` belongs to one project. `veditor --new <folder>` makes one.
- **Dragging handles in the view**: `scene_edit` moves things and spline points by numbers instead.
- **The inside of a game played standalone**: it is a process of its own. `problems` has its output and how it ended.
- **Pictures while the window is minimized**: nothing is drawn then; the tool says so.
- **Asset changes have no undo**, as in the editor. `asset_read` first; `revert` goes back to the file as long as it isn't saved.
- **Sound** isn't in videos.

## 4. New features

Most come by themselves:

| You add | It is there because |
|---|---|
| A command (`Shell::addCommand`), submenus filled as they open too | `command_list` reads the same list as the menus |
| A panel (`Shell::addPanel`) | `panel_read` finds its widgets |
| A component, object class or field (`VE_REGISTER_TYPE`) | `types`, `object_read` and `scene_edit` read the type registry |
| A dialog | `dialog` reads its widgets and buttons |

By hand:

- **A new kind of widget**: teach it to `kindOf()`, `describe()` and `setValue()` in `veditor/qt/AgentPanels.cpp`.
- **A widget that paints itself** (a graph, a map): give it an `objectName`. Agents work it with mouse positions in its picture.
- **Something that isn't a command, panel or type** (a way of dragging in the view, say): a tool of its own or an
  operation of `scene_edit`. Describe it in `veditor/src/AgentTools.cpp`, write its handler in one of
  `veditor/qt/Agent*.cpp`, and add it to the list above.

**The check:** `python3 tools/test_editor.py agents` fails when something isn't reachable. In a real editor it compares
the menus with `command_list`, reads every panel and tab, looks for widgets it can't work, makes an object of every
type, sets each field to what it was, and takes it back with undo. `mcp` there does a whole job through `vemcp`, and
`mcp_allowed` tries to get in without permission.

## 5. How it works

```
agent's program  <- MCP, stdin/stdout ->  vemcp  <- local pipe, a JSON object a line ->  veditor (AgentServer)
```

- **`vemcp`** (`veditor/mcp/`) speaks MCP: revision 2026-07-28, and the older ones that begin with `initialize`
  (2024-11-05 to 2025-11-25). It knows the tools' descriptions, so it answers before an editor is open and stays when
  one closes. Everything else it passes on.
- **`AgentServer`** (`veditor/qt/AgentServer.hpp`) runs in the editor, on its one thread. A call's handler runs between frames.
  What takes longer returns a step that is asked after every frame until it has an answer: the editor goes on meanwhile.
- **Dialogs** run an event loop inside the handler that opened them. A timer notices, answers the call with what the
  dialog shows, and lets the next call in.
- **Pictures** come from the renderer: photo mode with a camera of the agent's own while editing (16 samples), or the
  finished frame (`Renderer::readFrame`) while playing.
