#pragma once

#include <windows.h>

namespace sgl {

// The import address table slot through which module calls function from library, or null when the module does not
// import that function by name. Library names compare case-insensitively.
void** find_import_slot(HMODULE module, const char* library, const char* function) noexcept;

// Stores value in an import slot; false when the page protection cannot be changed.
bool write_import_slot(void** slot, void* value) noexcept;

}
