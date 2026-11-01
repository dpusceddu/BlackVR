// run-vr.sh's options on BLACK.exe's own command line, for Windows players who start the executable or a shortcut to
// it: each sets the environment switch the VR code reads, unless the environment already has it. Linux takes them
// through run-vr.sh.
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <cstdlib>
#include <cwchar>

namespace {

struct LaunchOption {
    const wchar_t* flag;
    const char* name;
    const char* value;
};

constexpr LaunchOption kOptions[] = {
    {L"--no-vr", "BLACK_VR", "0"},
    {L"--screen", "BLACK_VR_IMMERSIVE", "0"},
    {L"--button-reload", "BLACK_VR_MANUAL_RELOAD", "0"},
    {L"--smooth-turn", "BLACK_VR_TURN", "smooth"},
    {L"--hand-movement", "BLACK_VR_MOVE", "hand"},
    {L"--manual-pump", "BLACK_VR_MANUAL_PUMP", "1"},
    {L"--auto-pump", "BLACK_VR_MANUAL_PUMP", "0"},
    {L"--plane-hud", "BLACK_VR_HUD", "plane"},
};

// before main: the renderer and the VR code read the switches once they start
const bool kApplied = [] {
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    for (int i = 1; i < argc; i++)
        for (const LaunchOption& o : kOptions)
            if (!std::wcscmp(argv[i], o.flag) && !std::getenv(o.name)) _putenv_s(o.name, o.value);
    LocalFree(argv);
    return true;
}();

}  // namespace
#endif
