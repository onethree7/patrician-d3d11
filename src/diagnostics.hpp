#pragma once

#include <string>

// Renderer diagnostics: the log file, startup notices shown to the player, and the fatal-stop message box.
//
// Every call site outside diagnostics.cpp and unimplemented.cpp carries one of these tags, so the whole layer can be
// found, reviewed or removed with `git grep -n "DIAG("`:
//   DIAG(startup)   sgl_InitHardware/sgl_InitScreen failure or warning: logged and shown once to the player
//   DIAG(fallback)  a non-fatal fallback or skipped feature: logged only
//   DIAG(info)      identification that makes a log self-describing (GPU, settings, sizes, assets): logged only
namespace sgl {

// ---- Log file ----------------------------------------------------------------------------------------------------
// Appends one line to patrician-d3d11.log and to the debugger output. The log sits beside the game executable, or in
// %TEMP% when the game folder is not writable. Each process replaces the previous log; its first lines identify the
// renderer module and the game executable. Line breaks in the text become spaces. Thread-safe; never throws.
void log_line(const char* format, ...) noexcept;

// Full path of the log file once it has been opened, otherwise empty.
std::string log_path();

// ---- Startup notices ---------------------------------------------------------------------------------------------
// Log a startup problem and keep the first failure and the first warning of the process for show_startup_notices.
// A failure means the export returns failure; a warning means the renderer runs with a feature missing.
void report_startup_failure(const char* stage, const char* detail) noexcept;
void report_startup_warning(const char* stage, const char* detail) noexcept;

// Shows the kept failure, or else the kept warning, at most once per process each. Exports call this after they
// release their locks, because a message box pumps window messages. Hosts with a standard error handle (tests and
// tools) get the log only.
void show_startup_notices() noexcept;

// ---- Fatal stop --------------------------------------------------------------------------------------------------
// Shows a task-modal error box with the UTF-8 text followed by the log path. Used by sgl::unimplemented.
void show_error(const char* text) noexcept;

}
