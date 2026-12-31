#include "ve/worldgen/Recipe.hpp"

#include "ve/worldgen/Settings.hpp"

#include <cmath>
#include <fstream>
#include <set>
#include <stdexcept>

namespace ve::worldgen {

namespace {

void checkBiome(const Settings& s, const Recipe& recipe, const std::string& name)
{
    for (const auto& [value, biome] : recipe.biomes)
        if (biome == name) return;
    s.fail("no biome \"" + name + "\" in \"biomes\"");
}

Mask readMask(const Json& json, const std::string& where, const Recipe& recipe)
{
    Settings s(json, where + ", mask");
    Mask m;
    if (const Json* j = s.find("biome")) {
        for (const Json& name : j->is_array() ? *j : Json::array({*j})) {
            if (!name.is_string()) s.fail("\"biome\" should be a biome's name, or a list of them");
            m.biomes.push_back(name.get<std::string>());
            checkBiome(s, recipe, m.biomes.back());
        }
    }
    if (const Json* j = s.find("feature")) {
        for (const Json& name : j->is_array() ? *j : Json::array({*j})) {
            if (!name.is_string()) s.fail("\"feature\" should be a terrain feature's name, or a list of them");
            m.features.push_back(name.get<std::string>());
        }
    }
    s.number("blend", m.blend, 0.0f, 5000.0f);
    glm::vec2 range;
    if (s.range("height", range, -20000.0f, 20000.0f)) m.height = range;
    s.number("heightBlend", m.heightBlend, 0.0f, 5000.0f);
    if (s.range("slope", range, 0.0f, 90.0f)) m.slope = range;
    s.number("slopeBlend", m.slopeBlend, 0.0f, 90.0f);
    s.number("noiseScale", m.noiseScale, 0.0f, 50000.0f);
    s.number("noiseCoverage", m.noiseCoverage, 0.0f, 1.0f);
    s.number("waterWithin", m.waterWithin, 0.0f, 5000.0f);
    s.text("image", m.image);
    s.flag("invert", m.invert);
    s.finish();
    return m;
}

Layer readLayer(const Json& json, size_t number, const Recipe& recipe)
{
    std::string where = "layer " + std::to_string(number + 1);
    Layer layer;
    if (json.is_object() && json.contains("id") && json["id"].is_string()) layer.id = json["id"].get<std::string>();
    if (layer.id.empty()) throw std::runtime_error(where + ": needs an \"id\" (its name)");
    where += " (\"" + layer.id + "\")";
    Settings s(json, where);
    s.find("id");
    std::string op;
    s.text("op", op);
    s.whole("v", layer.version, 1, 1000);
    s.flag("enabled", layer.enabled);
    if (const Json* mask = s.find("mask")) layer.mask = readMask(*mask, where, recipe);

    if (op == "layoutElevation") {
        LayoutElevationLayer o;
        s.number("warp", o.warp, 0.0f, 5000.0f);
        s.number("warpScale", o.warpScale, 10.0f, 50000.0f);
        layer.op = o;
    } else if (op == "noise") {
        NoiseLayer o;
        std::string type = "rolling";
        s.text("type", type);
        if (type != "rolling" && type != "ridged") s.fail("\"type\" should be \"rolling\" or \"ridged\"");
        o.ridged = type == "ridged";
        s.number("height", o.height, -5000.0f, 5000.0f);
        s.number("scale", o.shape.scale, 1.0f, 50000.0f);
        s.whole("octaves", o.shape.octaves, 1, 16);
        s.number("gain", o.shape.gain, 0.0f, 1.0f);
        s.number("warp", o.shape.warp, 0.0f, 5000.0f);
        layer.op = o;
    } else if (op == "streamPower") {
        StreamPowerLayer o;
        s.number("strength", o.settings.strength, 0.0f, 20.0f);
        s.number("minValleyArea", o.settings.minValleyArea, 0.0f, 100.0f);
        s.number("maxUplift", o.settings.maxUplift, 1.0f, 5000.0f);
        s.number("maxSlopeDegrees", o.settings.maxSlopeDegrees, 5.0f, 80.0f);
        s.number("slopeVariation", o.settings.slopeVariation, 0.0f, 40.0f);
        s.number("rockVariation", o.settings.rockVariation, 0.0f, 1.0f);
        s.number("ridgeRounding", o.settings.ridgeRounding, 0.0f, 200.0f);
        s.number("valleyWidth", o.settings.valleyWidth, 0.0f, 1000.0f);
        s.number("maxValleyWidth", o.settings.maxValleyWidth, 0.0f, 2000.0f);
        const auto byBiome = [&](const char* key, std::map<std::string, float>& values, float lowest, float highest) {
            const Json* by = s.find(key);
            if (!by) return;
            if (!by->is_object()) s.fail(std::string("\"") + key + "\" should be { \"biome\": value, ... }");
            for (const auto& [name, value] : by->items()) {
                checkBiome(s, recipe, name);
                values[name] = s.toNumber(value, name, lowest, highest);
            }
        };
        byBiome("strengthByBiome", o.strengthByBiome, 0.0f, 20.0f);
        byBiome("maxSlopeByBiome", o.maxSlopeByBiome, 5.0f, 80.0f);
        s.number("biomeBlend", o.biomeBlend, 0.0f, 5000.0f);
        layer.op = o;
    } else if (op == "thermal") {
        ThermalLayer o;
        s.number("maxSlopeDegrees", o.settings.maxSlopeDegrees, 1.0f, 89.0f);
        s.whole("rounds", o.settings.rounds, 0, 10000);
        layer.op = o;
    } else if (op == "dunes") {
        DunesLayer o;
        s.number("height", o.settings.height, 0.0f, 500.0f);
        s.number("spacing", o.settings.spacing, 10.0f, 5000.0f);
        s.number("windDegrees", o.settings.windDegrees, -360.0f, 360.0f);
        s.number("slipDegrees", o.settings.slipDegrees, 5.0f, 45.0f);
        layer.op = o;
    } else if (op == "kopjes") {
        KopjesLayer o;
        s.number("perKm2", o.settings.perKm2, 0.0f, 100.0f);
        s.range("height", o.settings.height, 1.0f, 200.0f);
        layer.op = o;
    } else if (op == "delta") {
        DeltaLayer o;
        if (recipe.seaLevel == kNoSea) s.fail("a delta needs the recipe's \"seaLevel\"");
        s.number("height", o.settings.height, 0.0f, 50.0f);
        s.number("depth", o.settings.depth, 0.1f, 50.0f);
        s.number("scale", o.settings.scale, 10.0f, 5000.0f);
        s.number("reach", o.settings.reach, 0.1f, 200.0f);
        layer.op = o;
    } else {
        s.fail(op.empty() ? "needs an \"op\" (its operation)" : "unknown operation \"" + op + "\" (layoutElevation, noise, streamPower, thermal, dunes, kopjes or delta)");
    }
    if (layer.version != 1) s.fail("\"" + op + "\" has no version " + std::to_string(layer.version) + " in this tool");
    s.finish();
    return layer;
}

// Fields copied into every generated object as they are.
void readFields(Settings& s, Json& fields)
{
    const Json* j = s.find("fields");
    if (!j) return;
    if (!j->is_object()) s.fail("\"fields\" should be { \"field\": value, ... }");
    fields = *j;
}

void readFeatures(Settings& s, Recipe& r)
{
    if (const Json* j = s.find("rivers")) {
        Settings o(*j, "rivers");
        o.number("streamArea", r.rivers.streamArea, 0.0f, 1000.0f);
        o.number("minLength", r.rivers.minLength, 50.0f, 100000.0f);
        if (const Json* names = o.find("notFrom")) {
            for (const Json& name : names->is_array() ? *names : Json::array({*names})) {
                if (!name.is_string()) o.fail("\"notFrom\" should be a biome's name, or a list of them");
                r.rivers.notFrom.push_back(name.get<std::string>());
                checkBiome(o, r, r.rivers.notFrom.back());
            }
        }
        o.number("widthAt1Km2", r.rivers.widthAt1Km2, 0.1f, 200.0f);
        o.range("width", r.rivers.width, 0.5f, 500.0f);
        o.number("depthPerWidth", r.rivers.depthPerWidth, 0.01f, 1.0f);
        o.range("depth", r.rivers.depth, 0.1f, 50.0f);
        o.number("valley", r.rivers.valley, 0.0f, 2000.0f);
        o.number("stray", r.rivers.stray, 16.0f, 2000.0f);
        readFields(o, r.rivers.fields);
        o.finish();
    }
    if (const Json* j = s.find("roads")) {
        Settings o(*j, "roads");
        o.number("width", r.roads.width, 1.0f, 50.0f);
        o.number("maxGradeDegrees", r.roads.maxGradeDegrees, 1.0f, 40.0f);
        o.number("wander", r.roads.wander, 0.0f, 1.0f);
        o.number("fordDepth", r.roads.fordDepth, 0.05f, 5.0f);
        o.number("bridgeDepth", r.roads.bridgeDepth, 0.05f, 50.0f);
        readFields(o, r.roads.fields);
        o.finish();
    }
    if (const Json* j = s.find("sites")) {
        Settings o(*j, "sites");
        o.number("radius", r.sites.radius, 2.0f, 1000.0f);
        o.number("falloff", r.sites.falloff, 0.0f, 1000.0f);
        o.number("aboveWater", r.sites.aboveWater, 0.0f, 50.0f);
        readFields(o, r.sites.fields);
        o.finish();
    }
    if (const Json* j = s.find("checks")) {
        Settings o(*j, "checks");
        o.number("maxEarthwork", r.checks.maxEarthwork, 0.1f, 200.0f);
        o.number("maxRiverCut", r.checks.maxRiverCut, 0.1f, 500.0f);
        o.range("driveMinutes", r.checks.driveMinutes, 0.0f, 600.0f);
        o.number("driveSpeed", r.checks.driveSpeed, 1.0f, 100.0f);
        o.number("closedToDegrees", r.checks.closedToDegrees, 0.0f, 89.0f);
        if (const Json* shares = o.find("minPercent")) {
            if (!shares->is_object()) o.fail("\"minPercent\" should be { \"biome\": percent of the map, ... }");
            for (const auto& [name, value] : shares->items()) {
                checkBiome(o, r, name);
                r.checks.minPercent[name] = o.toNumber(value, name, 0.0f, 100.0f);
            }
        }
        o.finish();
    }
}

} // namespace

Recipe Recipe::parse(const Json& json)
{
    Settings s(json, "recipe");
    int format = 0;
    s.whole("version", format, 0, 1000);
    if (format != 1) s.fail("\"version\" should be 1");
    s.find("comment");
    Recipe r;
    s.number("size", r.size, 128.0f, 65536.0f);
    const float cells = r.size / 8.0f;
    if (cells != std::floor(cells) || (int(cells) & (int(cells) - 1)) != 0) s.fail("\"size\" should be 128, 256, 512 ... 4096, 8192 or 16384 metres");
    int seed = 1;
    s.whole("seed", seed, 0, 1000000);
    r.seed = uint32_t(seed);
    s.range("heightRange", r.heightRange, -20000.0f, 20000.0f);
    s.number("seaLevel", r.seaLevel, -20000.0f, 20000.0f);
    s.flag("lakes", r.lakes);
    if (const Json* biomes = s.find("biomes")) {
        if (!biomes->is_object()) s.fail("\"biomes\" should be { \"pixel value\": \"name\", ... }");
        for (const auto& [value, name] : biomes->items()) {
            size_t used = 0;
            int v = -1;
            try {
                v = std::stoi(value, &used);
            } catch (const std::exception&) {
            }
            if (used != value.size() || v < 0 || v > 255 || !name.is_string()) s.fail("\"biomes\": \"" + value + "\" should be a pixel value (0 to 255) with a name");
            r.biomes[v] = name.get<std::string>();
        }
    }
    if (const Json* map = s.find("biomeMap")) {
        Settings b(*map, "biomeMap");
        b.number("wander", r.biomeMap.wander, 0.0f, 2000.0f);
        if (const Json* rules = b.find("rules")) {
            if (!rules->is_array()) b.fail("\"rules\" should be a list");
            for (size_t i = 0; i < rules->size(); ++i) {
                const std::string where = "biomeMap, rule " + std::to_string(i + 1);
                Settings one((*rules)[i], where);
                BiomeRule rule;
                one.text("set", rule.set);
                checkBiome(one, r, rule.set);
                const Json* mask = one.find("where");
                if (!mask) one.fail("needs a \"where\"");
                rule.where = readMask(*mask, where, r);
                one.finish();
                r.biomeMap.rules.push_back(std::move(rule));
            }
        }
        b.finish();
    }
    s.find("maps"); // (how the terrain's maps are baked, from the scene: TerrainMapSettings)
    s.flag("network", r.network);
    readFeatures(s, r);
    const Json* layers = s.find("layers");
    if (!layers || !layers->is_array() || layers->empty()) s.fail("needs \"layers\": a list with at least one");
    s.finish();
    std::set<std::string> ids;
    for (size_t i = 0; i < layers->size(); ++i) {
        r.layers.push_back(readLayer((*layers)[i], i, r));
        if (!ids.insert(r.layers.back().id).second) s.fail("two layers are called \"" + r.layers.back().id + "\"");
    }
    return r;
}

Recipe Recipe::load(const std::filesystem::path& file)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("can't read " + file.string());
    Json json;
    try {
        json = Json::parse(in);
    } catch (const Json::exception& e) {
        throw std::runtime_error(file.string() + ": " + e.what());
    }
    return parse(json);
}

size_t Recipe::firstDetailLayer() const
{
    for (size_t i = layers.size(); i-- > 0;)
        if (layers[i].enabled && std::holds_alternative<StreamPowerLayer>(layers[i].op)) return i + 1;
    return layers.size();
}

} // namespace ve::worldgen
