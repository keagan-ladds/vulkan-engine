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
    return {.key = key, .label = label, .kind = Kind::Number, .unit = unit, .min = min, .max = max, .digits = digits, .standard = writtenNumber(standard), .tip = tip, .choices = {}, .choiceNames = {}, .condition = {}, .needs = {}};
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
        LayerSetting type = other(Kind::Choice, "type", "Shape", "rolling", "Rolling hills rise and fall around the ground. Sharp ridges only rise above it.");
        type.choices = {"rolling", "ridged"};
        type.choiceNames = {"Rolling hills", "Sharp ridges"};
        all.push_back({"noise", "Hills", "Adds rolling hills or sharp ridges, large or small.",
                       {type, number("height", "Height", "m", d.height, -5000.0f, 5000.0f, 1, "Height of the largest hills. A negative value turns them upside down."),
                        number("scale", "Size", "m", d.shape.scale, 1.0f, 50000.0f, 0, "Distance from one large hill to the next."),
                        whole("octaves", "Detail", d.shape.octaves, 1, 16, "Number of hill sizes. Each one is half the size of the one before."),
                        number("gain", "Roughness", "", d.shape.gain, 0.0f, 1.0f, 2, "Height of each smaller size of hills relative to the one before. Higher values look rougher."),
                        number("warp", "Distortion", "m", d.shape.warp, 0.0f, 5000.0f, 0, "How far the hills are pushed out of shape, to look less regular. 0 turns it off.")}});
    }
    {
        const DuneSettings d;
        all.push_back({"dunes", "Dunes", "Adds rows of sand dunes across the wind.",
                       {number("height", "Height", "m", d.height, 0.0f, 500.0f, 1, "Height of the tallest crests."), number("spacing", "Spacing", "m", d.spacing, 10.0f, 5000.0f, 0, "Distance from one crest to the next."),
                        number("windDegrees", "Wind direction", "°", d.windDegrees, -360.0f, 360.0f, 0, "Direction the wind blows to: 0 is north, 90 is east."),
                        number("slipDegrees", "Steep side angle", "°", d.slipDegrees, 5.0f, 45.0f, 0, "Slope of the side away from the wind. Dry sand settles at about 34°.")}});
    }
    {
        const KopjeSettings d;
        all.push_back({"kopjes", "Rock hills (kopjes)", "Adds lone hills of huge, rounded rocks that stand out of a plain.",
                       {number("perKm2", "Density", "per km²", d.perKm2, 0.0f, 100.0f, 1, "Most rock hills on a square kilometer. The conditions below can leave fewer."), range("height", "Height range", "m", d.height, 1.0f, 200.0f, "Height of the lowest and the tallest rock hills.")}});
    }
    {
        const DeltaSettings d;
        all.push_back({"delta", "Delta", "Turns low ground near the water into islands, channels and pools.",
                       {number("height", "Island height", "m", d.height, 0.0f, 50.0f, 1, "Height of the islands above the water."), number("depth", "Channel depth", "m", d.depth, 0.1f, 50.0f, 1, "Depth of the channels and pools."),
                        number("scale", "Island size", "m", d.scale, 10.0f, 5000.0f, 0, "Size of an island with the channels around it."),
                        number("reach", "Maximum height above water", "m", d.reach, 0.1f, 200.0f, 1, "Ground up to this height above the water becomes part of the delta. The delta fades out over the upper half.")}});
    }
    {
        const StreamPowerLayer d;
        const StreamPowerSettings& e = d.settings;
        all.push_back({"streamPower", "Erosion", "Cuts valleys with running water and settles steep slopes. It wears down the layers above it, not those below.",
                       {number("strength", "Strength", "", e.strength, 0.0f, 20.0f, 2, "How deep water cuts into the land. 0 cuts no valleys and only settles the slopes."),
                        number("minValleyArea", "Minimum valley area", "km²", e.minValleyArea, 0.0f, 100.0f, 3, "Area of land that drains into the smallest valleys. Lower values make more side valleys."),
                        number("maxUplift", "Uplift limit", "m", e.maxUplift, 1.0f, 5000.0f, 0, "Limits how hard deeply cut land rises back to its drawn height. Lower values keep high ground cut into many small valleys."),
                        number("maxSlopeDegrees", "Maximum slope", "°", e.maxSlopeDegrees, 5.0f, 80.0f, 0, "Steepest ground left after erosion. Steeper slopes settle to about this angle."),
                        number("slopeVariation", "Slope variation", "°", e.slopeVariation, 0.0f, 40.0f, 0, "How much the maximum slope varies from place to place, as in firmer and weaker rock."),
                        number("rockVariation", "Valley irregularity", "", e.rockVariation, 0.0f, 1.0f, 2, "0 makes straight, regular valleys. 1 makes them wind and branch unevenly."),
                        number("ridgeRounding", "Ridge rounding", "m", e.ridgeRounding, 0.0f, 200.0f, 0, "Distance over which crests and hollows are rounded. Lower values keep them sharper."),
                        number("valleyWidth", "Valley floor width", "m", e.valleyWidth, 0.0f, 1000.0f, 0, "Width of the flat floor of a valley that drains 1 km². Larger valleys get wider floors. 0 makes no flat floors."),
                        number("maxValleyWidth", "Maximum floor width", "m", e.maxValleyWidth, 0.0f, 2000.0f, 0, "Limits how wide the floors of large valleys get."),
                        byBiome(number("maxSlopeByBiome", "Maximum slope by biome", "°", e.maxSlopeDegrees, 5.0f, 80.0f, 0, "Steepest ground in this biome. Lower values make wide, gentle valley sides.")),
                        byBiome(number("strengthByBiome", "Strength by biome", "", 1.0f, 0.0f, 20.0f, 2, "Multiplies the erosion strength in this biome. 1 leaves it as it is, 0 cuts no valleys.")),
                        with(number("biomeBlend", "Biome blend distance", "m", d.biomeBlend, 0.0f, 5000.0f, 0, "Distance over which the slope and strength change from one biome to the next."), {"maxSlopeByBiome", "strengthByBiome"})}});
    }
    {
        const ThermalSettings d;
        all.push_back({"thermal", "Landslides", "Lets ground that is too steep slide down and gather at the foot of the slope.",
                       {number("maxSlopeDegrees", "Maximum slope", "°", d.maxSlopeDegrees, 1.0f, 89.0f, 0, "Ground steeper than this slides down."),
                        whole("rounds", "Slide steps", d.rounds, 0, 10000, "How long the ground slides. Higher values carry it farther from the slope.")}});
    }
    {
        const LayoutElevationLayer d;
        all.push_back({"layoutElevation", "Drawn shapes", "Creates the land drawn on the map. Without this layer, the drawn shapes have no effect on the ground.",
                       {number("warp", "Distortion", "m", d.warp, 0.0f, 5000.0f, 0, "How far the drawn shapes and biome borders are bent, to look more natural. 0 turns it off."),
                        number("warpScale", "Distortion size", "m", d.warpScale, 10.0f, 50000.0f, 0, "Size of the bends. Higher values make longer, gentler curves.")}});
    }
    return all;
}

std::vector<LayerSetting> makeMask()
{
    const Mask d;
    LayerSetting height = range("height", "Height range", "m", {0.0f, 100.0f}, -20000.0f, 20000.0f, "Applies the layer only where the ground made by the layers above is between these heights.");
    LayerSetting slope = range("slope", "Slope range", "°", {0.0f, 10.0f}, 0.0f, 90.0f, "Applies the layer only where the slope of the ground made by the layers above is in this range.");
    height.optional = slope.optional = true;
    height.condition = "Limit by height";
    slope.condition = "Limit by slope";
    return {
        other(Kind::Biomes, "biome", "Biomes", LayerJson::array(), "Applies the layer only in these biomes, as drawn on the map. Empty applies it in all of them."),
        other(Kind::Features, "feature", "Features", LayerJson::array(), "Applies the layer only in these terrain features. Empty applies it anywhere."),
        with(number("blend", "Border fade", "m", d.blend, 0.0f, 5000.0f, 0, "Distance over which the layer fades at the border of a biome or feature."), {"biome", "feature"}),
        height,
        with(number("heightBlend", "Height fade", "m", d.heightBlend, 0.0f, 5000.0f, 0, "How far below and above the height range the layer fades out."), {"height"}),
        slope,
        with(number("slopeBlend", "Slope fade", "°", d.slopeBlend, 0.0f, 90.0f, 0, "How far below and above the slope range the layer fades out."), {"slope"}),
        number("noiseScale", "Patch size", "m", d.noiseScale, 0.0f, 50000.0f, 0, "Applies the layer in random patches of about this size. 0 makes no patches."),
        with(number("noiseCoverage", "Patch coverage", "", d.noiseCoverage, 0.0f, 1.0f, 2, "Share of the land that the patches cover, from 0 to 1."), {"noiseScale"}),
        number("waterWithin", "Distance to water", "m", d.waterWithin, 0.0f, 5000.0f, 0, "Applies the layer only this close to the sea or a lake. 0 applies it anywhere."),
        with(other(Kind::Text, "image", "Mask image", "", "Image in the world's folder that covers the whole map. White applies the layer fully, black not at all."), {"image"}),
        other(Kind::Flag, "invert", "Invert conditions", false, "Applies the layer everywhere except where the conditions are met."),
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
