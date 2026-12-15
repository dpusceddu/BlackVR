// The recompiled game code on Linux, as game_code.cpp builds it on Windows: xbe_recomp from the compiler folder translates
// the xbe to C++, the bundled multicall llvm (or the player's clang and ld.lld in a dev build) compiles and links it
// into <image>.so beside the executable, behind a setup window. A build from source makes the shared object itself
// (cmake/XbeRecomp.cmake), so only a release's first start recompiles. Finished objects are kept, so a closed window or
// a crash loses only the files in progress.
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string_view>
#include <thread>

#include <toml++/toml.hpp>

#include <SDL3/SDL.h>

#include "app/app.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/disc.h"
#ifdef __ANDROID__
#include "vr/quest_screen.h"
#else
#include "common/setup_window.h"
#endif

namespace dispatch {
bool Load(const std::filesystem::path& so);  // cpu/dispatch.cpp
}

namespace app {

namespace {

namespace fs = std::filesystem;

// an image and the xbe recompiled into it, from GameInfo::images, with the config that names that xbe
struct Image {
    std::string name;
    std::string xbe;
    fs::path config;
};

// as cmake/XbeRecomp.cmake compiles the game code for a build from source
#ifdef __ANDROID__
constexpr const char* kClangFlags[] = {"-target",          "aarch64-linux-android34",
                                       "-std=c++20",       "-O2",
                                       "-march=armv8.2-a", "-fPIC",
                                       "-fno-strict-aliasing",
                                       "-fno-builtin-sin", "-fno-builtin-cos",
                                       "-fno-builtin-sinf","-fno-builtin-cosf",
                                       "-DNDEBUG",         "-DX86_GAME_CODE",
                                       "-nostdinc",        "-nostdinc++",
                                       "-w"};
constexpr uint64_t kJobMemory = 384ull << 20;   // measured clang RSS is ~100 MB; safe on 6-8 GB headsets
constexpr uint64_t kDiskNeeded = 600ull << 20;  // work dir is deleted right after linking on Quest
#elif defined(__aarch64__)
constexpr const char* kClangFlags[] = {"-std=c++20",       "-O2",
                                       "-march=armv8.2-a", "-fPIC",
                                       "-fno-strict-aliasing",
                                       "-fno-builtin-sin", "-fno-builtin-cos",
                                       "-fno-builtin-sinf","-fno-builtin-cosf",
                                       "-DNDEBUG",         "-DX86_GAME_CODE",
                                       "-nostdinc",        "-nostdinc++",
                                       "-w"};
constexpr uint64_t kJobMemory = 512ull << 20;  // a compiler's peak on the biggest file is about half of this
constexpr uint64_t kDiskNeeded = 1ull << 30;    // the image's sources, objects and shared object, with room to spare
#else
constexpr const char* kClangFlags[] = {"-std=c++20", "-O2", "-march=x86-64-v2", "-fPIC", "-fno-strict-aliasing",
                                       "-DNDEBUG", "-DX86_GAME_CODE", "-nostdinc", "-nostdinc++", "-w"};
constexpr uint64_t kJobMemory = 512ull << 20;  // a compiler's peak on the biggest file is about half of this
constexpr uint64_t kDiskNeeded = 1ull << 30;    // the image's sources, objects and shared object, with room to spare
#endif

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
std::string g_failure;  // the step that failed, written by the build thread before it ends

int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

#ifdef __ANDROID__
fs::path NativeLibDir() {
    const char* p = std::getenv("BLACK_NATIVE_LIB_DIR");
    return p && *p ? fs::path(p) : fs::path{};
}
fs::path InternalDir() {
    if (const char* p = std::getenv("BLACK_INTERNAL_DIR"); p && *p) return fs::path(p);
    const char* p = SDL_GetAndroidInternalStoragePath();
    return p && *p ? fs::path(p) : ExeDir();
}
fs::path CacheDir() {
    if (const char* p = std::getenv("BLACK_CACHE_DIR"); p && *p) return fs::path(p);
    return InternalDir() / "cache";
}
fs::path CompilerDir() { return InternalDir() / "compiler"; }
fs::path RecompTool() { return NativeLibDir() / "libxbe_recomp.so"; }
bool IsMulticallLlvm() {
    std::error_code ec;
    return fs::is_regular_file(NativeLibDir() / "libllvm_tool.so", ec);
}
fs::path Clang() {
    std::error_code ec;
    fs::path multi = NativeLibDir() / "libllvm_tool.so";
    if (fs::is_regular_file(multi, ec)) return multi;
    fs::path single = NativeLibDir() / "libclang_tool.so";
    return fs::is_regular_file(single, ec) ? single : fs::path{};
}
fs::path Lld() {
    std::error_code ec;
    fs::path multi = NativeLibDir() / "libllvm_tool.so";
    if (fs::is_regular_file(multi, ec)) return multi;
    fs::path single = NativeLibDir() / "liblld_tool.so";
    return fs::is_regular_file(single, ec) ? single : fs::path{};
}
fs::path SelfExe() { return NativeLibDir() / "libmain.so"; }
#else
fs::path SelfExe() {
    std::error_code ec;
    return fs::read_symlink("/proc/self/exe", ec);
}
fs::path CompilerDir() {
    // Bundled compiler files live beside the actual binary (e.g. inside an AppImage mount), even when writable
    // user data (ExeDir()) is redirected to XDG data home.
    if (fs::path self = SelfExe(); !self.empty()) {
        std::error_code ec;
        fs::path beside = self.parent_path() / "compiler";
        if (fs::is_directory(beside, ec)) return beside;
    }
    return ExeDir() / "compiler";
}
fs::path RecompTool() { return CompilerDir() / "xbe_recomp"; }

// a program on PATH, as the shell finds it; empty when there is none
fs::path FindTool(std::string_view name) {
    const char* path = std::getenv("PATH");
    std::string_view dirs = path ? path : "/usr/local/bin:/usr/bin:/bin";
    while (!dirs.empty()) {
        size_t end = std::min(dirs.find(':'), dirs.size());
        fs::path tool = fs::path(dirs.substr(0, end)) / name;
        if (end) {
            std::error_code ec;
            if (fs::is_regular_file(tool, ec) && access(tool.c_str(), X_OK) == 0) return tool;
        }
        dirs.remove_prefix(std::min(end + 1, dirs.size()));
    }
    return {};
}
fs::path BundledLlvm() {
    std::error_code ec;
    fs::path p = CompilerDir() / "llvm";
    return fs::is_regular_file(p, ec) && access(p.c_str(), X_OK) == 0 ? p : fs::path{};
}
bool IsMulticallLlvm() { return !BundledLlvm().empty(); }
fs::path Clang() {
    if (fs::path multi = BundledLlvm(); !multi.empty()) return multi;
    return FindTool("clang");
}
fs::path Lld() {
    if (fs::path multi = BundledLlvm(); !multi.empty()) return multi;
    return FindTool("ld.lld");
}
#endif

// the config in compiler/config whose [xbe] path is this xbe; an included one has no path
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
    for (auto& [xbe, name] : kGame.images) images.push_back({name, xbe, ConfigFor(xbe)});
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

#ifdef __ANDROID__
fs::path WorkBase() { return CacheDir() / "work"; }
fs::path WorkDir(const Image& image) { return WorkBase() / image.name; }
fs::path CodeSo(const Image&) { return InternalDir() / "libblack_code.so"; }
fs::path StampFile(const Image& image) { return InternalDir() / (image.name + ".built.txt"); }
#else
fs::path WorkBase() {
    // When running from a read-only bundle (AppImage), keep build intermediates under writable ExeDir().
    return CompilerDir().parent_path() == ExeDir() ? CompilerDir() / "work" : ExeDir() / "work";
}
fs::path WorkDir(const Image& image) { return WorkBase() / image.name; }
fs::path CodeSo(const Image& image) { return ExeDir() / (image.name + ".so"); }
fs::path ReleaseStampFile(const Image& image) { return ExeDir() / (image.name + ".built.txt"); }
fs::path StampFile(const Image& image) {
    return ReadAbiStamp().empty() ? WorkDir(image) / "built.txt" : ReleaseStampFile(image);
}
#endif
fs::path HookedHeader(const Image& image) { return CompilerDir() / (image.name + ".hooked.h"); }
fs::path CompileLog() { return ExeDir() / "logs" / "compile.log"; }

// keeps the failed step for the message the player sees; false, to return
bool RecordFailure(const std::string& what) {
    g_failure = what;
    LOGE("Game code: %s", what.c_str());
    return false;
}

// an image to build, with what its finished shared object is stamped with
struct Target {
    const Image* image = nullptr;
    std::vector<uint8_t> xbe;
    std::string stamp;
};

// a shared object serves the compiler/ABI inputs (in releases) or the executable (in dev builds) and the xbe
bool StampFor(const std::vector<uint8_t>& xbe, std::string& stamp) {
    if (std::string abi = ReadAbiStamp(); !abi.empty()) {
        stamp = abi + " " + Sha1(xbe);
        return true;
    }
    struct stat exe {};
    fs::path self = SelfExe();
    if (self.empty() || stat(self.c_str(), &exe)) return false;
    uint64_t time = uint64_t(exe.st_mtim.tv_sec) * 1000000000ull + uint64_t(exe.st_mtim.tv_nsec);
    stamp = std::to_string(uint64_t(exe.st_size)) + " " + std::to_string(time) + " " + Sha1(xbe);
    return true;
}

// a build from source has no stamp: its shared object is current when newer than the executable
bool Current(const Target& target) {
    std::error_code ec;
    fs::file_time_type built = fs::last_write_time(CodeSo(*target.image), ec);
    if (ec) return false;
    std::ifstream f(StampFile(*target.image));
#ifdef __ANDROID__
    if (!f) return false;
#else
    if (!f && !ReadAbiStamp().empty()) f.open(WorkDir(*target.image) / "built.txt");
    if (!f) return ReadAbiStamp().empty() && built > fs::last_write_time(SelfExe(), ec);
#endif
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
            LOGR("Game code: no %s in the game files, %s is not built", image.xbe.c_str(), image.name.c_str());
            continue;
        }
        if (!StampFor(target.xbe, target.stamp) || Current(target)) continue;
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
    newest = std::max(newest, fs::last_write_time(Clang(), ec));
    newest = std::max(newest, fs::last_write_time(HookedHeader(image), ec));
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
        Job job{work / (name + ".cpp"), work / (name + ".o")};
        std::error_code ec;
        job.bytes = fs::file_size(job.source, ec);
        fs::file_time_type built = fs::last_write_time(job.object, ec);
        if (!ec && built > shared && built > fs::last_write_time(job.source, ec)) continue;
        jobs.push_back(std::move(job));
    }
}

// the memory the kernel reckons is free without swapping
uint64_t AvailableMemory() {
    std::ifstream f("/proc/meminfo");
    std::string key;
    uint64_t kib = 0;
    std::string unit;
    while (f >> key >> kib >> unit)
        if (key == "MemAvailable:") return kib << 10;
    return uint64_t(sysconf(_SC_AVPHYS_PAGES)) * uint64_t(sysconf(_SC_PAGESIZE));
}

// compilers that run at once: one a processor this process may use, as many as the free memory holds
size_t Slots() {
    cpu_set_t set;
    size_t by_cpu = sched_getaffinity(0, sizeof(set), &set) == 0 ? size_t(CPU_COUNT(&set)) : 1;
    size_t by_memory = size_t(AvailableMemory() / kJobMemory);
#ifdef __ANDROID__
    return std::clamp<size_t>(std::min(by_memory, by_cpu), 1, 6);
#else
    return std::clamp<size_t>(std::min(by_memory, by_cpu), 1, 64);
#endif
}

// starts and waits on the build's processes; each ends with the thread that started it, so with the game
class Processes {
public:
    Processes() { log_ = open(CompileLog().c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644); }
    ~Processes() {
        Cancel();
        if (log_ >= 0) close(log_);
    }

    // -1 when it did not start; its output goes to logs/compile.log
    pid_t Start(const fs::path& exe, const std::vector<std::string>& command, const fs::path& dir) {
        std::vector<char*> argv;
        for (const std::string& arg : command) argv.push_back(const_cast<char*>(arg.c_str()));
        argv.push_back(nullptr);
        std::string prog = exe.string();
        std::string where = dir.string();
        pid_t pid = fork();
        if (pid == 0) {
            // only calls that are safe between fork and exec
            prctl(PR_SET_PDEATHSIG, SIGKILL);
#ifndef __ANDROID__
            setpriority(PRIO_PROCESS, 0, 10);
#endif
            if (log_ >= 0) {
                dup2(log_, STDOUT_FILENO);
                dup2(log_, STDERR_FILENO);
            }
            if (chdir(where.c_str()) == 0) execv(prog.c_str(), argv.data());
            _exit(127);
        }
        if (pid < 0) {
            LOGE("game code: could not start %s (%s)", prog.c_str(), std::strerror(errno));
            return -1;
        }
        running_.push_back(pid);
        return pid;
    }
    pid_t Start(const std::vector<std::string>& command, const fs::path& dir) { return Start(command[0], command, dir); }

    // the process's exit code once it has ended (127 when it could not be run, 128 and up for a signal), else -1
    int Poll(pid_t pid) {
        int status = 0;
        if (waitpid(pid, &status, WNOHANG) != pid) return -1;
        running_.erase(std::remove(running_.begin(), running_.end(), pid), running_.end());
        if (WIFEXITED(status)) return WEXITSTATUS(status);
        return 128 + (WIFSIGNALED(status) ? WTERMSIG(status) : 0);
    }

    // every process's exit code, or false when cancelled, which ends them all
    bool WaitAll(const std::vector<pid_t>& processes, std::vector<int>& codes) {
        codes.assign(processes.size(), -1);
        for (;;) {
            bool all = true;
            for (size_t i = 0; i < processes.size(); i++) {
                if (codes[i] < 0) codes[i] = Poll(processes[i]);
                all &= codes[i] >= 0;
            }
            if (all) return true;
            if (g_progress.cancel) return Cancel();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    }

    bool Cancel() {
        for (pid_t pid : running_) kill(pid, SIGKILL);
        for (pid_t pid : running_) waitpid(pid, nullptr, 0);
        running_.clear();
        return false;
    }

private:
    int log_ = -1;
    std::vector<pid_t> running_;
};

// xbe_recomp writes each image's C++ into its work folder, the images side by side
bool Translate(std::vector<Target>& targets, Processes& run) {
    std::vector<pid_t> processes;
    for (Target& target : targets) {
        fs::path work = WorkDir(*target.image);
        fs::path xbe = work / target.image->xbe;
        std::ofstream(xbe, std::ios::binary).write(reinterpret_cast<const char*>(target.xbe.data()), target.xbe.size());
        pid_t process = run.Start({RecompTool().string(), target.image->config.string(),
                                   xbe.string(), work.string(), "--xdk", (CompilerDir() / "xdk").string()},
                                  work);
        if (process < 0) return RecordFailure("xbe_recomp could not be started.");
        processes.push_back(process);
    }
    std::vector<int> codes;
    if (!run.WaitAll(processes, codes)) return false;
    bool ok = true;
    for (size_t i = 0; i < processes.size(); i++)
        if (codes[i]) ok = RecordFailure("Translating " + targets[i].image->xbe + " failed.");
    return ok;
}

std::vector<std::string> CompileCommand(const Job& job, const Image& image) {
    fs::path include = CompilerDir() / "include";
    std::vector<std::string> command{Clang().string()};
    if (IsMulticallLlvm()) command.push_back("clang");
    command.insert(command.end(), std::begin(kClangFlags), std::end(kClangFlags));
    command.insert(command.end(), {"-isystem", (include / "freestanding").string(), "-I", include.string(), "-include",
                                   HookedHeader(image).string(), "-c", job.source.filename().string(), "-o",
                                   job.object.filename().string() + ".tmp"});
    return command;
}

// an object is written beside its final name and moved there once whole
bool FinishJob(const Job& job, int code) {
    std::string name = job.source.parent_path().filename().string() + "/" + job.source.filename().string();
#ifdef __ANDROID__
    if (code) return RecordFailure("Recompiling " + name + " failed.");
#else
    if (code) return RecordFailure("Compiling " + name + " failed.");
#endif
    fs::path temp = job.object;
    temp += ".tmp";
    std::error_code ec;
    fs::rename(temp, job.object, ec);
    if (ec) return RecordFailure("Saving the compiled " + name + " failed.");
    g_progress.bytes_done += job.bytes;
    g_progress.files_done++;
    return true;
}

// the biggest files first, as many at once as Slots allows
bool Compile(std::vector<std::pair<Job, const Image*>>& jobs, Processes& run) {
    std::sort(jobs.begin(), jobs.end(), [](const auto& a, const auto& b) { return a.first.bytes > b.first.bytes; });
    size_t slots = Slots();
#ifdef __ANDROID__
    std::string cpuset;
    std::getline(std::ifstream("/proc/self/cpuset"), cpuset);
    LOGR("Game code: compiling %zu files, %zu at a time (cpuset=%s, avail=%llu MB)", jobs.size(), slots,
         cpuset.c_str(), static_cast<unsigned long long>(AvailableMemory() >> 20));
#else
    LOGR("Game code: compiling %zu files, %zu at a time", jobs.size(), slots);
#endif
    for (const auto& job : jobs) g_progress.bytes_total += job.first.bytes;
    g_progress.files_total = uint32_t(jobs.size());
    g_progress.first_wave = uint32_t(std::min(slots, jobs.size()));
    g_progress.compile_start = NowMs();
    g_progress.stage = Stage::Compiling;

    std::vector<std::pair<pid_t, const Job*>> running;
    size_t next = 0;
    while (next < jobs.size() || !running.empty()) {
        for (; running.size() < slots && next < jobs.size(); next++) {
            const Job& job = jobs[next].first;
            pid_t process = run.Start(Clang(), CompileCommand(job, *jobs[next].second), job.source.parent_path());
            if (process < 0) {
                RecordFailure("clang could not be started.");
                return run.Cancel();
            }
            running.push_back({process, &job});
        }
        bool finished = false;
        for (size_t i = 0; i < running.size(); i++) {
            int code = run.Poll(running[i].first);
            if (code < 0) continue;
            if (!FinishJob(*running[i].second, code)) return run.Cancel();
            running.erase(running.begin() + i);
            finished = true;
            break;
        }
        if (g_progress.cancel) return run.Cancel();
        if (!finished) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return true;
}

// ld.lld links the objects into the shared object, its own calls bound to its own bodies, then the stamp says what it
// was built from; it is written beside its final name, so a running copy of the game keeps the one it has
bool Link(const Target& target, Processes& run) {
    const Image& image = *target.image;
    fs::path work = WorkDir(image);
    fs::path so = CodeSo(image);
    fs::path temp = so;
    temp += ".tmp";
#ifdef __ANDROID__
    std::vector<std::string> command{Lld().string()};
    if (IsMulticallLlvm()) command.push_back("ld.lld");
    command.insert(command.end(),
                   {"-shared", "-Bsymbolic-functions", "--eh-frame-hdr", "--hash-style=both",
                    "-S", "-soname", "libblack_code.so", "-o", temp.string(), "x86_func_mapping.o"});
    for (uint32_t i = 0; i < PartitionCount(image); i++) command.push_back("x86_recomp." + std::to_string(i) + ".o");
    command.push_back((NativeLibDir() / "libmain.so").string());
    fs::path syslib = CompilerDir() / "syslib";
    for (const char* lib : {"libm.so", "libdl.so", "libc.so"}) {
        std::error_code ec;
        fs::path stub = syslib / lib;
        command.push_back(fs::is_regular_file(stub, ec) ? stub.string() : (fs::path("/system/lib64") / lib).string());
    }
    pid_t process = run.Start(Lld(), command, work);
#else
    std::vector<std::string> command{Lld().string()};
    if (IsMulticallLlvm()) command.push_back("ld.lld");
    command.insert(command.end(), {"-shared", "-Bsymbolic-functions", "--eh-frame-hdr", "--hash-style=both", "-o",
                                   temp.string(), "x86_func_mapping.o"});
    for (uint32_t i = 0; i < PartitionCount(image); i++) command.push_back("x86_recomp." + std::to_string(i) + ".o");
    pid_t process = run.Start(Lld(), command, work);
#endif
    if (process < 0) return RecordFailure("ld.lld could not be started.");
    std::vector<int> codes;
    if (!run.WaitAll({process}, codes)) return false;
    if (codes[0]) return RecordFailure("Linking " + so.filename().string() + " failed.");
    std::error_code ec;
    fs::rename(temp, so, ec);
    if (ec) return RecordFailure("Saving " + so.filename().string() + " failed.");
    std::ofstream(StampFile(image)) << target.stamp << "\n";
#ifdef __ANDROID__
    // Reclaim temporary C++ sources and object files on Quest storage once linked.
    fs::remove_all(work, ec);
#else
    if (CompilerDir().parent_path() != ExeDir()) fs::remove_all(work, ec);
#endif
    return true;
}

bool Build(std::vector<Target>& targets) {
    Processes run;
    if (!Translate(targets, run)) return false;
    std::vector<std::pair<Job, const Image*>> jobs;
    for (const Target& target : targets) {
        std::vector<Job> image_jobs;
        AddJobs(*target.image, image_jobs);
        for (Job& job : image_jobs) jobs.push_back({std::move(job), target.image});
    }
    if (!Compile(jobs, run)) return false;
    g_progress.stage = Stage::Linking;
    for (const Target& target : targets)
        if (!Link(target, run)) return false;
    return true;
}

#ifdef __ANDROID__
// what stops a build before it starts, for the player to fix; empty when nothing does
std::string Blocker(const std::vector<Target>& targets) {
    const char* missing = "The compiler folder is missing files. Extract the whole release again, then start the game.";
    std::error_code ec;
    if (!fs::exists(RecompTool(), ec)) return missing;
    if (Clang().empty() || Lld().empty())
        return "This Quest APK does not include the on-device compiler. Copy a prebuilt libblack_code.so into "
               "Android/data/org.blackvr.game/files/ or install the full Quest release APK.";
    for (const Target& target : targets) {
        if (target.image->config.empty() || !fs::exists(HookedHeader(*target.image), ec)) return missing;
        fs::create_directories(WorkDir(*target.image), ec);
        if (ec) return "The game's folder cannot be written to. Move it somewhere you can write to, such as your home folder.";
    }
    struct statvfs disk {};
    fs::path disk_path = CacheDir();
    if (statvfs(disk_path.c_str(), &disk) == 0 && uint64_t(disk.f_bavail) * disk.f_frsize < kDiskNeeded)
        return "Recompiling the game needs free space on storage.";
    return {};
}
#else
struct BlockerInfo {
    std::string stage;
    std::string body;
    std::string message;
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

std::string PathUtf8(const fs::path& p) {
    std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

std::string FormatFreeSpace(const fs::path& dir) {
    struct statvfs disk {};
    std::error_code ec;
    fs::path probe = dir;
    while (!probe.empty() && !fs::exists(probe, ec) && probe.has_parent_path() && probe.parent_path() != probe) {
        probe = probe.parent_path();
    }
    if (statvfs(probe.c_str(), &disk) != 0) return {};
    uint64_t avail = uint64_t(disk.f_bavail) * disk.f_frsize;
    char buf[32];
    if (avail >= (1ull << 30)) {
        std::snprintf(buf, sizeof(buf), "%.1f GB", double(avail) / double(1ull << 30));
    } else {
        std::snprintf(buf, sizeof(buf), "%llu MB", (unsigned long long)(avail >> 20));
    }
    return buf;
}

// what stops a build before it starts, for the player to fix; empty when nothing does
BlockerInfo CheckBlocker(const std::vector<Target>& targets) {
    const char* missing = "The compiler folder is missing files. Extract the whole release again, then start the game.";
    std::error_code ec;
    if (!fs::exists(RecompTool(), ec)) return {{}, {}, missing, false};
    if (Clang().empty() || Lld().empty()) {
        return {{}, {},
                "The first start recompiles the game's code for your PC with clang and lld. Install them, then start the "
                "game again:\n\n"
                "  Fedora:          sudo dnf install clang lld\n"
                "  Ubuntu, Debian:  sudo apt install clang lld\n"
                "  Arch:            sudo pacman -S clang lld",
                false};
    }
    for (const Target& target : targets) {
        if (target.image->config.empty() || !fs::exists(HookedHeader(*target.image), ec)) return {{}, {}, missing, false};
        fs::create_directories(WorkDir(*target.image), ec);
        if (ec) {
            return {"FOLDER NOT WRITABLE",
                    "Cannot write game data to:\n" + PathUtf8(ExeDir()) +
                        "\n\nClick CHANGE FOLDER to choose a writable folder for Black VR's data.",
                    "Cannot write game data to:\n\n" + PathUtf8(ExeDir()) +
                        "\n\nMove the game folder somewhere you can write to, such as your home folder.",
                    !DataDirLocked()};
        }
    }
    struct statvfs disk {};
    fs::path disk_path = WorkBase();
    if (statvfs(disk_path.c_str(), &disk) == 0 && uint64_t(disk.f_bavail) * disk.f_frsize < kDiskNeeded) {
        std::string free_str = FormatFreeSpace(disk_path);
        return {"NOT ENOUGH FREE SPACE",
                "Preparing the game needs 1 GB of free space in:\n" + PathUtf8(ExeDir()) +
                    (free_str.empty() ? "" : " (" + free_str + " free)") +
                    "\n\nFree up space there, or click CHANGE FOLDER to use another drive.",
                "Preparing the game needs 1 GB of free space in:\n\n" + PathUtf8(ExeDir()) +
                    "\n\nFree up space on that drive, then start the game again.",
                !DataDirLocked()};
    }
    return {};
}
#endif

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

#ifndef __ANDROID__
uint64_t CompilerBytes() {
    uint64_t bytes = 0;
    std::error_code ec;
    for (auto& e : fs::recursive_directory_iterator(CompilerDir(), ec))
        if (e.is_regular_file(ec)) bytes += e.file_size(ec);
    return bytes;
}

void DeleteCompiler() {
    std::error_code ec;
    fs::remove_all(CompilerDir(), ec);
    if (ec) LOGE("Game code: deleting the compiler folder failed: %s", ec.message().c_str());
    else LOGR("Game code: compiler folder deleted");
}

void InstallDesktopLauncher(const std::string& appimage_path) {
    if (appimage_path.empty()) return;
    const char* xdg = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    fs::path data_home;
    if (xdg && *xdg) data_home = xdg;
    else if (home && *home) data_home = fs::path(home) / ".local/share";
    else return;

    std::error_code ec;
    fs::path apps_dir = data_home / "applications";
    fs::path icons_dir = data_home / "icons/hicolor/512x512/apps";
    fs::create_directories(apps_dir, ec);
    fs::create_directories(icons_dir, ec);

    if (const char* appdir = std::getenv("APPDIR"); appdir && *appdir) {
        fs::path src_icon = fs::path(appdir) / "black-vr.png";
        if (fs::is_regular_file(src_icon, ec)) {
            fs::copy_file(src_icon, icons_dir / "black-vr.png", fs::copy_options::overwrite_existing, ec);
        }
    }

    std::string escaped;
    escaped.reserve(appimage_path.size() + 8);
    for (char c : appimage_path) {
        if (c == '\\' || c == '"' || c == '$' || c == '`') escaped.push_back('\\');
        escaped.push_back(c);
    }

    fs::path desktop = apps_dir / "black-vr.desktop";
    {
        std::ofstream out(desktop, std::ios::trunc);
        if (!out) {
            LOGW("Launcher: could not write %s", desktop.c_str());
            return;
        }
        out << "[Desktop Entry]\n"
               "# Managed by Black VR\n"
               "Type=Application\n"
               "Name=Black VR\n"
               "Comment=Black (2006 Xbox) in VR\n"
               "Exec=\"" << escaped << "\"\n"
               "Icon=black-vr\n"
               "StartupWMClass=black-vr\n"
               "Categories=Game;ActionGame;X-WiVRn-VR;\n"
               "Terminal=false\n";
    }
    LOGR("Launcher: installed %s -> %s", desktop.c_str(), appimage_path.c_str());

    if (pid_t pid = fork(); pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execlp("update-desktop-database", "update-desktop-database", apps_dir.c_str(), static_cast<char*>(nullptr));
        _exit(0);
    } else if (pid > 0) {
        int status = 0;
        waitpid(pid, &status, 0);
    }
}

bool ConfirmCancel(SDL_Window* parent) {
    static constexpr SDL_MessageBoxButtonData kButtons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Continue"},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 1, "Stop"},
    };
    SDL_MessageBoxData data{};
    data.flags = SDL_MESSAGEBOX_WARNING;
    data.window = parent;
    data.title = "Black VR";
    data.message = "Stop recompiling the game? What is done so far is kept, and the next start carries on.";
    data.numbuttons = 2;
    data.buttons = kButtons;
    int button_id = 0;
    return SDL_ShowMessageBox(&data, &button_id) && button_id == 1;
}
#endif

// the last lines of logs/compile.log, where a compiler's error is
std::string CompileLogTail() {
    constexpr size_t kTailBytes = 1500;
    std::ifstream f(CompileLog(), std::ios::binary | std::ios::ate);
    if (!f) return {};
    std::streamoff size = f.tellg();
    std::streamoff start = size > std::streamoff(kTailBytes) ? size - std::streamoff(kTailBytes) : 0;
    std::string tail(size_t(size - start), '\0');
    f.seekg(start);
    f.read(tail.data(), std::streamsize(tail.size()));
    if (start) tail.erase(0, tail.find('\n') + 1);  // from a whole line
    return tail;
}

// in the log too, for a player who started the game from the headset and can't see the desktop
void ShowMessage(const std::string& text) {
    LOGE("Game code: %s", text.c_str());
#ifdef __ANDROID__
    vr::ShowQuestMessage("Black VR", text);
    return;
#endif
    std::string title = Utf8(kGame.title);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), text.c_str(), nullptr);
}

void ShowFailure() {
#ifdef __ANDROID__
    std::string text = "Recompiling the game failed. " + g_failure;
#else
    std::string text = "Preparing the game failed. " + g_failure;
#endif
    if (std::string tail = CompileLogTail(); !tail.empty()) text += "\n\nThe last lines of the log:\n\n" + tail;
    text += "\n\nThe full details are in logs/compile.log.";
    ShowMessage(text);
}

// the build on its own thread, the window on this one; false when it failed or the player closed the window
bool BuildWithWindow(std::vector<Target>& targets) {
    std::string title = "Black VR";
#ifdef __ANDROID__
    if (std::string blocker = Blocker(targets); !blocker.empty()) {
        ShowMessage(blocker);
        return false;
    }
    bool setup_2d = vr::QuestSetupActive();
    vr::QuestScreen vr_screen;
    bool vr_open = !setup_2d && vr_screen.Open();
#else
    SetupWindow setup_window;
    bool has_window = setup_window.Open(title);
    while (true) {
        BlockerInfo blocker = CheckBlocker(targets);
        if (blocker.stage.empty() && blocker.message.empty()) break;
        if (!blocker.can_change_folder || !has_window) {
            setup_window.Close();
            ShowMessage(blocker.message);
            return false;
        }
        std::string note;
        while (true) {
            SetupWindow::PromptOptions opts;
            opts.title = title;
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
#endif
    g_progress.stage = Stage::Translating;
    g_progress.bytes_done = 0;
    g_progress.bytes_total = 0;
    g_progress.files_done = 0;
    g_progress.files_total = 0;
    g_progress.cancel = false;
    g_progress.done = false;
    bool ok = false;
    std::thread worker([&] {
        ok = Build(targets);
        if (ok) g_progress.stage = Stage::Ready;
        g_progress.done = true;
    });
    uint32_t last_logged = ~0u;
    std::string last_stage;
    int last_pct = -2;
    while (!g_progress.done) {
#ifdef __ANDROID__
        if (!setup_2d) {
            SDL_Event e;
            while (SDL_PollEvent(&e))
                if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) g_progress.cancel = true;
        }
        uint32_t done_files = g_progress.files_done.load();
        std::string stage = StageText();
        float frac = Fraction();
        if (g_progress.stage == Stage::Compiling && done_files != last_logged) {
            last_logged = done_files;
            LOGR("Game code: %s", stage.c_str());
        }
        if (setup_2d) {
            if (vr::QuestSetupCancelled()) g_progress.cancel = true;
            else {
                int pct = frac >= 0.0f ? int(std::round(std::clamp(frac, 0.0f, 1.0f) * 200.0f)) : -1;
                if (stage != last_stage || pct != last_pct) {
                    last_stage = stage;
                    last_pct = pct;
                    vr::QuestSetupUpdate(title, stage, {}, frac,
                                         "This happens once. Please wait for recompilation to finish.");
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        } else if (vr_open) {
            if (vr_screen.QuitRequested()) g_progress.cancel = true;
            else vr_screen.Present(title, stage, {}, frac,
                                   "This happens once. Please wait for recompilation to finish.");
        } else {
            SDL_Delay(33);
        }
#else
        (void)last_logged;
        if (has_window) {
            if (!setup_window.UpdateProgress(title, StageText(), TimeLeftText(), Fraction(),
                                             "This happens once. Closing the window pauses progress.")) {
                if (ConfirmCancel(setup_window.NativeWindow())) g_progress.cancel = true;
            }
        } else {
            SDL_Event e;
            while (SDL_PollEvent(&e))
                if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) g_progress.cancel = true;
        }
        SDL_Delay(33);
#endif
    }
    worker.join();
#ifdef __ANDROID__
    if (vr_open) vr_screen.Close();
    if (!ok && !g_progress.cancel) ShowFailure();
    return ok;
#else
    if (!ok) {
        setup_window.Close();
        if (!g_progress.cancel) ShowFailure();
        return false;
    }
    bool start_now = true;
    bool delete_compiler = false;
    bool offer_delete = !BundledLlvm().empty() && access(CompilerDir().c_str(), W_OK) == 0;
    const char* appimage_env = std::getenv("APPIMAGE");
    std::string appimage_path = appimage_env && *appimage_env ? std::string(appimage_env) : std::string();
    bool add_launcher = !offer_delete && !appimage_path.empty();
    if (has_window) {
        uint64_t compiler_mb = offer_delete ? (CompilerBytes() >> 20) : 0;
        setup_window.FlashAttention();
        SetupWindow::PromptOptions opts;
        opts.title = title;
        opts.stage = "RECOMPILATION COMPLETE";
        opts.body = "Black VR is ready.\n\n"
                    "Click PLAY to launch now (starts in VR if a headset is connected, or on the desktop), "
                    "or EXIT to launch later from your headset.";
        opts.primary_label = "PLAY";
        opts.secondary_label = "EXIT";
        if (offer_delete && compiler_mb > 0) {
            opts.checkbox_label = "Delete compiler files (" + std::to_string(compiler_mb) + " MB)";
            opts.checkbox_value = &delete_compiler;
        } else if (!appimage_path.empty()) {
            opts.checkbox_label = "Add to app menu and WiVRn launcher";
            opts.checkbox_value = &add_launcher;
        }
        start_now = setup_window.ShowPrompt(opts);
        setup_window.Close();
    }
    if (delete_compiler) DeleteCompiler();
    if (add_launcher && !appimage_path.empty()) InstallDesktopLauncher(appimage_path);
    return start_now;
#endif
}

#ifdef __ANDROID__
// Tier 2: load a PC-prebuilt libblack_code.so placed in external storage (copied to executable internal storage).
bool TryLoadExternalPrebuilt() {
    std::error_code ec;
    fs::path ext;
    for (fs::path candidate : {ExeDir() / "libblack_code.so", ExeDir() / "assets" / "libblack_code.so"}) {
        if (fs::is_regular_file(candidate, ec)) {
            ext = candidate;
            break;
        }
    }
    if (ext.empty()) return false;
    struct stat st {};
    if (stat(ext.c_str(), &st)) return false;
    std::string ext_stamp = std::to_string(uint64_t(st.st_size)) + " " +
                            std::to_string(uint64_t(st.st_mtim.tv_sec) * 1000000000ull + uint64_t(st.st_mtim.tv_nsec));
    fs::path internal = InternalDir() / "libblack_code.so";
    fs::path stamp_path = InternalDir() / "external_so.stamp";
    bool need_copy = !fs::is_regular_file(internal, ec);
    if (!need_copy) {
        std::ifstream f(stamp_path);
        std::string line;
        need_copy = !(std::getline(f, line) && line == ext_stamp);
    }
    if (need_copy) {
        fs::path tmp = internal;
        tmp += ".tmp";
        if (!fs::copy_file(ext, tmp, fs::copy_options::overwrite_existing, ec)) {
            LOGW("Game code: could not copy prebuilt %s (%s)", ext.c_str(), ec.message().c_str());
            return false;
        }
        fs::rename(tmp, internal, ec);
        if (ec) {
            LOGW("Game code: could not move prebuilt %s (%s)", internal.c_str(), ec.message().c_str());
            return false;
        }
        std::ofstream(stamp_path) << ext_stamp << "\n";
        LOGR("Game code: installed PC-prebuilt %s into internal storage", ext.c_str());
    }
    if (dispatch::Load(internal)) {
        LOGR("Game code: loaded PC-prebuilt %s", internal.c_str());
        return true;
    }
    LOGW("Game code: PC-prebuilt %s failed to load; falling back", ext.c_str());
    return false;
}
#endif

}  // namespace

bool PrepareGameCode(const GameFiles& game) {
#ifdef __ANDROID__
    // Tier 1: APK-bundled libblack_code.so (developer build or PC-patched APK).
    {
        std::error_code ec;
        if (fs::is_regular_file(NativeLibDir() / "libblack_code.so", ec) && dispatch::Load("libblack_code.so")) {
            LOGR("Game code: loaded APK-bundled libblack_code.so");
            return true;
        }
    }
    // Tier 2: PC-prebuilt libblack_code.so placed in external storage.
    if (TryLoadExternalPrebuilt()) return true;
    // Tier 3: cached on-Quest build or on-Quest compilation from game.iso.
    fs::path lock_dir = WorkBase();
#else
    fs::path lock_dir = WorkBase();
#endif
    // one build at a time: a second copy of the game started meanwhile waits for it, then finds the shared object current
    std::error_code ec;
    fs::create_directories(lock_dir, ec);
    int lock = open((lock_dir / ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (lock >= 0) flock(lock, LOCK_EX);
    std::vector<Image> images = Images();
    std::vector<Target> stale = StaleTargets(game, images);
    for (const Target& target : stale) LOGR("Game code: building %s", CodeSo(*target.image).filename().c_str());
    bool built = stale.empty() || BuildWithWindow(stale);
    if (lock >= 0) close(lock);
    if (!built) return false;
    for (const Image& image : images)
        if (image.xbe == IMAGE_XBE && dispatch::Load(CodeSo(image))) return true;
    // Safety belt: if a cached shared object failed to dlopen after an update, invalidate and recompile once.
    if (stale.empty()) {
        LOGW("Game code: cached shared object failed to load; recompiling");
        for (const Image& image : images) {
            fs::remove(StampFile(image), ec);
#ifndef __ANDROID__
            fs::remove(WorkDir(image) / "built.txt", ec);
#endif
            fs::remove(CodeSo(image), ec);
        }
        stale = StaleTargets(game, images);
        if (!stale.empty() && BuildWithWindow(stale)) {
            for (const Image& image : images)
                if (image.xbe == IMAGE_XBE && dispatch::Load(CodeSo(image))) return true;
        }
        return false;
    }
    ShowMessage("The game's code could not be loaded, see the log in the logs folder.");
    return false;
}

}  // namespace app
