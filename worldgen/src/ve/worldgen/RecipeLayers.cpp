#include "ve/worldgen/RecipeLayers.hpp"

#include "ve/worldgen/Recipe.hpp"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <stdexcept>
#include <utility>

namespace ve::worldgen {

namespace {

using Kind = LayerSetting::Kind;

LayerSetting number(const char* key, const char* label, const char* unit, float standard, float min, float max, int digits, const char* tip)
{
    return {.key = key, .label = label, .kind = Kind::Number, .unit = unit, .min = min, .max = max, .digits = digits, .standard = writtenNumber(standard), .tip = tip, .choices = {}, .needs = {}};
}

LayerSetting whole(const char* key, const char* label, int standard, int min, int max, const char* tip)
{
    LayerSetting s = number(key, label, "", 0.0f, float(min), float(max), 0, tip);
    s.kind = Kind::Whole;
    s.standard = standard;
    return s;
}

LayerSetting range(const char* key, const char* label, const char* unit, glm::vec2 standard, float min, float max, const char* tip)
{
    LayerSetting s = number(key, label, unit, 0.0f, min, max, 0, tip);
    s.kind = Kind::Range;
    s.standard = LayerJson::array({writtenNumber(standard.x), writtenNumber(standard.y)});
    return s;
}

LayerSetting other(Kind kind, const char* key, const char* label, LayerJson standard, const char* tip)
{
    LayerSetting s = number(key, label, "", 0.0f, 0.0f, 0.0f, 0, tip);
    s.kind = kind;
    s.standard = std::move(standard);
    return s;
}

LayerSetting with(LayerSetting s, std::vector<std::string> needs)
{
    s.needs = std::move(needs);
    return s;
}

LayerSetting byBiome(LayerSetting s)
{
    s.kind = Kind::ByBiome;
    return s;
}

std::vector<LayerType> makeTypes()
{
    std::vector<LayerType> all;
    {
        const NoiseLayer d;
        LayerSetting type = other(Kind::Choice, "type", "Shape", "rolling", "rolling: hills and hollows; ridged: sharp crests over the ground");
        type.choices = {"rolling", "ridged"};
        all.push_back({"noise", "Hills", "Rolling hills or sharp ridges, large or small",
                       {type, number("height", "Height", "m", d.height, -5000.0f, 5000.0f, 1, "Height of the largest hills"),
                        number("scale", "Size", "m", d.shape.scale, 1.0f, 50000.0f, 0, "From one large hill to the next"),
                        whole("octaves", "Detail", d.shape.octaves, 1, 16, "How many times smaller hills are added, each half the size of the ones before"),
                        number("gain", "Roughness", "", d.shape.gain, 0.0f, 1.0f, 2, "Height of the smaller hills next to the larger ones"),
                        number("warp", "Bent", "m", d.shape.warp, 0.0f, 5000.0f, 0, "How far the shapes are bent out of line")}});
    }
    {
        const DuneSettings d;
        all.push_back({"dunes", "Dunes", "Rows of sand dunes across the wind",
                       {number("height", "Height", "m", d.height, 0.0f, 500.0f, 1, "Of the tallest crests"), number("spacing", "Spacing", "m", d.spacing, 10.0f, 5000.0f, 0, "From one crest to the next"),
                        number("windDegrees", "Wind", "degrees", d.windDegrees, -360.0f, 360.0f, 0, "Where it blows to: 0 north, 90 east"),
                        number("slipDegrees", "Steep side", "degrees", d.slipDegrees, 5.0f, 45.0f, 0, "Slope of the side away from the wind; dry sand settles near 34")}});
    }
    {
        const KopjeSettings d;
        all.push_back({"kopjes", "Rock hills (kopjes)", "Lone hills of huge, rounded rocks standing out of a plain",
                       {number("perKm2", "How many", "per km²", d.perKm2, 0.0f, 100.0f, 1, "At most"), range("height", "Height", "m", d.height, 1.0f, 200.0f, "Of the lowest and the tallest")}});
    }
    {
        const DeltaSettings d;
        all.push_back({"delta", "Delta", "Low islands between channels and pools, on low ground at the water",
                       {number("height", "Islands", "m", d.height, 0.0f, 50.0f, 1, "How far they stand above the water"), number("depth", "Channels", "m", d.depth, 0.1f, 50.0f, 1, "How far they reach below it"),
                        number("scale", "Size", "m", d.scale, 10.0f, 5000.0f, 0, "Of an island with its channels"),
                        number("reach", "Up to", "m", d.reach, 0.1f, 200.0f, 1, "Ground up to this far above the water becomes delta")}});
    }
    {
        const StreamPowerLayer d;
        const StreamPowerSettings& e = d.settings;
        all.push_back({"streamPower", "Erosion", "Running water cuts valleys, and slopes settle. Hills in layers above it are worn, those below it aren't",
                       {number("strength", "Strength", "", e.strength, 0.0f, 20.0f, 2, "How deep water cuts; 0: only the slopes settle"),
                        number("minValleyArea", "Valleys from", "km²", e.minValleyArea, 0.0f, 100.0f, 3, "Land that drains into the smallest valley: less gives more side valleys"),
                        number("maxUplift", "Pushes back", "m", e.maxUplift, 1.0f, 5000.0f, 0, "How far below its drawn height land still pushes back up harder"),
                        number("maxSlopeDegrees", "Steepest ground", "degrees", e.maxSlopeDegrees, 5.0f, 80.0f, 0, "No ground is left steeper than this..."),
                        number("slopeVariation", "... give or take", "degrees", e.slopeVariation, 0.0f, 40.0f, 0, "Firmer and weaker rock"),
                        number("rockVariation", "Winding", "", e.rockVariation, 0.0f, 1.0f, 2, "0: straight, regular valleys; 1: they wind and branch unevenly"),
                        number("ridgeRounding", "Rounded ridges", "m", e.ridgeRounding, 0.0f, 200.0f, 0, "Crests and hollows are rounded over about this distance"),
                        number("valleyWidth", "Valley floor", "m", e.valleyWidth, 0.0f, 1000.0f, 0, "Its width where 1 km² drains into it"),
                        number("maxValleyWidth", "... at most", "m", e.maxValleyWidth, 0.0f, 2000.0f, 0, ""),
                        byBiome(number("maxSlopeByBiome", "Steepest ground by biome", "degrees", e.maxSlopeDegrees, 5.0f, 80.0f, 0, "Less gives wide, gentle valley sides")),
                        byBiome(number("strengthByBiome", "Strength by biome", "", 1.0f, 0.0f, 20.0f, 2, "Times the strength above")),
                        with(number("biomeBlend", "Biomes blend over", "m", d.biomeBlend, 0.0f, 5000.0f, 0, "From one biome's slope and strength to the next one's"), {"maxSlopeByBiome", "strengthByBiome"})}});
    }
    {
        const ThermalSettings d;
        all.push_back({"thermal", "Slides", "Ground that is too steep slides down and gathers at the foot",
                       {number("maxSlopeDegrees", "Steepest ground", "degrees", d.maxSlopeDegrees, 1.0f, 89.0f, 0, "Anything steeper slides"),
                        whole("rounds", "Rounds", d.rounds, 0, 10000, "How far it slides: more gathers further out")}});
    }
    {
        const LayoutElevationLayer d;
        all.push_back({"layoutElevation", "Drawn shapes", "The land as it is drawn on the map. Without this layer there is none of it",
                       {number("warp", "Bent", "m", d.warp, 0.0f, 5000.0f, 0, "How far the shapes and the biomes' borders are bent, to look less drawn"),
                        number("warpScale", "Size of the bends", "m", d.warpScale, 10.0f, 50000.0f, 0, "")}});
    }
    return all;
}

std::vector<LayerSetting> makeMask()
{
    const Mask d;
    LayerSetting height = range("height", "Between heights", "m", {0.0f, 100.0f}, -20000.0f, 20000.0f, "Only where the ground so far is between these heights");
    LayerSetting slope = range("slope", "Between slopes", "degrees", {0.0f, 10.0f}, 0.0f, 90.0f, "Only where the ground so far is this steep");
    height.optional = slope.optional = true;
    return {
        other(Kind::Biomes, "biome", "In biomes", LayerJson::array(), "Only in these biomes, as drawn on the map; none: in all of them"),
        other(Kind::Features, "feature", "In features", LayerJson::array(), "Only in these terrain features; none: anywhere"),
        with(number("blend", "Fades over", "m", d.blend, 0.0f, 5000.0f, 0, "Width of the change at a biome's or a feature's border"), {"biome", "feature"}),
        height,
        with(number("heightBlend", "Fades over", "m", d.heightBlend, 0.0f, 5000.0f, 0, "Beyond either height"), {"height"}),
        slope,
        with(number("slopeBlend", "Fades over", "degrees", d.slopeBlend, 0.0f, 90.0f, 0, "Beyond either slope"), {"slope"}),
        number("noiseScale", "In patches of", "m", d.noiseScale, 0.0f, 50000.0f, 0, "About this size; 0: no patches"),
        with(number("noiseCoverage", "Patches cover", "", d.noiseCoverage, 0.0f, 1.0f, 2, "Share of the land, 0 to 1"), {"noiseScale"}),
        number("waterWithin", "Water within", "m", d.waterWithin, 0.0f, 5000.0f, 0, "Only this close to the sea or a lake; 0: anywhere"),
        with(other(Kind::Text, "image", "Image", "", "A painted image over the whole map, white = full effect: a file in the world's folder"), {"image"}),
        other(Kind::Flag, "invert", "Everywhere but there", false, "Turns the conditions round"),
    };
}

// ---- The text ----------------------------------------------------------------

size_t skipSpace(const std::string& t, size_t i) { return std::min(t.find_first_not_of(" \t\r\n", i), t.size()); }

// Where the JSON value that starts at `i` ends. (The text was parsed before: it is well formed.)
size_t valueEnd(const std::string& t, size_t i)
{
    const auto stringEnd = [&](size_t at) {
        for (++at; t[at] != '"'; ++at)
            if (t[at] == '\\') ++at;
        return at + 1;
    };
    if (t[i] == '"') return stringEnd(i);
    if (t[i] != '{' && t[i] != '[') return std::min(t.find_first_of(",]} \t\r\n", i), t.size());
    for (int depth = 0;;) {
        if (t[i] == '"') {
            i = stringEnd(i);
            continue;
        }
        if (t[i] == '{' || t[i] == '[') ++depth;
        if ((t[i] == '}' || t[i] == ']') && --depth == 0) return i + 1;
        ++i;
    }
}

// Where the value of the recipe's "layers" starts; npos when there is none.
size_t findLayers(const std::string& t)
{
    size_t i = skipSpace(t, 0) + 1;
    for (;;) {
        i = skipSpace(t, i);
        if (t[i] == ',') i = skipSpace(t, i + 1);
        if (t[i] == '}') return std::string::npos;
        const size_t keyEnd = valueEnd(t, i);
        const bool here = LayerJson::parse(t.substr(i, keyEnd - i)) == "layers";
        i = skipSpace(t, skipSpace(t, keyEnd) + 1); // (over the colon)
        if (here) return i;
        i = valueEnd(t, i);
    }
}

std::string oneLine(const LayerJson& j)
{
    if (!j.is_structured()) return j.dump();
    std::string out;
    for (const auto& [key, value] : j.items()) {
        if (!out.empty()) out += ", ";
        if (j.is_object()) out += LayerJson(key).dump() + ": ";
        out += oneLine(value);
    }
    return j.is_object() ? "{" + out + "}" : "[" + out + "]";
}

} // namespace

const std::vector<LayerType>& layerTypes()
{
    static const std::vector<LayerType> all = makeTypes();
    return all;
}

const LayerType* layerType(const std::string& op)
{
    const auto& all = layerTypes();
    const auto at = std::find_if(all.begin(), all.end(), [&](const LayerType& t) { return t.op == op; });
    return at == all.end() ? nullptr : &*at;
}

const std::vector<LayerSetting>& maskSettings()
{
    static const std::vector<LayerSetting> all = makeMask();
    return all;
}

LayerJson newLayer(const std::string& op, const std::string& id)
{
    const LayerType* type = layerType(op);
    if (!type) throw std::runtime_error("unknown operation \"" + op + "\"");
    LayerJson layer = {{"id", id}, {"op", op}, {"v", 1}};
    if (op == "kopjes") layer["mask"] = {{"slope", {0, 9}}}; // (they stand on plains)
    for (const LayerSetting& s : type->settings)
        if (s.kind != Kind::ByBiome && s.needs.empty()) layer[s.key] = s.standard;
    if (op == "noise") layer["height"] = 14, layer["scale"] = 400; // (hills to walk over)
    return layer;
}

double writtenNumber(float value)
{
    char text[64];
    const auto end = std::to_chars(text, text + sizeof text, value).ptr;
    double written = double(value);
    std::from_chars(text, end, written);
    return written;
}

std::string withLayers(const std::string& recipe, const LayerJson& layers)
{
    LayerJson before;
    try {
        before = LayerJson::parse(recipe);
    } catch (const LayerJson::exception& e) {
        throw std::runtime_error(e.what());
    }
    const size_t list = before.is_object() ? findLayers(recipe) : std::string::npos;
    if (list == std::string::npos || !before["layers"].is_array()) throw std::runtime_error("the recipe has no list of \"layers\"");

    // The layers as they are written.
    std::vector<std::string> written;
    const size_t first = skipSpace(recipe, list + 1);
    size_t last = first;
    for (size_t i = first; recipe[i] != ']';) {
        last = valueEnd(recipe, i);
        written.push_back(recipe.substr(i, last - i));
        i = skipSpace(recipe, last);
        if (recipe[i] == ',') i = skipSpace(recipe, i + 1);
    }
    const std::string space = recipe.substr(list + 1, first - list - 1); // (between them: a line break, or nothing)
    std::string out = recipe.substr(0, first);
    for (size_t i = 0; i < layers.size(); ++i) {
        if (i > 0) out += "," + (space.empty() ? std::string(" ") : space);
        const auto same = std::find(before["layers"].begin(), before["layers"].end(), layers[i]);
        out += same != before["layers"].end() ? written[size_t(same - before["layers"].begin())] : oneLine(layers[i]);
    }
    return out + recipe.substr(last);
}

void replaceFile(const std::filesystem::path& file, const std::string& content)
{
    std::filesystem::path part = file;
    part += ".part";
    {
        std::ofstream stream(part, std::ios::binary);
        stream << content;
        if (!stream.flush()) throw std::runtime_error("can't write " + part.string());
    }
    std::error_code ec;
    std::filesystem::rename(part, file, ec);
    if (ec) throw std::runtime_error("can't write " + file.string() + ": " + ec.message());
}

} // namespace ve::worldgen
