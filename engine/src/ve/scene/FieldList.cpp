#include "ve/scene/FieldList.hpp"

#include "ve/core/Strings.hpp"

#include <algorithm>
#include <cstdio>
#include <exception>
#include <utility>

namespace ve {

namespace {

char separatorOf(const FieldList& list, const std::string& text)
{
    for (const char c : list.separators)
        if (text.find(c) != std::string::npos) return c;
    return list.separators.empty() ? ';' : list.separators.front();
}

} // namespace

std::optional<FieldRange> FieldRange::parse(const std::string& text)
{
    const size_t dots = text.find("..");
    if (dots == std::string::npos) return std::nullopt;
    const size_t tilde = text.find('~', dots);
    FieldRange r;
    try {
        r.low = std::stof(text.substr(0, dots));
        r.high = std::stof(text.substr(dots + 2, tilde == std::string::npos ? std::string::npos : tilde - dots - 2));
        if (tilde != std::string::npos) r.soft = std::max(std::stof(text.substr(tilde + 1)), 0.0f);
    } catch (const std::exception&) {
        return std::nullopt;
    }
    if (r.high < r.low) std::swap(r.low, r.high);
    return r;
}

std::string FieldRange::text() const
{
    char out[96];
    const int n = std::snprintf(out, sizeof(out), "%.6g..%.6g", double(low), double(high));
    if (soft >= 0.0f) std::snprintf(out + n, sizeof(out) - size_t(n), "~%.6g", double(soft));
    return out;
}

std::vector<FieldItem> splitFieldItems(const FieldList& list, const std::string& text)
{
    std::vector<FieldItem> items;
    for (std::string& part : str::split(text, separatorOf(list, text))) {
        // (A number is after the last ':', as parseNameValues reads it: names may have one.)
        const size_t at = list.value == FieldList::Value::None     ? std::string::npos
                          : list.value == FieldList::Value::Number ? part.rfind(list.between)
                                                                   : part.find(list.between);
        if (at == std::string::npos) items.push_back({std::move(part), {}});
        else items.push_back({str::trim(std::string_view(part).substr(0, at)), str::trim(std::string_view(part).substr(at + 1))});
    }
    return items;
}

std::string joinFieldItems(const FieldList& list, const std::vector<FieldItem>& items, const std::string& like)
{
    const char separator = separatorOf(list, like);
    const std::string between = separator == '|' ? " | " : std::string(1, separator) + " ";
    std::string text;
    for (const FieldItem& i : items) {
        if (i.name.empty()) continue;
        if (!text.empty()) text += between;
        text += i.name;
        if (i.value.empty()) continue;
        text += list.between == '=' ? " = " : std::string(1, list.between);
        text += i.value;
    }
    return text;
}

} // namespace ve
