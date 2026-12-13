// The recompiled game code is built on the player's PC, so a release carries none of it: xbe_recomp translates each
// xbe of GameInfo::images to C++, clang compiles that and lld links it into <exe>.dll beside the executables, all from
// the compiler folder. The first start does this behind a progress window. Finished objects are kept, so a closed window
// or a crash loses only the files in progress and the next start carries on.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <mutex>
#include <string_view>
#include <thread>

#include <toml++/toml.hpp>

#include <SDL3/SDL.h>

#include "app/app.h"
#include "common/setup_window.h"
#include "core/input.h"
#include "core/log.h"
#include "hook_exports.h"
#include "image_symbols.h"
#include "kernel/disc.h"

namespace dispatch {
bool Load(const std::filesystem::path& dll);  // cpu/dispatch.cpp
}

namespace app {

namespace {

namespace fs = std::filesystem;

// an executable and the xbe recompiled into it, from GameInfo::images, with the config that names that xbe
struct Image {
    std::wstring exe;
    std::string xbe;
    fs::path config;
};

// as CMakePresets.json and CMakeLists.txt compile it for build.bat
constexpr wchar_t kClangFlags[] =
    L"-target x86_64-pc-windows-msvc -fms-compatibility-version=19.40 -std=c++20 -O2 -march=x86-64-v2 "
    L"-fno-strict-aliasing -DNDEBUG -DX86_GAME_CODE -nostdinc -nostdinc++ -w";
constexpr wchar_t kLinkFlags[] = L"/dll /noentry /nodefaultlib /machine:x64 /opt:noicf";
constexpr uint64_t kJobMemory = 512ull << 20;  // a compiler's peak on the biggest file is about half of this
constexpr uint64_t kDiskNeeded = 1ull << 30;    // each image's objects and dll, with room to spare

enum class Stage { Translating, Compiling, Linking, Ready };

// written by the build thread, read by the window
struct Progress {
    std::atomic<Stage> stage{Stage::Translating};
    std::atomic<uint64_t> bytes_done{0};
    std::atomic<uint64_t> bytes_total{0};
    std::atomic<uint32_t> files_done{0};
    std::atomic<uint32_t> files_total{0};
    std::atomic<uint32_t> first_wave{1};  // files compiled before the time left is worth showing
    std::atomic<int64_t> compile_start{0};  // steady clock ms
    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
};

Progress g_progress;
std::wstring g_failure;  // the step that failed, written by the build thread before it ends

int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

fs::path CompilerDir() { return InstallDir() / "compiler"; }

// the config in compiler\config whose [xbe] path is this xbe; an included one has no path
fs::path ConfigFor(const std::string& xbe) {
    std::error_code ec;
    for (auto& e : fs::directory_iterator(CompilerDir() / "config", ec)) {
        try {
            toml::table t = toml::parse_file(e.path().string());
            if (fs::path(t["xbe"]["path"].value_or(std::string())).filename() == xbe) return e.path();
        } catch (const toml::parse_error&) {
        }
    }
    return {};
}

std::vector<Image> Images() {
    std::vector<Image> images;
    for (auto& [xbe, exe] : kGame.images) {
        std::string name = exe;
        images.push_back({std::wstring(name.begin(), name.end()), xbe, ConfigFor(xbe)});
    }
    return images;
}

fs::path AbiStampFile() { return CompilerDir() / "abi.txt"; }

std::string ReadAbiStamp() {
    std::ifstream f(AbiStampFile());
    std::string abi;
    if (!f || !std::getline(f, abi)) return {};
    while (!abi.empty() && (abi.back() == '\r' || abi.back() == '\n' || abi.back() == ' ')) abi.pop_back();
    return abi;
}

std::string PathUtf8(const fs::path& p) {
    std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string FormatFreeSpace(const fs::path& dir) {
    std::error_code ec;
    fs::path p = dir;
    while (!p.empty() && !fs::exists(p, ec) && p.has_parent_path() && p.parent_path() != p) p = p.parent_path();
    ULARGE_INTEGER free{};
    if (!GetDiskFreeSpaceExW(p.c_str(), &free, nullptr, nullptr)) return {};
    char buf[32];
    if (free.QuadPart >= (1ull << 30)) {
        std::snprintf(buf, sizeof(buf), "%.1f GB", double(free.QuadPart) / double(1ull << 30));
    } else {
        std::snprintf(buf, sizeof(buf), "%llu MB", (unsigned long long)(free.QuadPart >> 20));
    }
    return buf;
}

bool HasFreeSpace(const fs::path& dir, uint64_t bytes) {
    std::error_code ec;
    fs::path p = dir;
    while (!p.empty() && !fs::exists(p, ec) && p.has_parent_path() && p.parent_path() != p) p = p.parent_path();
    ULARGE_INTEGER free{};
    return !GetDiskFreeSpaceExW(p.c_str(), &free, nullptr, nullptr) || free.QuadPart >= bytes;
}

// temporary sources and objects during compilation; DLLs and stamps live in ExeDir()
fs::path WorkDir(const Image& image) { return ExeDir() / "work" / image.exe; }
fs::path CodeDll(const Image& image) { return ExeDir() / (image.exe + L".dll"); }
fs::path ReleaseStampFile(const Image& image) { return ExeDir() / (image.exe + L".built.txt"); }
fs::path StampFile(const Image& image) {
    return ReadAbiStamp().empty() ? WorkDir(image) / "built.txt" : ReleaseStampFile(image);
}
std::wstring Quote(const fs::path& path) { return L"\"" + path.wstring() + L"\""; }
fs::path CompileLog() { return ExeDir() / "logs" / "compile.log"; }

// keeps the failed step for the message the player sees; false, to return
bool RecordFailure(const std::wstring& what) {
    g_failure = what;
    LOGE("Game code: %ls", what.c_str());
    return false;
}

// an image to build, with what its finished DLL is stamped with
struct Target {
    const Image* image = nullptr;
    std::vector<uint8_t> xbe;
    std::string stamp;
};

// a DLL serves the compiler/ABI inputs (in releases) or the executable (in dev builds) and the xbe
bool StampFor(const Image& image, const std::vector<uint8_t>& xbe, std::string& stamp) {
    if (std::string abi = ReadAbiStamp(); !abi.empty()) {
        stamp = abi + " " + Sha1(xbe);
        return true;
    }
    WIN32_FILE_ATTRIBUTE_DATA exe{};
    fs::path path = InstallDir() / (image.exe + L".exe");
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &exe)) return false;
    uint64_t size = (uint64_t(exe.nFileSizeHigh) << 32) | exe.nFileSizeLow;
    uint64_t time = (uint64_t(exe.ftLastWriteTime.dwHighDateTime) << 32) | exe.ftLastWriteTime.dwLowDateTime;
    stamp = std::to_string(size) + " " + std::to_string(time) + " " + Sha1(xbe);
    return true;
}

// build.bat's DLL has no stamp: it is current when newer than the executable it was linked against
bool Current(const Target& target) {
    std::error_code ec;
    fs::file_time_type built = fs::last_write_time(CodeDll(*target.image), ec);
    if (ec) return false;
    std::ifstream f(StampFile(*target.image));
    if (!f && !ReadAbiStamp().empty()) f.open(WorkDir(*target.image) / "built.txt");
    if (!f) return ReadAbiStamp().empty() && built > fs::last_write_time(InstallDir() / (target.image->exe + L".exe"), ec);
    std::string line;
    return std::getline(f, line) && line == target.stamp;
}

// an image's xbe from the game in assets: the extracted file, else the mounted disc image
bool ReadXbe(const GameFiles& game, const char* name, std::vector<uint8_t>& out) {
    if (std::string_view(name) == IMAGE_XBE) {
        out = game.xbe;
        return true;
    }
    std::ifstream f(game.dir / name, std::ios::binary);
    if (f) {
        out.assign(std::istreambuf_iterator<char>(f), {});
        return true;
    }
    const kernel::Disc* disc = kernel::MountedDisc();
    return disc && disc->Load(name, out);
}

std::vector<Target> StaleTargets(const GameFiles& game, const std::vector<Image>& images) {
    std::vector<Target> stale;
    for (const Image& image : images) {
        Target target{&image};
        if (!ReadXbe(game, image.xbe.c_str(), target.xbe)) {
            LOGR("Game code: no %s in the game files, %ls is not built", image.xbe.c_str(), image.exe.c_str());
            continue;
        }
        if (!StampFor(image, target.xbe, target.stamp) || Current(target)) continue;
        stale.push_back(std::move(target));
    }
    return stale;
}

// a source to compile and the object it makes
struct Job {
    fs::path source;
    fs::path object;
    uint64_t bytes = 0;
};

uint32_t PartitionCount(const Image& image) {
    try {
        toml::table t = toml::parse_file(image.config.string());
        return uint32_t(t["xbe"]["partitions"].value_or(int64_t(0)));
    } catch (const toml::parse_error&) {
        return 0;
    }
}

// the newest of what every object of an image is built from besides its own source
fs::file_time_type SharedInputsTime(const Image& image) {
    std::error_code ec;
    fs::file_time_type newest = fs::last_write_time(WorkDir(image) / "x86_recomp_shared.h", ec);
    newest = std::max(newest, fs::last_write_time(CompilerDir() / "clang.exe", ec));
    for (auto& e : fs::recursive_directory_iterator(CompilerDir() / "include", ec))
        newest = std::max(newest, e.last_write_time(ec));
    return newest;
}

// the image's sources whose object is missing or older than what it is built from
void AddJobs(const Image& image, std::vector<Job>& jobs) {
    fs::path work = WorkDir(image);
    std::vector<std::string> names{"x86_func_mapping"};
    for (uint32_t i = 0; i < PartitionCount(image); i++) names.push_back("x86_recomp." + std::to_string(i));
    fs::file_time_type shared = SharedInputsTime(image);
    for (const std::string& name : names) {
        Job job{work / (name + ".cpp"), work / (name + ".obj")};
        std::error_code ec;
        job.bytes = fs::file_size(job.source, ec);
        fs::file_time_type built = fs::last_write_time(job.object, ec);
        if (!ec && built > shared && built > fs::last_write_time(job.source, ec)) continue;
        jobs.push_back(std::move(job));
    }
}

// compilers that run at once: one a logical processor, as many as the free memory holds
size_t Slots() {
    MEMORYSTATUSEX mem{sizeof(mem)};
    GlobalMemoryStatusEx(&mem);
    size_t by_memory = size_t(mem.ullAvailPhys / kJobMemory);
    size_t by_cpu = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
    return std::clamp<size_t>(std::min(by_memory, by_cpu), 1, MAXIMUM_WAIT_OBJECTS);
}

// starts and waits on the build's processes; closing the job, or this process ending, ends them all
class Processes {
public:
    Processes() {
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limit, sizeof(limit));
        SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
        DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE;
        DWORD attributes = FILE_ATTRIBUTE_NORMAL;
        log_ = CreateFileW(CompileLog().c_str(), FILE_APPEND_DATA, share, &inherit, CREATE_ALWAYS, attributes, nullptr);
    }
    ~Processes() {
        CloseHandle(job_);
        if (log_ != INVALID_HANDLE_VALUE) CloseHandle(log_);
    }

    // null when it did not start; its output goes to logs\compile.log
    HANDLE Start(std::wstring command, const fs::path& dir) {
        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = log_;
        si.hStdError = log_;
        PROCESS_INFORMATION pi{};
        DWORD flags = CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS;
        if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, TRUE, flags, nullptr, dir.c_str(), &si, &pi)) {
            LOGE("game code: could not start %ls (%lu)", command.c_str(), GetLastError());
            return nullptr;
        }
        AssignProcessToJobObject(job_, pi.hProcess);
        ResumeThread(pi.hThread);
        CloseHandle(pi.hThread);
        return pi.hProcess;
    }

    // closes the process; 0 when it exited cleanly
    static DWORD ExitCode(HANDLE process) {
        DWORD code = 1;
        GetExitCodeProcess(process, &code);
        CloseHandle(process);
        return code;
    }
    static bool Succeeded(HANDLE process) { return ExitCode(process) == 0; }

    // false when cancelled, which ends every process of the build
    bool WaitAll(std::vector<HANDLE>& processes) {
        while (WaitForMultipleObjects(DWORD(processes.size()), processes.data(), TRUE, 250) == WAIT_TIMEOUT)
            if (g_progress.cancel) return Cancel();
        return true;
    }

    bool Cancel() {
        TerminateJobObject(job_, 1);
        return false;
    }

private:
    HANDLE job_ = nullptr;
    HANDLE log_ = INVALID_HANDLE_VALUE;
};

// xbe_recomp writes each image's C++ into its work folder, the images side by side
bool Translate(std::vector<Target>& targets, Processes& run) {
    std::vector<HANDLE> processes;
    for (Target& target : targets) {
        fs::path work = WorkDir(*target.image);
        fs::path xbe = work / target.image->xbe;
        std::ofstream(xbe, std::ios::binary).write(reinterpret_cast<const char*>(target.xbe.data()), target.xbe.size());
        std::wstring command = Quote(CompilerDir() / "xbe_recomp.exe") + L" " + Quote(target.image->config);
        command += L" " + Quote(xbe) + L" " + Quote(work) + L" --xdk " + Quote(CompilerDir() / "xdk");
        HANDLE process = run.Start(command, work);
        if (!process) return RecordFailure(L"xbe_recomp.exe could not be started.");
        processes.push_back(process);
    }
    if (!run.WaitAll(processes)) return false;
    bool ok = true;
    constexpr DWORD kDllNotFound = 0xC0000135;  // STATUS_DLL_NOT_FOUND, the process never started
    const wchar_t* missing_runtime = L"xbe_recomp.exe needs msvcp140.dll and vcruntime140.dll beside it in the compiler folder. Extract the whole release again, then start the game.";
    for (size_t i = 0; i < processes.size(); i++) {
        DWORD code = Processes::ExitCode(processes[i]);
        const std::string& xbe = targets[i].image->xbe;
        if (code == kDllNotFound) ok = RecordFailure(missing_runtime);
        else if (code) ok = RecordFailure(L"Translating " + std::wstring(xbe.begin(), xbe.end()) + L" failed.");
    }
    return ok;
}

std::wstring CompileCommand(const Job& job) {
    fs::path include = CompilerDir() / "include";
    std::wstring command = Quote(CompilerDir() / "clang.exe") + L" " + kClangFlags;
    command += L" -isystem " + Quote(include / "freestanding") + L" -I" + Quote(include) + L" -c ";
    return command + job.source.filename().wstring() + L" -o " + job.object.filename().wstring() + L".tmp";
}

// an object is written beside its final name and moved there once whole
bool FinishJob(const Job& job, HANDLE process) {
    std::wstring name = job.source.parent_path().filename().wstring() + L"\\" + job.source.filename().wstring();
    if (!Processes::Succeeded(process)) return RecordFailure(L"Compiling " + name + L" failed.");
    fs::path temp = job.object;
    temp += ".tmp";
    std::error_code ec;
    fs::rename(temp, job.object, ec);
    if (ec) return RecordFailure(L"Saving the compiled " + name + L" failed.");
    g_progress.bytes_done += job.bytes;
    g_progress.files_done++;
    return true;
}

// the biggest files first, as many at once as Slots allows
bool Compile(std::vector<Job>& jobs, Processes& run) {
    std::sort(jobs.begin(), jobs.end(), [](const Job& a, const Job& b) { return a.bytes > b.bytes; });
    size_t slots = Slots();
    LOGR("Game code: compiling %zu files, %zu at a time", jobs.size(), slots);
    for (const Job& job : jobs) g_progress.bytes_total += job.bytes;
    g_progress.files_total = uint32_t(jobs.size());
    g_progress.first_wave = uint32_t(std::min(slots, jobs.size()));
    g_progress.compile_start = NowMs();
    g_progress.stage = Stage::Compiling;

    std::vector<HANDLE> running;
    std::vector<const Job*> running_jobs;
    size_t next = 0;
    while (next < jobs.size() || !running.empty()) {
        for (; running.size() < slots && next < jobs.size(); next++) {
            HANDLE process = run.Start(CompileCommand(jobs[next]), jobs[next].source.parent_path());
            if (!process) {
                RecordFailure(L"clang.exe could not be started.");
                return run.Cancel();
            }
            running.push_back(process);
            running_jobs.push_back(&jobs[next]);
        }
        DWORD wait = WaitForMultipleObjects(DWORD(running.size()), running.data(), FALSE, 250);
        if (g_progress.cancel) return run.Cancel();
        if (wait == WAIT_TIMEOUT) continue;
        size_t done = wait - WAIT_OBJECT_0;
        if (done >= running.size()) {
            RecordFailure(L"Waiting on the compilers failed.");
            return run.Cancel();
        }
        if (!FinishJob(*running_jobs[done], running[done])) return run.Cancel();
        running.erase(running.begin() + done);
        running_jobs.erase(running_jobs.begin() + done);
    }
    return true;
}

// lld links the objects against the executable's exports into the DLL, then the stamp says what it was built from
bool Link(const Target& target, Processes& run) {
    const Image& image = *target.image;
    fs::path work = WorkDir(image);
    std::wstring command = Quote(CompilerDir() / "lld-link.exe") + L" " + kLinkFlags + L" /def:exports.def";
    command += L" /implib:code.lib /out:" + Quote(CodeDll(image));
    command += L" " + Quote(CompilerDir() / (image.exe + L".lib")) + L" x86_func_mapping.obj";
    for (uint32_t i = 0; i < PartitionCount(image); i++) command += L" x86_recomp." + std::to_wstring(i) + L".obj";
    std::wstring dll = CodeDll(image).filename().wstring();
    std::vector<HANDLE> process{run.Start(command, work)};
    if (!process[0]) return RecordFailure(L"lld-link.exe could not be started.");
    if (!run.WaitAll(process)) return false;
    if (!Processes::Succeeded(process[0])) {
        std::wstring hint = L" If the game is already running, close it, then start it again.";
        return RecordFailure(L"Linking " + dll + L" failed." + hint);
    }
    std::ofstream(StampFile(image)) << target.stamp << "\n";
    if (!ReadAbiStamp().empty()) {
        std::error_code ec;
        fs::remove_all(work, ec);
        fs::remove(work.parent_path(), ec);  // remove empty work/ folder too
    }
    return true;
}

bool Build(std::vector<Target>& targets) {
    Processes run;
    if (!Translate(targets, run)) return false;
    std::vector<Job> jobs;
    for (const Target& target : targets) AddJobs(*target.image, jobs);
    if (!Compile(jobs, run)) return false;
    g_progress.stage = Stage::Linking;
    for (const Target& target : targets)
        if (!Link(target, run)) return false;
    return true;
}

struct BlockerInfo {
    std::string stage;
    std::string body;
    std::wstring message_box;
    bool can_change_folder = false;
};

struct FolderPickState {
    std::mutex lock;
    std::atomic<bool> done{false};
    int status = 0;  // 1 selected, 0 cancelled, -1 error
    std::string path;
    std::string error;
};

void SDLCALL OnFolderPickDone(void* userdata, const char* const* filelist, int) {
    auto* state = static_cast<FolderPickState*>(userdata);
    std::lock_guard guard(state->lock);
    if (!filelist) {
        state->status = -1;
        const char* err = SDL_GetError();
        state->error = err ? err : "unknown error";
    } else if (!filelist[0] || !filelist[0][0]) {
        state->status = 0;
    } else {
        state->status = 1;
        state->path = filelist[0];
    }
    state->done.store(true, std::memory_order_release);
}

int PickFolderDialog(SetupWindow& setup, fs::path& out_path, std::string& error) {
    FolderPickState state;
    SDL_ShowOpenFolderDialog(OnFolderPickDone, &state, setup.NativeWindow(), nullptr, false);
    while (!state.done.load(std::memory_order_acquire)) {
        if (setup.IsOpen()) setup.PumpEvents();
        else if (SDL_WasInit(SDL_INIT_VIDEO)) SDL_PumpEvents();
        SDL_Delay(16);
    }
    std::lock_guard guard(state.lock);
    if (state.status == 1) {
        out_path = fs::path(std::u8string(reinterpret_cast<const char8_t*>(state.path.data()), state.path.size()));
    } else if (state.status < 0) {
        error = state.error;
    }
    return state.status;
}

// what stops a build before it starts, for the player to fix; empty when nothing does
BlockerInfo CheckBlocker(const std::vector<Target>& targets) {
    for (const wchar_t* tool : {L"clang.exe", L"lld-link.exe", L"xbe_recomp.exe"}) {
        std::error_code ec;
        if (!fs::exists(CompilerDir() / tool, ec)) {
            return {{}, {},
                    L"The compiler folder is missing files. Extract the whole release again, then start the game.",
                    false};
        }
    }
    for (const Target& target : targets) {
        if (target.image->config.empty()) {
            return {{}, {},
                    L"The compiler folder is missing files. Extract the whole release again, then start the game.",
                    false};
        }
        std::error_code ec;
        fs::create_directories(WorkDir(*target.image), ec);
        if (ec) {
            return {"FOLDER NOT WRITABLE",
                    "Cannot write game data to:\n" + PathUtf8(ExeDir()) +
                        "\n\nClick CHANGE FOLDER to choose a writable folder for Black VR's data.",
                    L"Cannot write game data to:\n\n" + ExeDir().wstring() +
                        L"\n\nMove the game folder somewhere you can write to, such as Documents.",
                    !DataDirLocked()};
        }
    }
    if (!HasFreeSpace(ExeDir(), kDiskNeeded)) {
        std::string free_str = FormatFreeSpace(ExeDir());
        return {"NOT ENOUGH FREE SPACE",
                "Preparing the game needs 1 GB of free space in:\n" + PathUtf8(ExeDir()) +
                    (free_str.empty() ? "" : " (" + free_str + " free)") +
                    "\n\nFree up space there, or click CHANGE FOLDER to use another drive.",
                L"Preparing the game needs 1 GB of free space in:\n\n" + ExeDir().wstring() +
                    L"\n\nFree up space on that drive, then start the game again.",
                !DataDirLocked()};
    }
    return {};
}

std::string StageText() {
    switch (g_progress.stage.load()) {
        case Stage::Translating:
            return "Translating game code";
        case Stage::Compiling:
            return "Recompiling game code (" +
                   std::to_string(std::min(g_progress.files_done + 1, g_progress.files_total.load())) + " / " +
                   std::to_string(g_progress.files_total) + ")";
        case Stage::Linking:
            return "Linking game code";
        default:
            return "Recompilation complete";
    }
}

// from the rate the files compiled so far went at, once every compiler has finished one
std::string TimeLeftText() {
    if (g_progress.stage != Stage::Compiling) return {};
    uint64_t done = g_progress.bytes_done;
    if (g_progress.files_done < g_progress.first_wave || !done) return "Estimating time remaining";
    double elapsed = double(NowMs() - g_progress.compile_start);
    double left = elapsed * double(g_progress.bytes_total - done) / double(done);
    int minutes = int(left / 60000.0 + 0.5);
    if (minutes < 1) return "Less than a minute remaining";
    return "About " + std::to_string(minutes) + (minutes == 1 ? " minute remaining" : " minutes remaining");
}

float Fraction() {
    switch (g_progress.stage.load()) {
        case Stage::Translating:
            return 0.0f;
        case Stage::Compiling:
            return g_progress.bytes_total ? float(g_progress.bytes_done) / float(g_progress.bytes_total) : 0.0f;
        default:
            return 1.0f;
    }
}

// what the compiler folder holds, shown beside the delete box
uint64_t CompilerBytes() {
    uint64_t bytes = 0;
    std::error_code ec;
    for (auto& e : fs::recursive_directory_iterator(CompilerDir(), ec))
        if (e.is_regular_file(ec)) bytes += e.file_size(ec);
    return bytes;
}

// the game runs from the DLLs alone; a later release brings the compiler again
void DeleteCompiler() {
    std::error_code ec;
    fs::remove_all(CompilerDir(), ec);
    if (ec) LOGE("Game code: deleting the compiler folder failed: %s", ec.message().c_str());
    else LOGR("Game code: compiler folder deleted");
}

// the last lines of logs\compile.log, where a compiler's error is
std::wstring CompileLogTail() {
    constexpr size_t kTailBytes = 1500;
    std::ifstream f(CompileLog(), std::ios::binary | std::ios::ate);
    if (!f) return {};
    std::streamoff size = f.tellg();
    std::streamoff start = size > std::streamoff(kTailBytes) ? size - std::streamoff(kTailBytes) : 0;
    std::string tail(size_t(size - start), '\0');
    f.seekg(start);
    f.read(tail.data(), std::streamsize(tail.size()));
    if (start) tail.erase(0, tail.find('\n') + 1);  // from a whole line
    int length = MultiByteToWideChar(CP_UTF8, 0, tail.data(), int(tail.size()), nullptr, 0);
    std::wstring text(size_t(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, tail.data(), int(tail.size()), text.data(), length);
    return text;
}

void ShowFailure() {
    std::wstring text = L"Recompiling the game failed. " + g_failure;
    if (std::wstring tail = CompileLogTail(); !tail.empty()) text += L"\n\nThe last lines of the log:\n\n" + tail;
    text += L"\n\nThe full details are in logs\\compile.log.";
    MessageBoxW(nullptr, text.c_str(), kGame.title, MB_ICONERROR);
}

// the build on its own thread, the window on this one; false when it failed, the player stopped it, or chose Exit
bool BuildWithWindow(std::vector<Target>& targets) {
    input::Init();
    SetupWindow setup_window;
    bool has_window = setup_window.Open("Black VR");
    while (true) {
        BlockerInfo blocker = CheckBlocker(targets);
        if (blocker.stage.empty() && blocker.message_box.empty()) break;
        if (!blocker.can_change_folder || !has_window) {
            setup_window.Close();
            MessageBoxW(nullptr, blocker.message_box.c_str(), kGame.title, MB_ICONERROR);
            return false;
        }
        std::string note;
        while (true) {
            SetupWindow::PromptOptions opts;
            opts.title = "Black VR";
            opts.stage = blocker.stage;
            opts.body = note.empty() ? blocker.body : (note + "\n\n" + blocker.body);
            opts.primary_label = "CHANGE FOLDER";
            opts.secondary_label = "EXIT";
            if (!setup_window.ShowPrompt(opts)) {
                setup_window.Close();
                return false;
            }
            fs::path picked;
            std::string dlg_err;
            int st = PickFolderDialog(setup_window, picked, dlg_err);
            if (st < 0) {
                note = "Could not open folder picker (" + dlg_err + ").";
                continue;
            }
            if (st == 0) continue;
            fs::path prev_dir = ExeDir();
            fs::path resolved = ResolveDataDirChoice(picked);
            std::string set_err;
            if (!SetDataDir(resolved, set_err)) {
                note = "Could not use selected folder (" + set_err + ").";
                continue;
            }
            std::error_code ec;
            if (prev_dir != resolved && fs::is_regular_file(prev_dir / "saved_iso.txt", ec) &&
                !fs::exists(resolved / "saved_iso.txt", ec)) {
                fs::copy_file(prev_dir / "saved_iso.txt", resolved / "saved_iso.txt", ec);
                fs::remove(prev_dir / "saved_iso.txt", ec);
            }
            break;
        }
    }
    g_progress.stage = Stage::Translating;
    g_progress.bytes_done = 0;
    g_progress.bytes_total = 0;
    g_progress.files_done = 0;
    g_progress.files_total = 0;
    g_progress.cancel = false;
    g_progress.done = false;
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);  // no sleep while it works
    bool ok = false;
    std::thread worker([&] {
        ok = Build(targets);
        if (ok) g_progress.stage = Stage::Ready;
        g_progress.done = true;
    });
    while (!g_progress.done) {
        if (has_window) {
            if (!setup_window.UpdateProgress("Black VR", StageText(), TimeLeftText(), Fraction(),
                                             "This happens once. Closing the window pauses progress.")) {
                const wchar_t* question =
                    L"Stop recompiling the game? What is done so far is kept, and the next start carries on.";
                if (MessageBoxW(nullptr, question, kGame.title, MB_YESNO | MB_ICONQUESTION) == IDYES) {
                    g_progress.cancel = true;
                }
            }
        }
        SDL_Delay(33);
    }
    worker.join();
    SetThreadExecutionState(ES_CONTINUOUS);
    if (!ok) {
        setup_window.Close();
        if (!g_progress.cancel) ShowFailure();
        return false;
    }
    bool start_now = true;
    bool delete_compiler = false;
    if (has_window) {
        uint64_t compiler_mb = CompilerBytes() >> 20;
        setup_window.FlashAttention();
        SetupWindow::PromptOptions opts;
        opts.title = "Black VR";
        opts.stage = "RECOMPILATION COMPLETE";
        opts.body = "Black VR is ready.\n\n"
                    "Click PLAY to launch now (starts in VR if a headset is connected, or on the desktop), "
                    "or EXIT to launch later from your headset.";
        opts.primary_label = "PLAY";
        opts.secondary_label = "EXIT";
        opts.checkbox_label = "Delete compiler files (" + std::to_string(compiler_mb) + " MB)";
        opts.checkbox_value = &delete_compiler;
        start_now = setup_window.ShowPrompt(opts);
        setup_window.Close();
    }
    if (delete_compiler) DeleteCompiler();
    return start_now;
}

}  // namespace

bool PrepareGameCode(const GameFiles& game) {
    // one build at a time: a second copy of the game started meanwhile waits for it, then finds the DLL current
    std::wstring mutex_name = std::wstring(kGame.name) + L"-GameCode";
    HANDLE lock = CreateMutexW(nullptr, FALSE, mutex_name.c_str());
    WaitForSingleObject(lock, INFINITE);
    std::vector<Image> images = Images();
    std::vector<Target> stale = StaleTargets(game, images);
    for (const Target& target : stale) LOGR("Game code: building %ls.dll", target.image->exe.c_str());
    bool built = stale.empty() || BuildWithWindow(stale);
    ReleaseMutex(lock);
    CloseHandle(lock);
    if (!built) return false;
    for (const Image& image : images)
        if (image.xbe == IMAGE_XBE && dispatch::Load(CodeDll(image))) return true;
    // Safety belt: if a cached DLL failed to load after an update, invalidate and recompile once.
    if (stale.empty()) {
        LOGW("Game code: cached DLL failed to load; recompiling");
        std::error_code ec;
        for (const Image& image : images) {
            fs::remove(StampFile(image), ec);
            fs::remove(WorkDir(image) / "built.txt", ec);
            fs::remove(CodeDll(image), ec);
        }
        stale = StaleTargets(game, images);
        if (!stale.empty() && BuildWithWindow(stale)) {
            for (const Image& image : images)
                if (image.xbe == IMAGE_XBE && dispatch::Load(CodeDll(image))) return true;
        }
        return false;
    }
    MessageBoxW(nullptr, L"The game's code could not be loaded, see the log in the logs folder.", kGame.title,
                MB_ICONERROR);
    return false;
}

}  // namespace app
