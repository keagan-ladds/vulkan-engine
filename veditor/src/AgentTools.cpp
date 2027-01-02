#include "AgentTools.hpp"

namespace veditor {

using Json = nlohmann::json;

namespace {

// What a tool does to the project: MCP's hints for the program that asks the user.
enum class Does { Reads, Changes, Destroys };

Json tool(const char* name, const char* title, Does does, const char* description, const char* properties, std::initializer_list<const char*> required = {})
{
    Json schema{{"type", "object"}, {"properties", Json::parse(properties)}, {"additionalProperties", false}};
    if (required.size()) schema["required"] = Json(std::vector<std::string>(required.begin(), required.end()));
    return {{"name", name}, {"title", title}, {"description", description}, {"inputSchema", std::move(schema)},
            {"annotations", {{"title", title}, {"readOnlyHint", does == Does::Reads}, {"destructiveHint", does == Does::Destroys}, {"openWorldHint", false}}}};
}

Json makeTools()
{
    Json all = Json::array();
    const auto add = [&](Json t) { all.push_back(std::move(t)); };

    // --- The editor -------------------------------------------------------------------------
    add(tool("editor_status", "Editor status", Does::Reads,
             "What the editor is doing: the project, the open scene and whether it has unsaved changes, edit or play mode, loading, the selection, the code's build, the view's camera, a dialog that waits for an answer. Works without an open editor, and then says how to get one.",
             R"j({})j"));
    add(tool("editor_start", "Start the editor", Does::Changes,
             "Opens the project in the editor if it isn't open already, and waits until its scene is loaded. headless runs it without a window; it ends by itself half a minute after the last agent has gone.",
             R"j({"headless": {"type": "boolean", "description": "No window (default false: the user sees the editor)"}})j"));
    add(tool("command_list", "List commands", Does::Reads,
             "Everything in the editor's menus and toolbar: id, menu, text, shortcut, whether it can be used now, whether it is on. Includes the panels (window.<panel>) and submenus filled as they open.",
             R"j({"search": {"type": "string", "description": "Only commands with all of these words in their id, menu, text or tip"}})j"));
    add(tool("command_run", "Run a command", Does::Destroys,
             "Runs a command as if it was chosen from the menu. If it opens a dialog, this returns at once with what the dialog shows: answer it with the dialog tool.",
             R"j({"id": {"type": "string", "description": "From command_list, e.g. \"create.Point light\""}})j", {"id"}));
    add(tool("dialog", "Answer a dialog", Does::Destroys,
             "Reads or answers the dialog, question or menu that is open. Without arguments it only reads: the text, the fields with their values, the buttons. Fields are set first, then the button is pressed. In a file dialog set the field \"file\" to a path in the project. In a list set \"choose\" to an item's text.",
             R"j({"set": {"type": "object", "description": "Values by control id"},
                 "choose": {"type": "string", "description": "An item of its list or menu"},
                 "press": {"type": "string", "description": "A button's text, e.g. \"Save\", \"Cancel\""}})j"));
    add(tool("panel_read", "Read a panel", Does::Reads,
             "The controls of a panel with their ids, kinds, values, ranges and choices, and its texts. Brings the panel to the front in the editor. For what has no tool of its own: project settings, import settings, streaming, river profile, tools of the selected object. Without a panel: the list of panels.",
             R"j({"panel": {"type": "string", "description": "A panel's id"},
                 "search": {"type": "string", "description": "Only controls and texts with this in them"},
                 "tab": {"type": "string", "description": "Bring this tab inside the panel to the front first"},
                 "picture": {"type": "boolean", "description": "Also a picture of the panel"},
                 "limit": {"type": "integer", "minimum": 1, "maximum": 2000, "description": "At most this many items of each list or tree (default 100)"}})j"));
    add(tool("panel_act", "Use a panel", Does::Destroys,
             "Works one control of a panel, as the mouse and keyboard would, and returns its new state. A value goes to a field, box or list; press is for buttons; select, open (double-click), check and expand are for rows of lists and trees; menu opens the right-click menu or a button's menu. For a picture that is drawn on (the world map, a river's profile), mouse gives the points of a drag in pixels of the panel_read picture.",
             R"j({"panel": {"type": "string"},
                 "control": {"type": "string", "description": "Its id from panel_read"},
                 "action": {"type": "string", "enum": ["set", "press", "select", "open", "check", "uncheck", "expand", "collapse", "menu", "mouse", "key"], "description": "Default: set with a value, else press"},
                 "value": {"description": "For set; for key a key's name (\"Enter\", \"Delete\")"},
                 "item": {"type": "string", "description": "The row: its text, or a path of texts \"House/Door\" in a tree"},
                 "points": {"type": "array", "description": "mouse: one point for a click, more for a drag", "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}},
                 "button": {"type": "string", "enum": ["left", "middle", "right"]},
                 "double": {"type": "boolean", "description": "mouse: a double click"}})j", {"panel", "control"}));
    add(tool("wait", "Wait", Does::Reads,
             "Waits until something is so, or the time is up, and says which. idle: nothing loads, compiles, builds or bakes, for a clean picture or before Play. code: the project's code is built and loaded (or failed). frames and seconds just pass.",
             R"j({"until": {"type": "string", "enum": ["idle", "loaded", "code", "packaged", "world_baked", "maps_baked", "stopped"], "description": "stopped: the game is over"},
                 "frames": {"type": "integer", "minimum": 1, "maximum": 100000},
                 "seconds": {"type": "number", "minimum": 0, "maximum": 1800, "description": "Alone: how long. With until: at most this long (default 120)"}})j"));
    add(tool("problems", "Problems and logs", Does::Reads,
             "What is wrong now (compiler errors with file and line, shaders, faults of the running code, crashes), how the code's build is, and the newest lines the engine logged. build and game add the whole output of the last build, package or standalone game.",
             R"j({"after": {"type": "integer", "description": "Only log lines with a higher number than this"},
                 "lines": {"type": "integer", "minimum": 0, "maximum": 2000, "description": "At most this many log lines (default 40)"},
                 "level": {"type": "string", "enum": ["trace", "info", "warn", "error"], "description": "Only lines at least this serious"},
                 "build": {"type": "boolean"}, "game": {"type": "boolean"}, "package": {"type": "boolean"}})j"));

    // --- The scene --------------------------------------------------------------------------
    add(tool("types", "Describe types", Does::Reads,
             "Every object class and component there is, and every kind of part that files are made of (an effect's layers and modules), the project's own included, and their fields: kind, range, choices, help. Without names: a list by category. Look a type up before you set its fields.",
             R"j({"names": {"type": "array", "items": {"type": "string"}, "description": "Types to describe in full"},
                 "search": {"type": "string", "description": "In the names of types and their fields"},
                 "object": {"type": "string", "description": "An object, for choices that depend on it"}})j"));
    add(tool("scene_read", "Read the scene", Does::Reads,
             "The tree of the scene's objects: id, name, class, components, position. Objects can be given by id, by name if only one has it, or by a path \"House/Door\". Those made by the game's code are left out unless code is set.",
             R"j({"root": {"type": "string", "description": "Only this object and what is under it"},
                 "depth": {"type": "integer", "minimum": 0, "description": "How many levels below the top (default 1)"},
                 "search": {"type": "string", "description": "Words in the name; t:Light for a class or component. Lists matches from the whole tree"},
                 "near": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3, "description": "Only objects near this place, the nearest first"},
                 "radius": {"type": "number", "description": "With near (default 50 m)"},
                 "code": {"type": "boolean", "description": "Also objects made by the game's code"},
                 "offset": {"type": "integer", "minimum": 0}, "limit": {"type": "integer", "minimum": 1, "maximum": 2000, "description": "Default 200"}})j"));
    add(tool("object_read", "Read objects", Does::Reads,
             "Everything about objects: transform, bounds, and the values of all fields of their class and components. Also while playing.",
             R"j({"objects": {"type": "array", "items": {"type": "string"}, "minItems": 1, "maxItems": 100},
                 "fields": {"type": "array", "items": {"type": "string"}, "description": "Only these, e.g. \"PointLight.intensity\" or \"PointLight\""}})j", {"objects"}));
    add(tool("scene_edit", "Change the scene", Does::Destroys,
             "Changes the scene by a list of operations, all together one undo step: if one fails none is done. Each has an \"op\":\n"
             "create {type, name, parent, position, rotation, scale, active, fields, components: [{type, fields}], children: [the same]}\n"
             "place {asset, position, rotation, scale, name, parent}: a model, prefab, sound, or image (as a decal)\n"
             "preset {name, position}: Spline, River, Road... (listed by types)\n"
             "set {object, name, active, position, rotation, scale, fields: {\"PointLight.intensity\": 3}, enabled: {\"PointLight\": false}}\n"
             "add_component {object, type, fields} / remove_component {object, component}\n"
             "delete {objects} / duplicate {objects, offset} / group {objects, name} / parent {objects, parent (null: the top)}\n"
             "transform {objects, move, rotate, scale}: around their middle, as the handles do\n"
             "save_prefab {object, path} / revert_prefab, unpack_prefab, apply_prefab {object} (save and apply write files at once: undo doesn't bring those back)\n"
             "keep {object}: saves an object that the game's code made with the scene.\n"
             "\"as\": \"lamp\" names an operation's object; later ones say \"$lamp\". Metres, degrees (x, y, z), position and rotation from the parent; world: true gives them in the world. Without a position new objects go where the view looks. In a component's field name, \"Type#1.field\" is the second component of that type. Enums take a name or a number.",
             R"j({"operations": {"type": "array", "minItems": 1, "maxItems": 2000, "items": {"type": "object", "properties": {"op": {"type": "string", "enum": ["create", "place", "preset", "set", "add_component", "remove_component", "delete", "duplicate", "group", "parent", "transform", "save_prefab", "apply_prefab", "revert_prefab", "unpack_prefab", "keep"]}, "as": {"type": "string"}}, "required": ["op"]}},
                 "label": {"type": "string", "description": "What Edit > Undo calls it"}})j", {"operations"}));
    add(tool("undo", "Undo or redo", Does::Destroys, "Takes back the last changes of the scene, the user's included, or does them again.",
             R"j({"redo": {"type": "boolean"}, "steps": {"type": "integer", "minimum": 1, "maximum": 200}})j"));
    add(tool("scene_file", "Scene files", Does::Destroys,
             "Opens, saves or starts a scene without a dialog. With unsaved changes, open and new fail unless unsaved says what to do with them.",
             R"j({"action": {"type": "string", "enum": ["open", "save", "new"]},
                 "path": {"type": "string", "description": "\"scenes/main.json\"; for save: another file than the open one"},
                 "unsaved": {"type": "string", "enum": ["save", "discard"]},
                 "overwrite": {"type": "boolean", "description": "For save: also over another scene's file"}})j", {"action"}));
    add(tool("select", "Select", Does::Changes, "Selects objects in the editor (an empty list: nothing), the last one the active one, or an asset. Shows the user what you mean, and is what commands and the Tools panel work on.",
             R"j({"objects": {"type": "array", "items": {"type": "string"}}, "asset": {"type": "string"}, "frame": {"type": "boolean", "description": "Move the view until they are seen"}})j"));
    add(tool("scene_query", "Look things up in the world", Does::Reads,
             "The ground's height at places (x, z), what rays hit, and which object is at a pixel of the view.",
             R"j({"ground": {"type": "array", "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}, "maxItems": 10000},
                 "rays": {"type": "array", "maxItems": 1000, "items": {"type": "object", "properties": {"from": {"type": "array", "items": {"type": "number"}}, "direction": {"type": "array", "items": {"type": "number"}}, "distance": {"type": "number"}}, "required": ["from", "direction"]}},
                 "pixel": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2, "description": "Across and down as parts of the picture, 0 to 1"}})j"));
    add(tool("terrain_edit", "Shape the terrain", Does::Destroys,
             "Brush strokes on a terrain: raise, lower, smooth, flatten (to height) or paint (a biome) along a path, or plants placed at points and erased around them. The whole call is one undo step.",
             R"j({"terrain": {"type": "string", "description": "Default: the scene's"},
                 "strokes": {"type": "array", "minItems": 1, "maxItems": 1000, "items": {"type": "object", "properties": {
                    "mode": {"type": "string", "enum": ["raise", "lower", "smooth", "flatten", "paint", "place", "erase"]},
                    "path": {"type": "array", "minItems": 1, "items": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}, "description": "World x and z (m)"},
                    "radius": {"type": "number", "exclusiveMinimum": 0, "maximum": 2000, "description": "m (default 6)"},
                    "strength": {"type": "number", "minimum": 0, "maximum": 1, "description": "Default 0.5"},
                    "seconds": {"type": "number", "minimum": 0, "maximum": 60, "description": "How long each place is brushed (default 1)"},
                    "height": {"type": "number", "description": "flatten: the world height"},
                    "biome": {"type": "string", "description": "paint: its name"},
                    "plant": {"type": "string", "description": "place, erase: its name (erase without it: all)"}}, "required": ["mode", "path"]}}})j", {"strokes"}));

    // --- Assets -----------------------------------------------------------------------------
    add(tool("asset_list", "List assets", Does::Reads, "The files of the project's assets with type and size.",
             R"j({"folder": {"type": "string"}, "search": {"type": "string", "description": "Words in the path"},
                 "type": {"type": "string", "description": "Models, Textures, Prefabs, Materials, Biomes, Sub-biomes, Foliage, Grass, Sounds, Scenes, Data, Other"},
                 "offset": {"type": "integer", "minimum": 0}, "limit": {"type": "integer", "minimum": 1, "maximum": 5000, "description": "Default 200"}})j"));
    add(tool("asset_read", "Read an asset", Does::Reads,
             "A data file (.material, .biome, .foliage, .effect...) as it is now in the editor, with its fields described; for models, textures and sounds their import settings. picture adds a picture of a model, prefab or texture.",
             R"j({"path": {"type": "string", "description": "\"materials/bark.material\""}, "picture": {"type": "boolean"}, "describe": {"type": "boolean", "description": "Also the fields' kinds, ranges and help"}})j", {"path"}));
    add(tool("asset_write", "Change an asset", Does::Destroys,
             "Changes or makes a data file, or the import settings of a model, texture or sound. values are merged into what is there (null takes one out), patch is a list of JSON Patch operations. The scene shows it at once; a data file is written unless save is false. This has no undo: read it first.",
             R"j({"path": {"type": "string"}, "values": {"type": "object"}, "patch": {"type": "array", "items": {"type": "object"}},
                 "create": {"type": "boolean", "description": "Make the file (at once, whatever save says), with the usual values for the rest"},
                 "save": {"type": "boolean", "description": "Default true"}, "revert": {"type": "boolean", "description": "Back to the file, or for import settings to the defaults"}})j", {"path"}));

    // --- The World Builder ------------------------------------------------------------------
    add(tool("world_read", "Read the described land", Does::Reads,
             "The World Builder's open world: the land as JSON (features with shapes, biome regions), its layers, whether it is baked, what is wrong with it. picture adds its map. docs/28-world-builder.md describes the format.",
             R"j({"picture": {"type": "boolean"}})j"));
    add(tool("world_edit", "Change the described land", Does::Destroys,
             "Changes, saves, bakes the World Builder's world. land and layers replace what is there; land_patch and layers_patch are JSON Patch operations on what world_read gives. Undoable (action undo). bake runs in the background: wait until world_baked. use gives the baked world to the open scene's terrain.",
             R"j({"action": {"type": "string", "enum": ["open", "create", "save", "bake", "stop", "undo", "redo", "use"], "description": "Done after the changes"},
                 "world": {"type": "string", "description": "open, create: its name"},
                 "size": {"type": "number", "description": "create: length of its sides (m)"}, "highest": {"type": "number"}, "seed": {"type": "integer"},
                 "biomes": {"type": "array", "items": {"type": "string"}, "description": "create: names, the first covers the ground"},
                 "land": {"type": "object"}, "land_patch": {"type": "array", "items": {"type": "object"}},
                 "layers": {"type": "array", "items": {"type": "object"}}, "layers_patch": {"type": "array", "items": {"type": "object"}}})j"));

    // --- Playing and looking ----------------------------------------------------------------
    add(tool("play", "Play", Does::Changes,
             "Starts and stops the game. start plays in the editor's view with the scene as it is now, and stop puts the scene back: its objects and their fields. What the game's code keeps elsewhere (statics, members that aren't fields) stays as it is. standalone plays in a window and a process of its own (scene tools don't see into it). pause holds the game, step lets it go on for some frames. speed 0.1 to 10 slows it down or up.",
             R"j({"action": {"type": "string", "enum": ["start", "stop", "standalone", "pause", "resume", "step"]},
                 "frames": {"type": "integer", "minimum": 1, "maximum": 10000, "description": "step (default 1)"}, "speed": {"type": "number", "minimum": 0.1, "maximum": 10}})j"));
    add(tool("input", "Send input to the game", Does::Changes,
             "Keys, mouse and text for the game that plays, one step after the other; returns when they are done. Keys by name: W, Space, Left Shift, Return, F1. {\"keys\": [\"W\", \"Left Shift\"], \"seconds\": 2} holds them; move turns the mouse by pixels over that time; at puts the pointer at a part of the picture (0 to 1); hold keeps keys down after the call, until release. The user's own mouse and keyboard aren't touched.",
             R"j({"steps": {"type": "array", "minItems": 1, "maxItems": 500, "items": {"type": "object", "additionalProperties": false, "properties": {
                    "keys": {"type": "array", "items": {"type": "string"}}, "buttons": {"type": "array", "items": {"type": "string", "enum": ["left", "middle", "right"]}},
                    "seconds": {"type": "number", "minimum": 0, "maximum": 120, "description": "Of game time (default: one frame down)"},
                    "move": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2}, "at": {"type": "array", "items": {"type": "number"}, "minItems": 2, "maxItems": 2},
                    "wheel": {"type": "number"}, "text": {"type": "string"}, "hold": {"type": "boolean"}, "release": {"type": "boolean", "description": "Lets go of everything first"}}}}})j", {"steps"}));
    add(tool("camera", "Move the view", Does::Changes,
             "Where the editor's view is seen from. Without arguments only reads it. target turns it towards a place or an object; frame moves back from objects until they are seen whole.",
             R"j({"position": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
                 "target": {"description": "A place [x, y, z], or an object", "type": ["array", "string"]},
                 "yaw": {"type": "number", "description": "Degrees to the left of -z"}, "pitch": {"type": "number", "description": "Degrees up"},
                 "frame": {"type": "array", "items": {"type": "string"}}})j"));
    add(tool("screenshot", "Take a picture", Does::Reads,
             "A picture of the scene or the running game. By default from the view as it is; position and target give another place, without moving the editor's view. Waits until nothing loads or compiles. With interface: as in the window, with the game's interface or the editor's handles (default while playing from the game's own camera). save also writes a PNG in full size into the project's .ve/captures. Several frames are blended in it: to judge fast particles such as flames and sparks use video.",
             R"j({"position": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3},
                 "target": {"description": "A place [x, y, z], or an object to look at", "type": ["array", "string"]},
                 "object": {"type": "string", "description": "Look at this object from a distance that shows it whole"},
                 "fov": {"type": "number", "minimum": 5, "maximum": 150, "description": "Degrees, up and down (default 60)"},
                 "width": {"type": "integer", "minimum": 64, "maximum": 4096, "description": "Default 1280"}, "height": {"type": "integer", "minimum": 64, "maximum": 4096},
                 "interface": {"type": "boolean"}, "png": {"type": "boolean", "description": "Lossless; default is JPEG"}, "save": {"type": "boolean"},
                 "wait": {"type": "boolean", "description": "Default true, but not while playing"}})j"));
    add(tool("video", "Record a video", Does::Reads,
             "Records the scene or the running game into a video file (.avi, Motion JPEG) in the project's .ve/captures, and returns its path with some of its frames as pictures. Every frame is one step of game time, however long it takes. path moves the camera through places; input is played meanwhile, as in the input tool.",
             R"j({"seconds": {"type": "number", "exclusiveMinimum": 0, "maximum": 120, "description": "Default 3"}, "fps": {"type": "integer", "minimum": 1, "maximum": 60, "description": "Default 30"},
                 "width": {"type": "integer", "minimum": 64, "maximum": 1920, "description": "Default 960"},
                 "frames": {"type": "integer", "minimum": 0, "maximum": 12, "description": "Pictures returned (default 4)"},
                 "path": {"type": "array", "minItems": 1, "maxItems": 100, "items": {"type": "object", "properties": {"position": {"type": "array", "items": {"type": "number"}, "minItems": 3, "maxItems": 3}, "target": {"type": ["array", "string"]}}, "required": ["position"]}},
                 "fov": {"type": "number", "minimum": 5, "maximum": 150}, "interface": {"type": "boolean"}, "input": {"type": "array", "items": {"type": "object"}},
                 "name": {"type": "string", "description": "The file's name"}})j"));
    return all;
}

} // namespace

const Json& agentTools()
{
    static const Json tools = makeTools();
    return tools;
}

const Json* agentTool(const std::string& name)
{
    for (const Json& t : agentTools())
        if (t["name"] == name) return &t;
    return nullptr;
}

const char* agentInstructions()
{
    return "Works the game editor of this project. Start with editor_status; editor_start opens the editor if it isn't open.\n"
           "Scene: scene_read, object_read, types (what there is, and its fields), then scene_edit with several operations at once (one undo step). Look at the result with screenshot.\n"
           "Assets are files in the project's assets folder: change data files with asset_write, not by hand, while the editor is open. C++ in code/ is built when a file is saved: wait until code, then problems.\n"
           "Playing: play start, input, screenshot or video, object_read, play stop.\n"
           "Anything else a person can do is a command (command_list, command_run) or in a panel (panel_read, panel_act). A dialog never blocks you: the call returns what it asks, answer with dialog.\n"
           "The user may be working in the same editor: they see your changes, undo is shared, and scene files are only written by scene_file save. Units are metres and degrees; y is up; -z is forward.";
}

bool answeredByProxy(const std::string& tool) { return tool == "editor_start"; }

} // namespace veditor
