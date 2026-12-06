#include "unimplemented.hpp"
#include "diagnostics.hpp"

#include <windows.h>
#include <cstring>
#include <string>

namespace sgl {
// Stops the game at a state the renderer cannot handle: an SGL export or argument it does not implement, or game
// code or data that differs from the verified original. Writes the reason to standard error when the host has one
// (tests compare it), and otherwise shows it together with the log path.
[[noreturn]] void unimplemented(const char* name) noexcept {
    log_line("stopped: %s", name);
    const char prefix[] = "Unimplemented SGL export: ";
    const HANDLE error = GetStdHandle(STD_ERROR_HANDLE);
    DWORD written = 0;
    const bool reported = error != nullptr && error != INVALID_HANDLE_VALUE &&
        WriteFile(error, prefix, sizeof(prefix) - 1, &written, nullptr) &&
        WriteFile(error, name, static_cast<DWORD>(std::strlen(name)), &written, nullptr) &&
        WriteFile(error, "\n", 1, &written, nullptr);
    if (!reported) {
        try {
            show_error((std::string("The renderer stopped the game:\n\n") + name +
                "\n\nPlease include this message and the log file in a bug report.").c_str());
        } catch (...) {
            show_error(name);
        }
    }
    ExitProcess(ERROR_PROC_NOT_FOUND);
}
}
