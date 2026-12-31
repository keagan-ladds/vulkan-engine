#pragma once

// The rows that make a big world stream: which objects, from how far.

#include "Form.hpp"
#include "Shell.hpp"

#include <cstdint>
#include <map>
#include <string>

namespace veditor {

/// What the user chose so far; the form may be filled again in between.
struct StreamingChoice {
    std::map<uint64_t, bool> ticked; ///< Objects whose tick was changed, by id.
    float loadDistance = 250.0f;     ///< Metres.
};

/// Adds a section with how the open scene streams and the objects that could.
/// @param choice what is ticked and typed; must outlive the form
void addStreaming(Shell& shell, Form& form, StreamingChoice& choice);

/// Changes whenever addStreaming() would show other rows.
std::string streamingRows(Shell& shell);

} // namespace veditor
