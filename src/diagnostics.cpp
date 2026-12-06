#include "diagnostics.hpp"

#include <windows.h>
#include <array>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

// ---- Log file ----------------------------------------------------------------------------------------------------

namespace {
constexpr wchar_t log_name[] = L"patrician-d3d11.log";
constexpr unsigned max_lines = 2000;

SRWLOCK lock = SRWLOCK_INIT;
HANDLE file = INVALID_HANDLE_VALUE;
bool open_attempted = false;
unsigned lines = 0;
// Static buffers: logging can run deep in game callbacks, so keep large paths off the stack.
std::array<wchar_t, 32768> file_path{};
std::array<wchar_t, 32768> scratch_path{};
std::array<char, 3 * 32768> utf8_path{};

const char* to_utf8(const wchar_t* text) noexcept {
    if (!WideCharToMultiByte(CP_UTF8, 0, text, -1, utf8_path.data(), static_cast<int>(utf8_path.size()),
            nullptr, nullptr)) utf8_path[0] = '\0';
    return utf8_path.data();
}

void write_text(const char* text) noexcept {
    DWORD written = 0;
    WriteFile(file, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
}

std::uint32_t link_time(HMODULE module) noexcept {
    const auto* base = reinterpret_cast<const std::uint8_t*>(module);
    if (!base) return 0;
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    return nt->Signature == IMAGE_NT_SIGNATURE ? nt->FileHeader.TimeDateStamp : 0;
}

void write_module(const char* label, HMODULE module) noexcept {
    const DWORD length = GetModuleFileNameW(module, scratch_path.data(), static_cast<DWORD>(scratch_path.size()));
    if (!length || length == scratch_path.size()) scratch_path[0] = L'\0';
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    const unsigned long long size = scratch_path[0] &&
        GetFileAttributesExW(scratch_path.data(), GetFileExInfoStandard, &attributes) ?
        (static_cast<unsigned long long>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow : 0;
    char line[160];
    std::snprintf(line, sizeof(line), "%s: ", label);
    write_text(line);
    write_text(scratch_path[0] ? to_utf8(scratch_path.data()) : "(unknown path)");
    std::snprintf(line, sizeof(line), " (%llu bytes, link time 0x%08lx)\r\n", size,
        static_cast<unsigned long>(link_time(module)));
    write_text(line);
}

HANDLE create_log(const wchar_t* path) noexcept {
    return CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

// The game directory is preferred so that the log sits beside high_res.ini; installs under Program Files are
// often not writable, so %TEMP% is the fallback.
bool place_log(const wchar_t* directory_path, DWORD length) noexcept {
    constexpr std::size_t name_length = sizeof(log_name) / sizeof(log_name[0]);
    if (!length || length + name_length + 1 > file_path.size()) return false;
    std::memcpy(file_path.data(), directory_path, length * sizeof(wchar_t));
    if (file_path[length - 1] != L'\\' && file_path[length - 1] != L'/') file_path[length++] = L'\\';
    std::memcpy(file_path.data() + length, log_name, sizeof(log_name));
    file = create_log(file_path.data());
    return file != INVALID_HANDLE_VALUE;
}

void open_log() noexcept {
    open_attempted = true;
    DWORD length = GetModuleFileNameW(nullptr, scratch_path.data(), static_cast<DWORD>(scratch_path.size()));
    if (length && length < scratch_path.size()) {
        while (length && scratch_path[length - 1] != L'\\' && scratch_path[length - 1] != L'/') --length;
        if (!place_log(scratch_path.data(), length)) length = 0;
    } else {
        length = 0;
    }
    if (!length) {
        length = GetTempPathW(static_cast<DWORD>(scratch_path.size()), scratch_path.data());
        if (length >= scratch_path.size() || !place_log(scratch_path.data(), length)) {
            file_path[0] = L'\0';
            return;
        }
    }
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char line[160];
    std::snprintf(line, sizeof(line), "Patrician III D3D11 renderer log, %04u-%02u-%02u, process %lu\r\n",
        now.wYear, now.wMonth, now.wDay, static_cast<unsigned long>(GetCurrentProcessId()));
    write_text(line);
    HMODULE renderer = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&open_log), &renderer);
    write_module("renderer", renderer);
    write_module("game", GetModuleHandleW(nullptr));
}
}

void sgl::log_line(const char* format, ...) noexcept {
    char text[1024];
    va_list arguments;
    va_start(arguments, format);
    const int written = std::vsnprintf(text, sizeof(text), format, arguments);
    va_end(arguments);
    if (written < 0) std::snprintf(text, sizeof(text), "(unformattable log line: %s)", format);
    std::size_t length = std::strlen(text);
    while (length && (text[length - 1] == '\n' || text[length - 1] == '\r')) text[--length] = '\0';
    // One log line per call: details written for a message box may contain line breaks.
    for (std::size_t i = 0; i < length; ++i) if (text[i] == '\n' || text[i] == '\r') text[i] = ' ';

    OutputDebugStringA("Patrician III D3D11: ");
    OutputDebugStringA(text);
    OutputDebugStringA("\n");

    AcquireSRWLockExclusive(&lock);
    if (!open_attempted) open_log();
    if (file != INVALID_HANDLE_VALUE && lines <= max_lines) {
        SYSTEMTIME now{};
        GetLocalTime(&now);
        char stamp[32];
        std::snprintf(stamp, sizeof(stamp), "[%02u:%02u:%02u.%03u] ", now.wHour, now.wMinute, now.wSecond,
            now.wMilliseconds);
        write_text(stamp);
        write_text(++lines > max_lines ? "Log line limit reached; later lines go to the debugger output only." : text);
        write_text("\r\n");
    }
    ReleaseSRWLockExclusive(&lock);
}

std::string sgl::log_path() {
    char copy[1024];
    AcquireSRWLockExclusive(&lock);
    std::snprintf(copy, sizeof(copy), "%s", file != INVALID_HANDLE_VALUE ? to_utf8(file_path.data()) : "");
    ReleaseSRWLockExclusive(&lock);
    return copy;
}

// ---- Message boxes -----------------------------------------------------------------------------------------------

namespace {
// Text and the log path in a task-modal box. UTF-8 is converted so that non-ASCII game paths display correctly.
void message_box(const char* text, UINT icon) noexcept {
    const UINT style = MB_OK | icon | MB_TASKMODAL | MB_TOPMOST;
    try {
        const std::string log = sgl::log_path();
        const std::string message = std::string(text) + "\n\nLog file: " +
            (log.empty() ? std::string("(could not be created)") : log);
        std::wstring wide(message.size() + 1, L'\0');
        const int length = MultiByteToWideChar(CP_UTF8, 0, message.c_str(), -1, wide.data(),
            static_cast<int>(wide.size()));
        if (length) {
            MessageBoxW(nullptr, wide.c_str(), L"Patrician III renderer", style);
            return;
        }
    } catch (...) {
    }
    MessageBoxA(nullptr, text, "Patrician III renderer", style);
}

bool has_standard_error() noexcept {
    const HANDLE error = GetStdHandle(STD_ERROR_HANDLE);
    return error != nullptr && error != INVALID_HANDLE_VALUE;
}
}

void sgl::show_error(const char* text) noexcept {
    message_box(text, MB_ICONERROR);
}

// ---- Startup notices ---------------------------------------------------------------------------------------------

namespace {
struct StartupNotice {
    std::string text;
    bool shown = false;
};
// Game thread only: sgl_InitHardware and sgl_InitScreen run there.
StartupNotice startup_failure;
StartupNotice startup_warning;

void keep_notice(StartupNotice& notice, const char* stage, const char* detail) noexcept {
    if (!notice.text.empty() || notice.shown) return;
    try { notice.text = std::string(stage) + ":\n" + detail; }
    catch (...) { }
}

void show_notice(StartupNotice& notice, const char* heading, const char* footer, UINT icon) noexcept {
    if (notice.text.empty() || notice.shown) return;
    notice.shown = true;
    try {
        message_box((std::string(heading) + "\n\n" + notice.text + "\n\n" + footer).c_str(), icon);
    } catch (...) {
        message_box(heading, icon);
    }
}
}

void sgl::report_startup_failure(const char* stage, const char* detail) noexcept {
    if (!detail || !*detail) detail = "(no detail)";
    log_line("startup failed: %s: %s", stage, detail);
    keep_notice(startup_failure, stage, detail);
}

void sgl::report_startup_warning(const char* stage, const char* detail) noexcept {
    if (!detail || !*detail) detail = "(no detail)";
    log_line("startup warning: %s: %s", stage, detail);
    keep_notice(startup_warning, stage, detail);
}

void sgl::show_startup_notices() noexcept {
    if (has_standard_error()) return;
    if (!startup_failure.text.empty()) {
        // The game follows a failed export with its own "graphics resolution (800x600x16) could not be initialized"
        // message, which names neither the renderer nor the cause.
        show_notice(startup_failure, "The Patrician III renderer could not start.",
            "If the game then reports that a graphics resolution could not be initialized, that message follows "
            "from this one.", MB_ICONERROR);
        return;
    }
    show_notice(startup_warning, "The Patrician III renderer started with a problem.",
        "The game continues without the affected feature.", MB_ICONWARNING);
}
