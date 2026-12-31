#include "ve/scene/FieldList.hpp"

#include "ve/core/Strings.hpp"

namespace ve {

namespace {

char separatorOf(const FieldList& list, const std::string& text)
{
    for (const char c : list.separators)
        if (text.find(c) != std::string::npos) return c;
    return list.separators.empty() ? ';' : list.separators.front();
}

} // namespace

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
