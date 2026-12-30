#include "ve/worldgen/Land.hpp"

#include "ve/core/Jobs.hpp"
#include "ve/worldgen/Settings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <limits>
#include <set>
#include <stdexcept>
#include <utility>

namespace ve::worldgen {

namespace {

using Type = LandFeature::Type;
using Kind = LandShape::Kind;

constexpr std::array<std::pair<const char*, Type>, 7> kTypes{{{"valley", Type::Valley}, {"plain", Type::Plain}, {"hill", Type::Hill}, {"plateau", Type::Plateau},
                                                              {"mountains", Type::Mountains}, {"lake", Type::Lake}, {"area", Type::Area}}};

// Distance (m) from p to the piece a-b of a line; `t` = how far along it the nearest point is (0..1).
float toPiece(glm::vec2 p, glm::vec2 a, glm::vec2 b, float& t)
{
    const glm::vec2 d = b - a;
    const float length2 = glm::dot(d, d);
    t = length2 > 0.0f ? std::clamp(glm::dot(p - a, d) / length2, 0.0f, 1.0f) : 0.0f;
    return glm::distance(p, a + t * d);
}

// 0 below lo, 1 above hi (lo may be the larger one).
float ramp(float lo, float hi, float v)
{
    const float t = std::clamp((v - lo) / (hi - lo), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Which of the places [x, z] (or [x, z, height] when `heights` is given) of a list.
std::vector<glm::vec2> readPlaces(const Settings& s, const Json& list, const std::string& key, size_t least, std::vector<float>* heights)
{
    if (!list.is_array() || list.size() < least) s.fail("\"" + key + "\" needs " + std::to_string(least) + " or more places");
    std::vector<glm::vec2> points;
    for (const Json& place : list) {
        if (!heights) {
            points.push_back(s.toPlace(place, key));
            continue;
        }
        if (!place.is_array() || place.size() != 3) s.fail("a valley's \"" + key + "\" should be places [x, z, height of its floor] in metres");
        points.push_back(s.toPlace(Json::array({place[0], place[1]}), key));
        heights->push_back(s.toNumber(place[2], key, -20000.0f, 20000.0f));
    }
    return points;
}

// @param heights where a valley's floor goes; null = the line has no heights
LandShape readShape(Settings& s, const Recipe& recipe, std::vector<float>* heights)
{
    LandShape shape;
    const Json *outline = s.find("outline"), *line = s.find("line"), *along = s.find("along"), *at = s.find("at"), *border = s.find("border");
    if ((outline != nullptr) + (line != nullptr) + (along != nullptr) + (at != nullptr) + (border != nullptr) != 1)
        s.fail("needs one shape: \"outline\", \"line\", \"along\", \"at\" or \"border\"");
    if (heights && !line) s.fail("a valley needs a \"line\"");
    if (outline) {
        shape.kind = Kind::Outline;
        shape.points = readPlaces(s, *outline, "outline", 3, nullptr);
    } else if (line || along) {
        shape.kind = Kind::Line;
        if (line) shape.points = readPlaces(s, *line, "line", 2, heights);
        else if (!along->is_string() || along->get<std::string>().empty()) s.fail("\"along\" should be the name of a feature with a line");
        else shape.along = along->get<std::string>(); // (its points: Land::follow)
        s.number("width", shape.width, 1.0f, 50000.0f);
    } else if (at) {
        shape.points = {s.toPlace(*at, "at")};
        const Json* radius = s.find("radius");
        if (!radius) s.fail("\"at\" needs a \"radius\" (m), or [to the east, to the south]");
        if (radius->is_array()) {
            if (radius->size() != 2) s.fail("\"radius\" should be a number or [to the east, to the south]");
            shape.radius = {s.toNumber((*radius)[0], "radius", 1.0f, 50000.0f), s.toNumber((*radius)[1], "radius", 1.0f, 50000.0f)};
        } else {
            shape.radius = glm::vec2(s.toNumber(*radius, "radius", 1.0f, 50000.0f));
        }
    } else {
        shape.kind = Kind::Border;
        s.range("border", shape.border, 0.0f, 0.5f * recipe.size);
    }
    return shape;
}

void checkBiome(const Settings& s, const Recipe& recipe, const std::string& name)
{
    if (name.empty()) return;
    for (const auto& [value, biome] : recipe.biomes)
        if (biome == name) return;
    s.fail("no biome \"" + name + "\" in the recipe's \"biomes\"");
}

LandFeature readFeature(const Json& json, size_t number, const Recipe& recipe, const std::vector<LandFeature>& before)
{
    LandFeature f;
    std::string where = "feature " + std::to_string(number + 1);
    if (json.is_object() && json.contains("name") && json["name"].is_string()) f.name = json["name"].get<std::string>();
    if (f.name.empty()) throw std::runtime_error(where + ": needs a \"name\"");
    where += " (\"" + f.name + "\")";
    Settings s(json, where);
    s.find("name");
    s.text("comment", f.comment);
    if (std::any_of(before.begin(), before.end(), [&](const LandFeature& other) { return other.name == f.name; })) s.fail("another feature has that name");
    std::string type;
    s.text("type", type);
    const auto known = std::find_if(kTypes.begin(), kTypes.end(), [&](const auto& t) { return type == t.first; });
    if (known == kTypes.end()) s.fail(type.empty() ? "needs a \"type\"" : "unknown type \"" + type + "\" (valley, plain, hill, plateau, mountains, lake or area)");
    f.type = known->second;
    f.shape = readShape(s, recipe, f.type == Type::Valley ? &f.floor : nullptr);
    // (Only what the type uses: anything else is an unknown setting.)
    const bool raised = f.type == Type::Hill || f.type == Type::Plateau || f.type == Type::Mountains;
    if (raised) {
        s.number("height", f.height, 0.0f, 10000.0f);
        s.number("uneven", f.uneven, 0.0f, 1.0f);
    }
    if (f.type == Type::Plain) {
        if (!s.find("height")) s.fail("needs a \"height\" (m)");
        s.number("height", f.height, -20000.0f, 20000.0f);
    }
    if (f.type == Type::Mountains) {
        s.number("peaks", f.peaks, 0.0f, 10000.0f);
        s.number("foothills", f.foothills, 0.0f, 5000.0f);
    }
    if (f.type == Type::Lake) {
        if (recipe.seaLevel == kNoSea) s.fail("a lake needs the recipe's \"seaLevel\"");
        s.number("depth", f.depth, 0.1f, 1000.0f);
    }
    if (f.type != Type::Valley && f.type != Type::Area && f.type != Type::Hill) s.number("edge", f.edge, 1.0f, 10000.0f);
    if (f.type != Type::Valley) s.number("ragged", f.ragged, 0.0f, 5000.0f);
    s.text("biome", f.biome);
    checkBiome(s, recipe, f.biome);
    s.number("biomeReach", f.biomeReach, 0.0f, 10000.0f);
    s.finish();
    return f;
}

const Json* readList(Settings& s, const char* key)
{
    const Json* list = s.find(key);
    if (list && !list->is_array()) s.fail(std::string("\"") + key + "\" should be a list");
    return list;
}

} // namespace

float LandShape::distance(glm::vec2 p, float size) const
{
    float t = 0.0f;
    switch (kind) {
    case Kind::Outline: {
        float nearest = std::numeric_limits<float>::max();
        bool inside = false;
        for (size_t i = 0, k = points.size() - 1; i < points.size(); k = i++) {
            const glm::vec2 a = points[i], b = points[k];
            nearest = std::min(nearest, toPiece(p, a, b, t));
            if ((a.y > p.y) != (b.y > p.y) && p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x) inside = !inside;
        }
        return inside ? -nearest : nearest;
    }
    case Kind::Line: {
        float nearest = std::numeric_limits<float>::max();
        for (size_t i = 1; i < points.size(); ++i) nearest = std::min(nearest, toPiece(p, points[i - 1], points[i], t));
        return nearest - 0.5f * width;
    }
    case Kind::Round: {
        // (Exact for a circle, close to its border for an ellipse.)
        const glm::vec2 d = p - points.front();
        const float in = glm::length(d / radius), slope = glm::length(d / (radius * radius));
        return slope > 1e-9f ? in * (in - 1.0f) / slope : -std::min(radius.x, radius.y);
    }
    case Kind::Border: {
        const glm::vec2 u = glm::abs(p) / (0.5f * size);
        const float fromEdge = 0.5f * size * (1.0f - std::pow(std::pow(u.x, 5.0f) + std::pow(u.y, 5.0f), 0.2f));
        // (A band from the edge itself has no outer border.)
        return std::max(fromEdge - border.y, border.x > 0.0f ? border.x - fromEdge : -std::numeric_limits<float>::max());
    }
    }
    return 0.0f;
}

Land Land::parse(const Json& json, const Recipe& recipe)
{
    Settings s(json, "land");
    int format = 0;
    s.whole("version", format, 0, 1000);
    if (format != 1) s.fail("\"version\" should be 1");
    Land land;
    s.text("comment", land.comment);
    if (const Json* ground = s.find("ground")) {
        Settings g(*ground, "ground");
        g.number("height", land.height, -20000.0f, 20000.0f);
        g.number("rise", land.rise, 0.0f, 5000.0f);
        g.number("reach", land.reach, 10.0f, 50000.0f);
        g.text("biome", land.biome);
        checkBiome(g, recipe, land.biome);
        g.finish();
    }
    if (const Json* list = readList(s, "features"))
        for (size_t i = 0; i < list->size(); ++i) land.features.push_back(readFeature((*list)[i], i, recipe, land.features));
    if (const Json* list = readList(s, "regions"))
        for (size_t i = 0; i < list->size(); ++i) {
            Settings one((*list)[i], "region " + std::to_string(i + 1));
            LandRegion region;
            one.text("comment", region.comment);
            one.text("biome", region.biome);
            if (region.biome.empty()) one.fail("needs a \"biome\"");
            checkBiome(one, recipe, region.biome);
            region.shape = readShape(one, recipe, nullptr);
            one.number("ragged", region.ragged, 0.0f, 5000.0f);
            one.finish();
            land.regions.push_back(std::move(region));
        }
    s.finish();
    // Who follows whose line.
    const auto check = [&](const LandShape& shape, const std::string& where) {
        if (shape.along.empty()) return;
        const auto it = std::find_if(land.features.begin(), land.features.end(), [&](const LandFeature& f) { return f.name == shape.along; });
        if (it == land.features.end() || it->shape.kind != Kind::Line || !it->shape.along.empty())
            throw std::runtime_error(where + ": \"along\" should be the name of a feature with a \"line\" of its own, not \"" + shape.along + "\"");
    };
    for (size_t i = 0; i < land.features.size(); ++i) check(land.features[i].shape, "feature " + std::to_string(i + 1) + " (\"" + land.features[i].name + "\")");
    for (size_t i = 0; i < land.regions.size(); ++i) check(land.regions[i].shape, "region " + std::to_string(i + 1));
    land.follow();
    return land;
}

void Land::follow()
{
    const auto take = [&](LandShape& shape) {
        if (shape.along.empty()) return;
        for (const LandFeature& f : features)
            if (f.name == shape.along) shape.points = f.shape.points;
    };
    for (LandFeature& f : features) take(f.shape);
    for (LandRegion& r : regions) take(r.shape);
}

const char* landTypeName(LandFeature::Type type)
{
    for (const auto& [name, t] : kTypes)
        if (t == type) return name;
    return "";
}

std::string Land::text() const
{
    using Out = nlohmann::ordered_json;
    const auto num = [](float v) -> Out {
        const double rounded = std::round(double(v) * 100.0) / 100.0;
        if (rounded == std::floor(rounded)) return int64_t(rounded);
        return rounded;
    };
    const auto place = [&](glm::vec2 p) { return Out::array({num(p.x), num(p.y)}); };
    const auto writeShape = [&](Out& j, const LandShape& s, const std::vector<float>* heights) {
        Out points = Out::array();
        for (size_t i = 0; i < s.points.size(); ++i) {
            points.push_back(place(s.points[i]));
            if (heights) points.back().push_back(num((*heights)[i]));
        }
        switch (s.kind) {
        case Kind::Outline: j["outline"] = std::move(points); break;
        case Kind::Line:
            if (s.along.empty()) j["line"] = std::move(points);
            else j["along"] = s.along;
            j["width"] = num(s.width);
            break;
        case Kind::Round:
            j["at"] = points[0];
            j["radius"] = s.radius.x == s.radius.y ? num(s.radius.x) : place(s.radius);
            break;
        case Kind::Border: j["border"] = place(s.border); break;
        }
    };
    const auto unlessUsual = [&](Out& j, const char* key, float value, float usual) {
        if (value != usual) j[key] = num(value);
    };

    Out ground;
    const Land usual;
    unlessUsual(ground, "height", height, usual.height);
    unlessUsual(ground, "rise", rise, usual.rise);
    unlessUsual(ground, "reach", reach, usual.reach);
    if (!biome.empty()) ground["biome"] = biome;
    std::string out = "{\n  \"version\": 1,\n";
    if (!comment.empty()) out += "  \"comment\": " + Out(comment).dump() + ",\n";
    if (!ground.is_null()) out += "  \"ground\": " + ground.dump() + ",\n";
    const auto list = [&](const char* key, const std::vector<Out>& entries, const char* end) {
        out += std::string("  \"") + key + "\": [";
        for (size_t i = 0; i < entries.size(); ++i) out += (i ? ",\n    " : "\n    ") + entries[i].dump();
        out += (entries.empty() ? "]" : "\n  ]") + std::string(end);
    };
    std::vector<Out> entries;
    for (const LandRegion& r : regions) {
        Out j;
        j["biome"] = r.biome;
        writeShape(j, r.shape, nullptr);
        unlessUsual(j, "ragged", r.ragged, LandRegion().ragged);
        if (!r.comment.empty()) j["comment"] = r.comment;
        entries.push_back(std::move(j));
    }
    list("regions", entries, ",\n");
    entries.clear();
    const LandFeature plain;
    for (const LandFeature& f : features) {
        Out j;
        j["name"] = f.name;
        j["type"] = landTypeName(f.type);
        writeShape(j, f.shape, f.type == Type::Valley ? &f.floor : nullptr);
        const bool raised = f.type == Type::Hill || f.type == Type::Plateau || f.type == Type::Mountains;
        if (raised || f.type == Type::Plain) j["height"] = num(f.height);
        if (f.type == Type::Mountains) {
            unlessUsual(j, "peaks", f.peaks, plain.peaks);
            unlessUsual(j, "foothills", f.foothills, plain.foothills);
        }
        if (f.type == Type::Lake) j["depth"] = num(f.depth);
        if (raised) unlessUsual(j, "uneven", f.uneven, plain.uneven);
        if (f.type != Type::Valley && f.type != Type::Area && f.type != Type::Hill) unlessUsual(j, "edge", f.edge, plain.edge);
        if (f.type != Type::Valley) unlessUsual(j, "ragged", f.ragged, plain.ragged);
        if (!f.biome.empty()) j["biome"] = f.biome;
        unlessUsual(j, "biomeReach", f.biomeReach, plain.biomeReach);
        if (!f.comment.empty()) j["comment"] = f.comment;
        entries.push_back(std::move(j));
    }
    list("features", entries, "\n}\n");
    return out;
}

void Land::save(const std::filesystem::path& file) const
{
    const std::string content = text();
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

Land Land::load(const std::filesystem::path& file, const Recipe& recipe)
{
    std::ifstream in(file, std::ios::binary);
    if (!in) throw std::runtime_error("can't read " + file.string());
    try {
        return parse(Json::parse(in), recipe);
    } catch (const std::exception& e) {
        throw std::runtime_error(file.string() + ": " + e.what());
    }
}

DrawnLand drawLand(const Land& land, const Recipe& recipe, int side)
{
    DrawnLand out;
    out.elevation = Grid<float>(side, recipe.size, land.height);
    Grid<float>& ground = out.elevation;
    const float cell = ground.cell();
    const auto each = [&](const auto& fn) {
        jobs::parallelFor(size_t(side), [&](size_t z) {
            for (int x = 0; x < side; ++x) fn(ground.index(x, int(z)), ground.position(x, int(z)));
        });
    };
    const auto noise = [&](glm::vec2 p, float scale, uint32_t seed) { return fractalNoise(p, {.scale = scale, .octaves = 3, .gain = 0.5f, .warp = 0.0f}, seed, cell); };
    // Distance to a shape's border, which strays.
    const auto distances = [&](const LandShape& shape, float ragged, uint32_t seed) {
        Grid<float> d(side, recipe.size);
        each([&](size_t i, glm::vec2 p) { d[i] = shape.distance(p, recipe.size); });
        if (ragged <= 0.0f) return d;
        if (shape.kind == Kind::Outline) d = blur(d, 1.5f * ragged); // (rounds its corners)
        each([&](size_t i, glm::vec2 p) { d[i] += ragged * noise(p, std::max(8.0f * ragged, 4.0f * cell), seed); });
        return d;
    };

    std::map<const LandFeature*, Grid<float>> away;
    for (const LandFeature& f : land.features) {
        away.emplace(&f, distances(f.shape, f.type == Type::Valley ? 0.0f : f.ragged, layerSeed(recipe.seed, f.name)));
        Grid<float>& area = out.areas.emplace(f.name, Grid<float>(side, recipe.size)).first->second;
        const Grid<float>& d = away.at(&f);
        for (size_t i = 0; i < area.count(); ++i) area[i] = d[i] <= 0.0f ? 1.0f : 0.0f;
    }
    const auto ofType = [&](Type type, const auto& fn) {
        for (const LandFeature& f : land.features)
            if (f.type == type) fn(f, away.at(&f));
    };

    // The ground follows the valleys' floors, the nearest ones most, and rises from them.
    Grid<float> valley(side, recipe.size, std::numeric_limits<float>::max()); // distance to the edge of the nearest floor (m)
    each([&](size_t i, glm::vec2 p) {
        double weight = 0.0, sum = 0.0;
        for (const LandFeature& f : land.features) {
            if (f.type != Type::Valley) continue;
            for (size_t k = 1; k < f.floor.size(); ++k) {
                float t = 0.0f;
                const float d = toPiece(p, f.shape.points[k - 1], f.shape.points[k], t);
                valley[i] = std::min(valley[i], std::max(d - 0.5f * f.shape.width, 0.0f));
                const double w = std::pow(double(d) + 30.0, -4.0);
                weight += w;
                sum += w * double(glm::mix(f.floor[k - 1], f.floor[k], t));
            }
        }
        if (weight > 0.0) ground[i] = float(sum / weight) + land.rise * (0.4f * ramp(0.0f, 0.3f * land.reach, valley[i]) + 0.6f * ramp(0.2f * land.reach, land.reach, valley[i]));
    });
    ofType(Type::Plain, [&](const LandFeature& f, const Grid<float>& d) {
        each([&](size_t i, glm::vec2) { ground[i] = glm::mix(ground[i], f.height, ramp(0.5f * f.edge, -0.5f * f.edge, d[i])); });
    });

    // Hills stand beside each other, not on each other; they leave the valleys open.
    Grid<float> raised(side, recipe.size, 0.0f);
    const auto unevenness = [&](const LandFeature& f, glm::vec2 p) { return 1.0f + 1.5f * f.uneven * noise(p, 700.0f, layerSeed(recipe.seed, f.name) ^ 0x5BD1E995u); };
    const auto open = [&](size_t i) { return ramp(0.0f, 100.0f, valley[i]); };
    ofType(Type::Hill, [&](const LandFeature& f, const Grid<float>& d) {
        const float deepest = std::max(-*std::min_element(d.values().begin(), d.values().end()), cell);
        each([&](size_t i, glm::vec2 p) { raised[i] = std::max(raised[i], f.height * unevenness(f, p) * ramp(0.0f, deepest, -d[i]) * open(i)); });
    });
    ofType(Type::Plateau, [&](const LandFeature& f, const Grid<float>& d) {
        each([&](size_t i, glm::vec2 p) { raised[i] = std::max(raised[i], f.height * unevenness(f, p) * ramp(0.5f * f.edge, -0.5f * f.edge, d[i]) * open(i)); });
    });
    ofType(Type::Mountains, [&](const LandFeature& f, const Grid<float>& d) {
        const uint32_t seed = layerSeed(recipe.seed, f.name);
        each([&](size_t i, glm::vec2 p) {
            const float in = ramp(0.5f * f.edge, -0.5f * f.edge, d[i]);
            const float peaks = f.peaks * std::max(0.0f, 0.4f + 1.1f * noise(p, 1500.0f, seed ^ 0x2545F491u)) * ramp(0.0f, -400.0f, d[i]);
            const float foot = f.foothills * ramp(0.05f, 0.6f, 1.6f * noise(p, 1100.0f, seed ^ 0x9E3779B9u)) * ramp(550.0f, 0.0f, d[i]) * (1.0f - in);
            raised[i] = std::max(raised[i], (f.height * unevenness(f, p) + peaks) * in + foot * open(i));
        });
    });
    for (size_t i = 0; i < ground.count(); ++i) ground[i] += raised[i];
    ofType(Type::Lake, [&](const LandFeature& f, const Grid<float>& d) {
        each([&](size_t i, glm::vec2) { ground[i] = glm::mix(ground[i], recipe.seaLevel - f.depth, ramp(0.5f * f.edge, -0.5f * f.edge, d[i])); });
    });

    if (recipe.biomes.empty()) return out;
    const auto valueOf = [&](const std::string& name) {
        for (const auto& [value, biome] : recipe.biomes)
            if (biome == name) return float(value);
        return float(recipe.biomes.begin()->first);
    };
    out.biomes = Grid<float>(side, recipe.size, valueOf(land.biome));
    for (size_t r = 0; r < land.regions.size(); ++r) {
        const LandRegion& region = land.regions[r];
        const Grid<float> d = distances(region.shape, region.ragged, layerSeed(recipe.seed, "region " + std::to_string(r + 1)));
        for (size_t i = 0; i < d.count(); ++i)
            if (d[i] <= 0.0f) out.biomes[i] = valueOf(region.biome);
    }
    // (Lakes' shores under the hills beside them.)
    for (const Type type : {Type::Valley, Type::Plain, Type::Lake, Type::Area, Type::Hill, Type::Plateau, Type::Mountains})
        ofType(type, [&](const LandFeature& f, const Grid<float>& d) {
            if (f.biome.empty()) return;
            for (size_t i = 0; i < d.count(); ++i)
                if (d[i] <= f.biomeReach) out.biomes[i] = valueOf(f.biome);
        });
    return out;
}

} // namespace ve::worldgen
