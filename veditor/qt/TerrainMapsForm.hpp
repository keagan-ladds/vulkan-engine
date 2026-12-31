#pragma once

// The rows about a terrain's baked maps: the Tools panel and the World Builder have them.

#include "Form.hpp"
#include "Shell.hpp"

namespace veditor {

/// Adds a section with what the maps of the scene's terrain are baked with, how they are, and the button.
void addTerrainMaps(Shell& shell, Form& form);

} // namespace veditor
