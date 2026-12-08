// In-process loader for Wine and Proton.
//
// Built as dinput8.dll and placed beside LEGOStarWarsSaga.exe. With a native,builtin DLL
// override for dinput8 the game loads this file instead of Wine's own dinput8.dll, and this
// file forwards every call to the real one. A background thread then waits for the game's
// renderer and enables TCS-Split-Prototype.dll from inside the game process. Nothing here
// uses OpenProcess, ReadProcessMemory or CreateRemoteThread, which Enable-Split.exe needs.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <cwchar>
#include <string>

namespace {
constexpr wchar_t game_name[] = L"LEGOStarWarsSaga.exe";
constexpr wchar_t mod_name[] = L"TCS-Split-Prototype.dll";
constexpr wchar_t log_name[] = L"TCS-Split-Prototype.log";
constexpr uintptr_t image_base = 0x400000;
// Same globals that Enable-Split.exe reads before it injects the mod. These are the Steam build's
// addresses. The GOG executable keeps its zero-initialised data 0x20 bytes higher.
constexpr uintptr_t game_window_address = 0x924864;
constexpr uintptr_t game_device_address = 0x29765cc;
constexpr uintptr_t gog_data_shift = 0x20;
// The push of the DirectInput keyboard's address at 0x6da108 tells the two layouts apart.
constexpr uintptr_t layout_probe = 0x6da109;
constexpr uintptr_t steam_keyboard = 0x29765a4;
constexpr DWORD poll_ms = 250;
constexpr ULONGLONG report_after_ms = 15'000;
constexpr ULONGLONG report_every_ms = 60'000;
constexpr ULONGLONG give_up_after_ms = 15 * 60'000;

using ModExport = DWORD (WINAPI *)(void*);

char module_anchor = 0;

template<class Fn> Fn lookup(HMODULE module, const char* name) {
    return reinterpret_cast<Fn>(reinterpret_cast<uintptr_t>(GetProcAddress(module, name)));
}

// Folder that holds this DLL, with a trailing backslash. Empty if it cannot be found.
std::wstring module_folder() {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&module_anchor), &self)) return {};
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(self, path, MAX_PATH);
    if (!length || length >= MAX_PATH) return {};
    const wchar_t* slash = std::wcsrchr(path, L'\\');
    return slash ? std::wstring(path, static_cast<size_t>(slash - path) + 1) : std::wstring();
}

// The log goes beside the DLLs, which is easy to find from Linux. The Windows temp folder is
// the fallback when the game folder cannot be written.
void log(const char* message) {
    HANDLE file = INVALID_HANDLE_VALUE;
    const std::wstring folder = module_folder();
    if (!folder.empty()) {
        const std::wstring path = folder + log_name;
        file = CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    }
    if (file == INVALID_HANDLE_VALUE) {
        wchar_t temp[MAX_PATH];
        const DWORD length = GetTempPathW(MAX_PATH, temp);
        if (!length || length + 32 >= MAX_PATH) return;
        std::wcscat(temp, log_name);
        file = CreateFileW(temp, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return;
    }
    // Several processes can load this DLL, so every line says which one wrote it.
    char line[512];
    const int size = std::snprintf(line, sizeof(line), "[%lu] %s\r\n", GetCurrentProcessId(), message);
    DWORD written;
    if (size > 0) WriteFile(file, line, static_cast<DWORD>(std::min<size_t>(static_cast<size_t>(size), sizeof(line) - 1)),
                            &written, nullptr);
    CloseHandle(file);
}

HMODULE real_dinput8() {
    static HMODULE real = nullptr;
    if (real) return real;
    wchar_t path[MAX_PATH];
    const UINT length = GetSystemDirectoryW(path, MAX_PATH);
    if (!length || length + 16 >= MAX_PATH) return nullptr;
    std::wcscat(path, L"\\dinput8.dll");
    real = LoadLibraryW(path);
    return real;
}

bool running_in_game() {
    wchar_t path[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, path, MAX_PATH);
    if (!length || length >= MAX_PATH) return false;
    const wchar_t* name = std::wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    return _wcsicmp(name, game_name) == 0
        && reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) == image_base;
}

// Reads one pointer-sized value from the game's memory, if that memory is mapped.
bool read_word(uintptr_t address, uintptr_t& value) {
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(reinterpret_cast<const void*>(address), &info, sizeof(info))
        || info.State != MEM_COMMIT || (info.Protect & (PAGE_NOACCESS | PAGE_GUARD))
        || address + sizeof(value) > reinterpret_cast<uintptr_t>(info.BaseAddress) + info.RegionSize) return false;
    value = *reinterpret_cast<const volatile uintptr_t*>(address);
    return true;
}

// Reads the game's code to see which data layout it has. False until the code is readable and
// recognised (a Steam executable only shows its real code once its protection has unpacked it).
bool detect_shift(uintptr_t& shift) {
    uintptr_t keyboard = 0;
    if (!read_word(layout_probe, keyboard)) return false;
    if (keyboard == steam_keyboard) {
        shift = 0;
        return true;
    }
    if (keyboard == steam_keyboard + gog_data_shift) {
        shift = gog_data_shift;
        return true;
    }
    return false;
}

bool renderer_ready(uintptr_t shift) {
    uintptr_t window = 0, device = 0;
    if (!read_word(game_window_address + shift, window) || !read_word(game_device_address + shift, device)
        || !window || !device) return false;
    const HWND handle = reinterpret_cast<HWND>(window);
    DWORD window_process = 0;
    return IsWindow(handle) && GetWindowThreadProcessId(handle, &window_process)
        && window_process == GetCurrentProcessId() && IsWindowVisible(handle)
        && SendMessageTimeoutW(handle, WM_NULL, 0, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 250, nullptr) != 0;
}

BOOL CALLBACK log_process_window(HWND window, LPARAM listed) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (process != GetCurrentProcessId()) return TRUE;
    int& count = *reinterpret_cast<int*>(listed);
    if (++count > 8) return TRUE;
    wchar_t window_class[64] = L"", title[64] = L"";
    GetClassNameW(window, window_class, 64);
    GetWindowTextW(window, title, 64);
    RECT rect{};
    GetWindowRect(window, &rect);
    char message[320];
    std::snprintf(message, sizeof(message), "  window 0x%08x class=\"%ls\" title=\"%ls\" visible=%d size=%ldx%ld",
                  static_cast<unsigned>(reinterpret_cast<uintptr_t>(window)), window_class, title,
                  static_cast<int>(IsWindowVisible(window) != FALSE), rect.right - rect.left, rect.bottom - rect.top);
    log(message);
    return TRUE;
}

// Says which part of the renderer check fails, so a log from a stuck start-up is conclusive.
void report_renderer(uintptr_t shift, bool layout_known, ModExport check, bool first) {
    uintptr_t window = 0, device = 0;
    const bool window_readable = read_word(game_window_address + shift, window);
    const bool device_readable = read_word(game_device_address + shift, device);
    const HWND handle = reinterpret_cast<HWND>(window);
    const bool valid = window && IsWindow(handle);
    DWORD window_process = 0;
    const bool ours = valid && GetWindowThreadProcessId(handle, &window_process)
        && window_process == GetCurrentProcessId();
    const bool visible = valid && IsWindowVisible(handle);
    char message[256];
    std::snprintf(message, sizeof(message), "Data layout: %s.",
                  !layout_known ? "not recognised yet" : shift ? "GOG (+0x20)" : "Steam");
    log(message);
    std::snprintf(message, sizeof(message),
                  "Renderer not ready: window=0x%08x (readable %d, valid %d, ours %d, visible %d), "
                  "device=0x%08x (readable %d).",
                  static_cast<unsigned>(window), static_cast<int>(window_readable), static_cast<int>(valid),
                  static_cast<int>(ours), static_cast<int>(visible),
                  static_cast<unsigned>(device), static_cast<int>(device_readable));
    log(message);
    std::snprintf(message, sizeof(message), "Modules: d3d9.dll %s, dinput8.dll %s. Windows owned by this process:",
                  GetModuleHandleW(L"d3d9.dll") ? "loaded" : "not loaded",
                  GetModuleHandleW(L"dinput8.dll") ? "loaded" : "not loaded");
    log(message);
    int listed = 0;
    EnumWindows(log_process_window, reinterpret_cast<LPARAM>(&listed));
    if (listed == 0) log("  none");
    if (first && check) {
        log(check(nullptr) == 1 ? "Code check: this executable matches the supported layout."
                                : "Code check: this executable does not match. See the Mismatch lines above.");
    }
}

DWORD WINAPI bootstrap(void*) {
    log("dinput8 proxy loaded. Waiting for the game's renderer.");
    const std::wstring folder = module_folder();
    if (folder.empty()) {
        log("Could not find the folder that holds dinput8.dll.");
        return 0;
    }

    HMODULE mod = nullptr;
    ModExport enable = nullptr, check = nullptr;
    uintptr_t shift = 0;
    bool layout_known = false;
    const ULONGLONG start = GetTickCount64();
    ULONGLONG next_report = report_after_ms;
    bool first_report = true;
    for (;;) {
        layout_known = detect_shift(shift);
        // The mod works out the layout when it loads, so load it once the game's code is readable.
        if (layout_known && !mod) {
            const std::wstring mod_path = folder + mod_name;
            mod = LoadLibraryW(mod_path.c_str());
            if (!mod) {
                char message[128];
                std::snprintf(message, sizeof(message),
                              "Could not load TCS-Split-Prototype.dll (Windows error %lu). Keep it beside dinput8.dll.",
                              GetLastError());
                log(message);
                return 0;
            }
            enable = lookup<ModExport>(mod, "EnableSplit");
            check = lookup<ModExport>(mod, "CheckGameCode");
            if (!enable) {
                log("TCS-Split-Prototype.dll has no EnableSplit export. Use the DLL from the same build.");
                return 0;
            }
            log(shift ? "Loaded TCS-Split-Prototype.dll (GOG data layout)." : "Loaded TCS-Split-Prototype.dll (Steam data layout).");
        }
        if (layout_known && renderer_ready(shift)) break;

        const ULONGLONG waited = GetTickCount64() - start;
        if (waited >= give_up_after_ms) {
            log("Gave up waiting for the renderer.");
            return 0;
        }
        if (waited >= next_report) {
            report_renderer(shift, layout_known, check, first_report);
            first_report = false;
            next_report += report_every_ms;
        }
        Sleep(poll_ms);
    }

    log("Renderer ready. Enabling split-screen.");
    log(enable(nullptr) == 1 ? "Split-screen enabled. Join with Player 2 using the game's normal co-op control."
                             : "Could not enable split-screen. The lines above say why.");
    return 0;
}
}

extern "C" {
__declspec(dllexport) HRESULT WINAPI DirectInput8Create(HINSTANCE instance, DWORD version, const void* iid,
                                                        void** object, void* outer) {
    using Fn = HRESULT (WINAPI *)(HINSTANCE, DWORD, const void*, void**, void*);
    const HMODULE real = real_dinput8();
    const auto create = real ? lookup<Fn>(real, "DirectInput8Create") : nullptr;
    return create ? create(instance, version, iid, object, outer) : E_FAIL;
}

__declspec(dllexport) HRESULT WINAPI DllCanUnloadNow() {
    using Fn = HRESULT (WINAPI *)();
    const HMODULE real = real_dinput8();
    const auto call = real ? lookup<Fn>(real, "DllCanUnloadNow") : nullptr;
    return call ? call() : S_FALSE;
}

__declspec(dllexport) HRESULT WINAPI DllGetClassObject(const void* clsid, const void* iid, void** object) {
    using Fn = HRESULT (WINAPI *)(const void*, const void*, void**);
    const HMODULE real = real_dinput8();
    const auto call = real ? lookup<Fn>(real, "DllGetClassObject") : nullptr;
    return call ? call(clsid, iid, object) : E_FAIL;
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
        if (running_in_game()) {
            HANDLE thread = CreateThread(nullptr, 0, bootstrap, nullptr, 0, nullptr);
            if (thread) CloseHandle(thread);
        }
    }
    return TRUE;
}
}
