// The agents' tools for the project's assets, and for the land the World Builder describes.

#include "AgentServer.hpp"
#include "AgentValues.hpp"
#include "NewWorldDialog.hpp"
#include "Session.hpp"
#include "Shell.hpp"

#include <ve/assets/AssetManager.hpp>
#include <ve/assets/AudioCook.hpp>
#include <ve/assets/DataAsset.hpp>
#include <ve/assets/ModelData.hpp>
#include <ve/assets/TextureSettings.hpp>
#include <ve/core/Engine.hpp>
#include <ve/editor/Editor.hpp>
#include <ve/render/Renderer.hpp>

#include <QImage>
#include <QWidget>

#include <algorithm>

namespace veditor {

namespace fs = std::filesystem;
using ve::AssetDocument;
using ve::AssetType;
using ve::Json;

namespace {

fs::path fileOf(Shell& shell, const std::string& path) { return shell.session().project().assets() / QString::fromStdString(path).toStdWString(); }

/// The import settings of a file, whichever kind it has.
template <class Texture, class Model, class Audio>
auto withSettings(Shell& shell, const std::string& path, Texture&& texture, Model&& model, Audio&& audio)
{
    const fs::path file = fileOf(shell, path);
    switch (ve::assetTypeOf(path)) {
    case AssetType::Texture: return texture(ve::TextureSettings::forImage(file));
    case AssetType::Model: return model(ve::ModelSettings::forModel(file));
    case AssetType::Audio: return audio(ve::AudioSettings::forFile(file));
    default: throw AgentError(path + " is a file without settings of its own. Data files are .material, .biome, .subbiome, .foliage and .grass; scenes and prefabs are changed with scene_edit");
    }
}

Json settingsJson(Shell& shell, const std::string& path)
{
    const auto json = [](const auto& s) { return s.toJson(); };
    return withSettings(shell, path, json, json, json);
}

/// `values` merged and `patch` applied. A patch that doesn't fit says where.
Json changed(Json content, const AgentCall& call)
{
    if (call.has("values")) {
        if (!call.arguments["values"].is_object()) throw AgentError("values has to be an object");
        content.merge_patch(call.arguments["values"]);
    }
    if (call.has("patch")) {
        try {
            content = content.patch(call.arguments["patch"]);
        } catch (const Json::exception& e) {
            throw AgentError(std::string("The patch doesn't fit: ") + e.what());
        }
    }
    return content;
}

std::string existing(Shell& shell, const AgentCall& call)
{
    const std::string path = agentPathIn(shell.session().project().assets(), call.get<std::string>("path"));
    std::error_code ec;
    if (!fs::is_regular_file(fileOf(shell, path), ec)) throw AgentError("There is no asset \"" + path + "\"");
    return path;
}

} // namespace

#ifdef VE_WORLD_BUILDER

namespace {

using ve::worldbuilder::WorldMap;
using ve::worldgen::Land;
using ve::worldgen::LayerJson;

WorldMap& mapOf(Shell& shell)
{
    WorldMap* map = worldMap(shell);
    if (!map) throw AgentError("The World Builder isn't there");
    map->update(0.0f); // (its panel does it only while it is seen)
    return *map;
}

Json worldJson(const WorldMap& map)
{
    Json j{{"worlds", Json::array()}, {"status", map.status()}};
    for (const fs::path& w : map.worlds()) j["worlds"].push_back(QString::fromStdWString(w.filename().wstring()).toStdString());
    if (map.bad()) j["error"] = map.message();
    if (!map.warning().empty()) j["warning"] = map.warning();
    if (!map.findings().empty()) j["findings"] = map.findings();
    const auto* land = map.land();
    if (!land) return j;
    j["world"] = QString::fromStdWString(land->folder().filename().wstring()).toStdString();
    j["size"] = land->recipe().size;
    j["unsaved"] = land->unsaved();
    j["baked"] = map.baked();
    j["baking"] = map.baking();
    j["usedByTheScene"] = map.sceneUsesIt();
    for (const auto& [value, name] : land->recipe().biomes) j["biomes"].push_back(name);
    return j;
}

/// The recipe's or the land's JSON with its new value or a patch.
Json described(const AgentCall& call, const char* whole, const char* patch, Json now)
{
    if (call.has(whole)) now = call.arguments[whole];
    if (!call.has(patch)) return now;
    try {
        return now.patch(call.arguments[patch]);
    } catch (const Json::exception& e) {
        throw AgentError(std::string(patch) + " doesn't fit: " + e.what());
    }
}

} // namespace

bool worldBaking(Shell& shell)
{
    const WorldMap* map = worldMap(shell);
    return map && map->baking();
}

#else

bool worldBaking(Shell&) { return false; }

#endif

namespace {

/// Calls f(part) for every entry of a file's lists that names its kind and has fields (an effect's layers and their modules).
template <class F>
void eachPart(const Json& in, F&& f)
{
    if (in.is_object() && in.contains("type") && in["type"].is_string() && in.contains("fields") && in["fields"].is_object()) f(in);
    if (!in.is_structured()) return;
    for (const Json& inner : in) eachPart(inner, f);
}

std::string unreadable(const std::string& path) { return path + " isn't valid JSON, so nothing was read or changed: problems says where. Repair the file itself"; }

bool hasParts(const Json& file)
{
    bool any = false;
    eachPart(file, [&](const Json&) { any = true; });
    return any;
}

/// Says which parts and fields of theirs mean nothing: a file keeps them, but they do nothing.
void checkParts(const Json& file, Json& warnings)
{
    eachPart(file, [&](const Json& part) {
        const std::string name = part["type"].get<std::string>();
        const ve::TypeInfo* type = ve::TypeRegistry::get().find(name);
        if (!type) return warnings.push_back("There is no kind of part \"" + name + "\" (now): types lists them under parts");
        for (const auto& [key, value] : part["fields"].items())
            if (!type->field(key)) warnings.push_back(name + " has no field \"" + key + "\"");
    });
}

} // namespace

void addAgentAssets(AgentServer& server, Shell& shell)
{
    server.handle("asset_list", [&shell](AgentCall& call) -> AgentAnswer {
        ve::Editor& ed = shell.editor();
        const std::string folder = call.get<std::string>("folder"), search = call.get<std::string>("search"), type = call.get<std::string>("type");
        const size_t offset = size_t(std::max(call.get<int>("offset", 0), 0)), limit = size_t(std::clamp(call.get<int>("limit", 200), 1, 5000));
        std::vector<std::string> types;
        for (int t = 0; t <= int(AssetType::Other); ++t) types.push_back(ve::assetTypeName(AssetType(t)));
        if (!type.empty() && std::find(types.begin(), types.end(), type) == types.end()) throw AgentError("type has to be one of " + Json(types).dump());
        ed.assetFiles();
        ed.refreshAssetBrowser(); // (a file may have been written a moment ago)
        call.step = [&ed, folder, search, type, offset, limit, frames = 0]() mutable -> AgentAnswer {
            if (++frames < 3 || (ed.assetBrowserScanning() && frames < 2000)) return std::nullopt;
            Json files = Json::array();
            size_t found = 0;
            std::map<std::string, size_t> folders;
            for (const ve::AssetFile& f : ed.assetFiles()) {
                if (!folder.empty() && f.folder != folder && f.folder.rfind(folder + "/", 0) != 0) continue;
                if (!type.empty() && ve::assetTypeName(f.type) != type) continue;
                if (!search.empty() && !agentMatches(search, f.path)) continue;
                ++folders[f.folder];
                if (found++ < offset || files.size() >= limit) continue;
                files.push_back({{"path", f.path}, {"type", ve::assetTypeName(f.type)}, {"bytes", f.bytes}});
            }
            Json j{{"found", found}, {"files", std::move(files)}, {"folders", folders}};
            if (offset + limit < found) j["nextOffset"] = offset + limit;
            return AgentResult{std::move(j)};
        };
        return std::nullopt;
    });

    server.oneAtATime("asset_read", [](const AgentCall& call) { return call.arguments.value("picture", Json()) == true; });
    server.handle("asset_read", [&shell](AgentCall& call) -> AgentAnswer {
        const std::string path = existing(shell, call);
        Json j{{"path", path}, {"type", ve::assetTypeName(ve::assetTypeOf(path))}};
        if (AssetDocument::kindOf(path) != AssetDocument::Kind::None) {
            const auto content = ve::DataAssets::get(path);
            if (ve::DataAssets::broken(path)) throw AgentError(unreadable(path));
            j["values"] = *content;
            j["unsaved"] = ve::DataAssets::dirty(path);
            AssetDocument document;
            document.open(path);
            if (const std::string about = document.about(); !about.empty()) j["about"] = about;
            if (call.get<bool>("describe", false))
                for (const AssetDocument::Part& part : document.parts()) {
                    Json fields = Json::array();
                    for (const ve::FieldInfo* f : part.fields) {
                        Json field = agentField(*f, part.object, true);
                        field["now"] = f->get(part.object);
                        fields.push_back(std::move(field));
                    }
                    j["fields"].push_back({{"part", part.title}, {"fields", std::move(fields)}});
                }
            if (call.get<bool>("describe", false) && hasParts(*content)) j["partsAre"] = "Entries with a \"type\" and \"fields\" are parts: types lists the kinds (parts) and describes each by name";
        } else if (const AssetType type = ve::assetTypeOf(path); type == AssetType::Texture || type == AssetType::Model || type == AssetType::Audio) {
            j["settings"] = settingsJson(shell, path);
            if (const std::string cooked = shell.editor().cookedState(path); !cooked.empty()) j["cooked"] = cooked;
            if (type == AssetType::Model) j["materialSlots"] = shell.editor().materialSlots(path);
        } else j["about"] = "Scenes and prefabs are read by opening or placing them";
        if (!call.get<bool>("picture", false)) return AgentResult{std::move(j)};
        // The picture is made in the background, by whoever asks first; an image file is read as it is.
        if (ve::assetTypeOf(path) == AssetType::Texture) {
            QImage image(QString::fromStdWString(fileOf(shell, path).wstring()));
            if (!image.isNull()) {
                j["size"] = {image.width(), image.height()};
                if (image.width() > 512 || image.height() > 512) image = image.scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation);
                return AgentResult{std::move(j), {agentPicture(image)}};
            }
        }
        ve::AssetThumbnails* pictures = shell.editor().thumbnails();
        if (!pictures || (ve::assetTypeOf(path) != AssetType::Model && ve::assetTypeOf(path) != AssetType::Prefab)) {
            j["picture"] = "There is none of this kind of file: look at an object that uses it (screenshot)";
            return AgentResult{std::move(j)};
        }
        auto picture = std::make_shared<QImage>();
        const auto before = pictures->onPixels;
        pictures->forget(path);
        pictures->onPixels = [picture, path, before](const std::string& of, const ve::ImagePixels& p) {
            if (of == path && p.width > 0) *picture = QImage(p.rgba.data(), p.width, p.height, p.width * 4, QImage::Format_RGBA8888).copy();
            if (before) before(of, p);
        };
        pictures->get(path);
        // (Whatever happens, the assets panel gets its pictures again.)
        const std::shared_ptr<void> back(nullptr, [&shell, before](void*) { if (auto* p = shell.editor().thumbnails()) p->onPixels = before; });
        call.step = [pictures, picture, path, j, back, from = agentClock()]() mutable -> AgentAnswer {
            pictures->get(path);
            if (picture->isNull() && agentClock() - from < (pictures->pending() ? 60.0 : 2.0)) return std::nullopt;
            AgentResult r{std::move(j)};
            if (picture->isNull()) r.data["picture"] = "There is none";
            else r.pictures.push_back(agentPicture(*picture));
            return r;
        };
        return std::nullopt;
    });

    server.handle("asset_write", [&shell](AgentCall& call) -> AgentAnswer {
        ve::Editor& ed = shell.editor();
        const bool create = call.get<bool>("create", false), revert = call.get<bool>("revert", false);
        const std::string path = create ? agentPathIn(shell.session().project().assets(), call.get<std::string>("path")) : existing(shell, call);
        const auto kind = AssetDocument::kindOf(path);
        if (create) {
            if (kind == AssetDocument::Kind::None) throw AgentError("Files of this kind can't be made here: only materials, biomes, plants and the other kinds of asset the project knows");
            std::error_code ec;
            fs::create_directories(fileOf(shell, path).parent_path(), ec);
            const Json content = changed(AssetDocument::defaults(path), call);
            if (!ed.createAsset(path, content)) throw AgentError(path + " is there already, or can't be written");
            ed.refreshAssetBrowser();
            Json j{{"created", path}, {"values", content}}, wrong = Json::array();
            checkParts(content, wrong);
            if (!wrong.empty()) j["warnings"] = std::move(wrong);
            return AgentResult{std::move(j)};
        }
        if (kind == AssetDocument::Kind::None) {
            const auto save = [&](auto write) {
                return [&, write](auto settings) {
                    if (revert) {
                        ed.resetAssetSettings(path);
                        return settingsJson(shell, path);
                    }
                    const Json now = settings.toJson(), next = changed(now, call);
                    for (const auto& [key, value] : next.items())
                        if (!now.contains(key)) throw AgentError(path + " has no setting \"" + key + "\", but " + now.dump());
                    settings.applyJson(next);
                    if (!write(settings)) throw AgentError("The settings of " + path + " can't be written");
                    return settings.toJson();
                };
            };
            return AgentResult{{{"path", path}, {"settings", withSettings(shell, path, save([&](const auto& s) { return ed.saveTextureSettings(path, s); }), save([&](const auto& s) { return ed.saveModelSettings(path, s); }),
                                                                          save([&](const auto& s) { return ed.saveAudioSettings(path, s); }))}}};
        }
        if (revert) {
            ve::DataAssets::revert(path);
            return AgentResult{{{"reverted", path}, {"values", *ve::DataAssets::get(path)}}};
        }
        const auto before = ve::DataAssets::get(path);
        if (ve::DataAssets::broken(path)) throw AgentError(unreadable(path)); // (what is in it would be lost)
        const Json old = *before, next = changed(old, call);
        Json warnings = Json::array();
        const auto check = [&] { // Its editor has to be able to open it.
            AssetDocument document;
            document.open(path);
            const Json usual = AssetDocument::defaults(path);
            for (const auto& [key, value] : next.items()) {
                bool known = old.contains(key) || usual.contains(key);
                for (const AssetDocument::Part& part : document.parts())
                    for (const ve::FieldInfo* f : part.fields) known |= f->name == key;
                if (!known) warnings.push_back("\"" + key + "\" may mean nothing in this file: asset_read with describe lists its fields");
            }
            checkParts(next, warnings);
        };
        ve::DataAssets::set(path, next);
        try {
            check();
        } catch (const std::exception& e) {
            ve::DataAssets::set(path, old);
            throw AgentError(path + " can't be like that: " + e.what());
        }
        const bool save = call.get<bool>("save", true);
        if (save && !ed.saveAsset(path)) throw AgentError(path + " was changed in the editor, but can't be written");
        Json j{{"path", path}, {"saved", save}, {"values", next}};
        if (!warnings.empty()) j["warnings"] = std::move(warnings);
        return AgentResult{std::move(j)};
    });

#ifdef VE_WORLD_BUILDER
    server.handle("world_read", [&shell](AgentCall& call) -> AgentAnswer {
        WorldMap& map = mapOf(shell);
        map.findWorlds();
        const bool wantsPicture = call.get<bool>("picture", false);
        if (wantsPicture) {
            shell.showPanel("world");
            map.showAll();
        }
        call.step = [&shell, &map, wantsPicture, from = agentClock(), frames = 0]() mutable -> AgentAnswer {
            // (It looks for a world to open by itself, and draws in the background.)
            if (!wantsPicture) map.update(0.02f);
            if (++frames < 5 || (wantsPicture && map.land() && (agentClock() - from < 0.5 || (!map.pictureCurrent() && agentClock() - from < 60.0)))) return std::nullopt;
            AgentResult r{worldJson(map)};
            if (map.land()) {
                r.data["land"] = Json::parse(map.land()->land().text());
                r.data["layers"] = Json::parse(map.land()->layers().dump());
                if (wantsPicture)
                    if (auto* view = shell.panel("world")->findChild<QWidget*>("worldMap")) r.pictures.push_back(agentPicture(view->grab().toImage()));
            }
            return r;
        };
        return std::nullopt;
    });

    server.handle("world_edit", [&shell](AgentCall& call) -> AgentAnswer {
        WorldMap& map = mapOf(shell);
        const std::string action = call.get<std::string>("action"), name = call.get<std::string>("world");
        const auto said = [&](bool ok) {
            if (!ok) throw AgentError(map.message().empty() ? "It didn't work" : map.message());
        };
        if (action == "open" || action == "create") {
            if (map.baking()) throw AgentError("A world is being baked: wait, or stop it");
            if (map.land() && map.land()->unsaved()) throw AgentError("The open world has unsaved changes: save them, or undo them, first");
            map.findWorlds();
            if (action == "open") {
                const auto it = std::find_if(map.worlds().begin(), map.worlds().end(), [&](const fs::path& w) { return QString::fromStdWString(w.filename().wstring()).toStdString() == name; });
                if (it == map.worlds().end()) throw AgentError("There is no world \"" + name + "\". " + worldJson(map)["worlds"].dump());
                said(map.openWorld(fs::path(*it)));
            } else {
                ve::worldgen::NewWorld world;
                world.name = name;
                world.size = call.get<float>("size", world.size);
                world.highest = call.get<float>("highest", world.highest);
                world.seed = call.get<uint32_t>("seed", world.seed);
                world.biomes = call.get<std::vector<std::string>>("biomes");
                if (const std::string wrong = ve::worldgen::whatIsWrong(map.worldsFolder(), world); !wrong.empty()) throw AgentError(wrong);
                said(map.createWorld(world));
            }
        }
        auto* land = map.land();
        if (!land) throw AgentError("No world is open: open or create one");
        if (call.has("land") || call.has("land_patch") || call.has("layers") || call.has("layers_patch")) {
            if (map.baking()) throw AgentError("The world is being baked: wait, or stop it");
            // Both are read before either changes: a mistake leaves everything as it was.
            const Json layers = described(call, "layers", "layers_patch", Json::parse(land->layers().dump()));
            Land next = Land::parse(described(call, "land", "land_patch", Json::parse(land->land().text())), land->recipe());
            land->beginChange();
            try {
                land->setLayers(LayerJson::parse(layers.dump()));
                land->set(std::move(next));
            } catch (...) {
                land->endChange();
                throw;
            }
            land->endChange();
        }
        if (action == "save") said(map.save());
        else if (action == "bake") said(map.bake());
        else if (action == "stop") map.stopBake();
        else if (action == "undo" || action == "redo") {
            if (action == "undo" ? !land->canUndo() : !land->canRedo()) throw AgentError("There is nothing to " + action);
            action == "undo" ? map.undo() : map.redo();
        } else if (action == "use") {
            if (shell.editor().mode() != ve::Editor::Mode::Edit || shell.engine().loading()) throw AgentError("Stop the game first, and wait until the scene is loaded");
            if (!map.baked() || map.baking()) throw AgentError("It has to be baked first");
            useWorldInScene(shell, map);
            if (auto* terrain = ve::Terrain::find(shell.engine().scene())) shell.editor().bakeTerrainMaps(*terrain, true);
        } else if (!action.empty() && action != "open" && action != "create") throw AgentError("action has to be open, create, save, bake, stop, undo, redo or use");
        map.update(0.0f);
        return AgentResult{worldJson(map)};
    });
#else
    for (const char* tool : {"world_read", "world_edit"})
        server.handle(tool, [](AgentCall&) -> AgentAnswer { throw AgentError("This editor was built without the World Builder"); });
#endif
}

} // namespace veditor
