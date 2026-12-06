#pragma once

#include <string>

namespace sgl {
// Appends one line to the renderer log and to the debugger output. The log is patrician-d3d11.log next to the
// game executable, or in %TEMP% when the game directory is not writable. Each process replaces the previous log;
// the first line identifies the renderer module and the game executable. Thread-safe; never throws.
void log_line(const char* format, ...) noexcept;

// Full path of the log file once it has been opened, otherwise empty.
std::string log_path();

// Shows a task-modal error box with the UTF-8 text followed by the log file path. Never throws.
void show_error(const char* text) noexcept;
}
