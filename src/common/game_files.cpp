// The game in assets: its files, or a disc image (.iso) with this executable's xbe on it. The xbe must be the one
// this executable was recompiled from; another release's would run its own data under this code. The Europe xbe is
// turned into the US one by europe.patch (tools/europe_patch.py); the rest of the Europe disc is the US files plus
// its languages.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <mutex>
#ifdef __ANDROID__
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#else
#include <thread>
#include <SDL3/SDL.h>
#endif

#include "app/app.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/crypto.h"
#include "kernel/disc.h"
#ifdef __ANDROID__
#include "vr/quest_screen.h"
#else
#include "common/setup_window.h"
#endif

extern const char kImageSha1[];  // the xbe recompiled into this executable, written by CMake
#ifndef _WIN32
extern const uint8_t kEuropePatch[];  // europe.patch, written by CMake (tools/embed.cmake)
extern const size_t kEuropePatchSize;
#endif

namespace app {

namespace {

namespace fs = std::filesystem;

#ifndef __ANDROID__
bool HasGameInDir(const fs::path& dir) {
    std::error_code ec;
    if (fs::exists(dir / "GlobData.bin", ec)) return true;
    for (auto& e : fs::directory_iterator(dir, ec)) {
        std::u8string ext = e.path().extension().u8string();
        std::transform(ext.begin(), ext.end(), ext.begin(), [](char8_t c) { return char8_t(std::tolower(c)); });
        if (ext == u8".iso" && e.is_regular_file(ec)) return true;
    }
    return false;
}
#endif

// assets beside the exe or in any folder above it (the build output); on Windows and Linux AppImage the data
// folder's assets are checked cleanly without walking parent folders into unrelated directories
fs::path FindAssets() {
    std::error_code ec;
#ifdef _WIN32
    fs::path data_assets = ExeDir() / "assets";
    if (HasGameInDir(data_assets)) return data_assets;
    auto dir = InstallDir();
#elif !defined(__ANDROID__)
    if (const char* appimage = std::getenv("APPIMAGE"); appimage && *appimage) {
        fs::path data_assets = ExeDir() / "assets";
        return HasGameInDir(data_assets) ? data_assets : fs::path{};
    }
    auto dir = ExeDir();
#else
    auto dir = ExeDir();
#endif
    for (int i = 0; i < 6; i++) {
        if (fs::is_directory(dir / "assets", ec)) return dir / "assets";
        if (!dir.has_parent_path() || dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    return {};
}

}  // namespace

std::string Sha1(const std::vector<uint8_t>& data) {
    alignas(8) uint8_t ctx[128];
    uint8_t digest[20];
    crypto::ShaInit(ctx);
    crypto::ShaUpdate(ctx, data.data(), data.size());
    crypto::ShaFinal(ctx, digest);
    std::string hex;
    for (uint8_t b : digest) {
        hex += "0123456789abcdef"[b >> 4];
        hex += "0123456789abcdef"[b & 15];
    }
    return hex;
}

namespace {

bool ReadHostFile(const fs::path& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

constexpr char kEuropeSha1[] = "796ad8369354e48aa15644d4707dd70bd3bc3b4c";

class PatchReader {
public:
    PatchReader(const uint8_t* data, size_t size) : at_(data), end_(data + size) {}
    bool Done() const { return at_ == end_; }
    bool Failed() const { return failed_; }

    uint8_t Byte() {
        if (at_ == end_) {
            failed_ = true;
            return 0;
        }
        return *at_++;
    }

    // 7 bits a byte, low first
    uint64_t Number() {
        uint64_t n = 0;
        for (int shift = 0; shift < 64; shift += 7) {
            uint8_t b = Byte();
            n |= uint64_t(b & 0x7F) << shift;
            if (b < 0x80) return n;
        }
        failed_ = true;
        return 0;
    }

private:
    const uint8_t* at_;
    const uint8_t* end_;
    bool failed_ = false;
};

// europe.patch applied to the Europe xbe, block by block
struct EuropePatch {
    const std::vector<uint8_t>& from;
    PatchReader patch;
    uint64_t read = 0;
    std::vector<uint8_t> out;

    // bytes copied from the Europe xbe with a few of them changed, new bytes, then a move of the read position
    bool ApplyBlock() {
        uint64_t copy = patch.Number();
        if (read > from.size() || copy > from.size() - read) return false;
        size_t start = out.size();
        out.insert(out.end(), from.begin() + read, from.begin() + read + copy);
        uint64_t changes = patch.Number();
        uint64_t at = 0;
        for (uint64_t i = 0; i < changes && !patch.Failed(); i++) {
            at += patch.Number();
            if (at >= copy) return false;
            out[start + at] += patch.Byte();
            at++;
        }
        uint64_t added = patch.Number();
        for (uint64_t i = 0; i < added && !patch.Failed(); i++) out.push_back(patch.Byte());
        return MoveRead(read + copy) && !patch.Failed();
    }

    // even moves forward by half, odd back by half plus one
    bool MoveRead(uint64_t from_end) {
        uint64_t move = patch.Number();
        uint64_t distance = move >> 1;
        if (distance > from.size()) return false;
        if (!(move & 1)) {
            read = from_end + distance;
            return true;
        }
        if (distance >= from_end) return false;
        read = from_end - distance - 1;
        return true;
    }
};

// europe.patch from the executable's resources
bool LoadEuropePatch(const uint8_t*& data, size_t& size) {
#ifdef _WIN32
    HRSRC res = FindResourceW(nullptr, L"EUROPE", RT_RCDATA);
    if (!res) return false;
    data = static_cast<const uint8_t*>(LockResource(LoadResource(nullptr, res)));
    size = SizeofResource(nullptr, res);
#else
    data = kEuropePatch;
    size = kEuropePatchSize;
#endif
    return data && size;
}

// the US xbe in place of the Europe one; false leaves it as it was
bool ConvertEurope(std::vector<uint8_t>& xbe) {
    const uint8_t* data = nullptr;
    size_t size = 0;
    if (!LoadEuropePatch(data, size)) return false;
    EuropePatch europe{xbe, PatchReader(data, size)};
    while (!europe.patch.Done())
        if (!europe.ApplyBlock()) return false;
    xbe = std::move(europe.out);
    return true;
}

enum class CopyResult { Ok, Cancelled, Failed };

#ifdef __ANDROID__
int CallActivityInt(const char* method) { return vr::QuestActivityCallInt(method); }
std::string CallActivityString(const char* method) { return vr::QuestActivityCallString(method); }
void CallActivityVoid(const char* method) { vr::QuestActivityCallVoid(method); }

struct ScopedFd {
    int fd = -1;
    explicit ScopedFd(int f = -1) : fd(f) {}
    ~ScopedFd() {
        if (fd >= 0) close(fd);
    }
    void reset(int f = -1) {
        if (fd >= 0) close(fd);
        fd = f;
    }
    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;
};

CopyResult CopyIsoFdWithProgress(int src_fd, const fs::path& dest, std::string& error) {
    struct stat src_st{};
    if (src_fd < 0 || fstat(src_fd, &src_st) != 0 || src_st.st_size <= 0) {
        error = "could not read source size";
        return CopyResult::Failed;
    }
    uint64_t total = uint64_t(src_st.st_size);

    std::error_code ec;
    struct stat dst_st{};
    if (stat(dest.c_str(), &dst_st) == 0 && dst_st.st_dev == src_st.st_dev && dst_st.st_ino == src_st.st_ino)
        return CopyResult::Ok;

    fs::create_directories(dest.parent_path(), ec);
    if (ec) {
        error = "could not create " + dest.parent_path().string() + ": " + ec.message();
        return CopyResult::Failed;
    }
    fs::path tmp = dest;
    tmp += ".tmp";
    fs::remove(tmp, ec);
    fs::space_info sp = fs::space(dest.parent_path(), ec);
    if (!ec && sp.available < total + (64ull << 20)) {
        uint64_t need_mb = (total + (64ull << 20)) >> 20;
        error = "needs at least " + std::to_string(need_mb) + " MB free";
        return CopyResult::Failed;
    }

    int out_fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out_fd < 0) {
        error = "could not write destination file";
        return CopyResult::Failed;
    }

    constexpr char kFooter[] = "Copying your disc image into app data so the original can be moved or deleted.";
    auto show_progress = [&](uint64_t cur) {
        float frac = float(double(cur) / double(total));
        char detail[96];
        std::snprintf(detail, sizeof(detail), "%.1f / %.1f GB", double(cur) / double(1ull << 30),
                      double(total) / double(1ull << 30));
        vr::QuestSetupUpdate("Black VR", "COPYING GAME ISO", detail, frac, kFooter);
    };

    show_progress(0);
    std::vector<char> buf(4u << 20);
    uint64_t copied = 0;
    auto last_ui = std::chrono::steady_clock::now();

    while (copied < total) {
        if (vr::QuestSetupCancelled()) {
            close(out_fd);
            fs::remove(tmp, ec);
            return CopyResult::Cancelled;
        }
        size_t want = size_t(std::min<uint64_t>(buf.size(), total - copied));
        ssize_t n;
        do {
            n = pread(src_fd, buf.data(), want, off_t(copied));
        } while (n < 0 && errno == EINTR);
        if (n < 0) {
            error = "read failed (" + std::string(std::strerror(errno)) + ")";
            close(out_fd);
            fs::remove(tmp, ec);
            return CopyResult::Failed;
        }
        if (n == 0) break;

        size_t written = 0;
        while (written < size_t(n)) {
            ssize_t w;
            do {
                w = write(out_fd, buf.data() + written, size_t(n) - written);
            } while (w < 0 && errno == EINTR);
            if (w <= 0) {
                error = "write failed (storage full or I/O error)";
                close(out_fd);
                fs::remove(tmp, ec);
                return CopyResult::Failed;
            }
            written += size_t(w);
        }
        copied += uint64_t(n);

        auto now = std::chrono::steady_clock::now();
        if (now - last_ui >= std::chrono::milliseconds(50) || copied >= total) {
            show_progress(copied);
            last_ui = now;
        }
    }

    if (close(out_fd) != 0) {
        error = "flush failed (storage full or I/O error)";
        fs::remove(tmp, ec);
        return CopyResult::Failed;
    }
    if (copied != total) {
        error = "unexpected end of file while reading ISO";
        fs::remove(tmp, ec);
        return CopyResult::Failed;
    }
    fs::rename(tmp, dest, ec);
    if (ec) {
        std::string rename_err = ec.message();
        fs::remove(tmp, ec);
        error = "could not finalize copy: " + rename_err;
        return CopyResult::Failed;
    }
    LOGR("Game: copied ISO to %s", dest.c_str());
    return CopyResult::Ok;
}
#else
fs::path SavedIsoFile() { return ExeDir() / "saved_iso.txt"; }

std::string PathToUtf8(const fs::path& path) {
    std::u8string u8 = path.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

fs::path Utf8ToPath(const std::string& utf8) {
    return fs::path(std::u8string(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

fs::path LoadSavedIsoPath() {
    std::ifstream f(SavedIsoFile(), std::ios::binary);
    std::string line;
    if (!f || !std::getline(f, line)) return {};
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    return line.empty() ? fs::path{} : Utf8ToPath(line);
}

void SaveIsoPath(const fs::path& path) {
    std::ofstream f(SavedIsoFile(), std::ios::binary | std::ios::trunc);
    if (f) f << PathToUtf8(path) << "\n";
}

void ClearSavedIsoPath() {
    std::error_code ec;
    fs::remove(SavedIsoFile(), ec);
}

enum class PickStatus { Selected, Cancelled, Error };

struct PickState {
    std::mutex lock;
    std::atomic<bool> done{false};
    PickStatus status = PickStatus::Cancelled;
    std::string path;
    std::string error;
};

void SDLCALL OnIsoDialogDone(void* userdata, const char* const* filelist, int) {
    auto* state = static_cast<PickState*>(userdata);
    std::lock_guard guard(state->lock);
    if (!filelist) {
        state->status = PickStatus::Error;
        const char* err = SDL_GetError();
        state->error = err ? err : "unknown error";
    } else if (!filelist[0] || !filelist[0][0]) {
        state->status = PickStatus::Cancelled;
    } else {
        state->status = PickStatus::Selected;
        state->path = filelist[0];
    }
    state->done.store(true, std::memory_order_release);
}

PickStatus PickIsoFile(SetupWindow* setup, fs::path& out_path, std::string& error) {
    static constexpr SDL_DialogFileFilter kFilters[] = {
        {"Xbox Disc Image (*.iso)", "iso"},
        {"All Files", "*"},
    };
    PickState state;
    SDL_Window* parent = setup ? setup->NativeWindow() : nullptr;
    SDL_ShowOpenFileDialog(OnIsoDialogDone, &state, parent, kFilters, 2, nullptr, false);
    while (!state.done.load(std::memory_order_acquire)) {
        if (setup && setup->IsOpen()) setup->PumpEvents();
        else if (SDL_WasInit(SDL_INIT_VIDEO)) SDL_PumpEvents();
        SDL_Delay(16);
    }
    std::lock_guard guard(state.lock);
    if (state.status == PickStatus::Selected) {
        out_path = Utf8ToPath(state.path);
    } else if (state.status == PickStatus::Error) {
        error = state.error;
    }
    return state.status;
}

PickStatus PickDataFolder(SetupWindow* setup, fs::path& out_path, std::string& error) {
    PickState state;
    SDL_Window* parent = setup ? setup->NativeWindow() : nullptr;
    SDL_ShowOpenFolderDialog(OnIsoDialogDone, &state, parent, nullptr, false);
    while (!state.done.load(std::memory_order_acquire)) {
        if (setup && setup->IsOpen()) setup->PumpEvents();
        else if (SDL_WasInit(SDL_INIT_VIDEO)) SDL_PumpEvents();
        SDL_Delay(16);
    }
    std::lock_guard guard(state.lock);
    if (state.status == PickStatus::Selected) {
        out_path = Utf8ToPath(state.path);
    } else if (state.status == PickStatus::Error) {
        error = state.error;
    }
    return state.status;
}

std::string FormatFreeSpace(const fs::path& dir) {
    std::error_code ec;
    fs::path probe = dir;
    while (!probe.empty() && !fs::exists(probe, ec) && probe.has_parent_path() && probe.parent_path() != probe) {
        probe = probe.parent_path();
    }
    fs::space_info sp = fs::space(probe, ec);
    if (ec) return {};
    char buf[32];
    if (sp.available >= (1ull << 30)) {
        std::snprintf(buf, sizeof(buf), "%.1f GB", double(sp.available) / double(1ull << 30));
    } else {
        std::snprintf(buf, sizeof(buf), "%llu MB", (unsigned long long)(sp.available >> 20));
    }
    return buf;
}

CopyResult CopyIsoWithProgress(const fs::path& src, const fs::path& dest, SetupWindow* setup, std::string& error) {
    std::error_code ec;
    if (fs::exists(dest, ec) && fs::equivalent(src, dest, ec)) return CopyResult::Ok;
    uint64_t total = fs::file_size(src, ec);
    if (ec || total == 0) {
        error = "could not read source size";
        return CopyResult::Failed;
    }
    fs::path tmp = dest;
    tmp += ".tmp";
    fs::remove(tmp, ec);
    fs::path space_dir = dest.parent_path();
    while (!space_dir.empty() && !fs::exists(space_dir, ec) && space_dir.has_parent_path() &&
           space_dir.parent_path() != space_dir) {
        space_dir = space_dir.parent_path();
    }
    constexpr uint64_t kCompileHeadroom = 1ull << 30;  // keep 1 GB free for recompilation
    fs::space_info sp = fs::space(space_dir, ec);
    if (!ec && sp.available < total + kCompileHeadroom) {
        char need[32];
        std::snprintf(need, sizeof(need), "%.1f GB", double(total + kCompileHeadroom) / double(1ull << 30));
        error = std::string("needs at least ") + need + " free in " + PathToUtf8(dest.parent_path());
        return CopyResult::Failed;
    }
    fs::create_directories(dest.parent_path(), ec);
    if (ec) {
        error = "could not create " + PathToUtf8(dest.parent_path()) + ": " + ec.message();
        return CopyResult::Failed;
    }

    std::atomic<uint64_t> copied{0};
    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    std::string io_err;

    std::thread worker([&] {
        std::ifstream in(src, std::ios::binary);
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!in || !out) {
            io_err = !in ? "could not open source ISO" : "could not write destination file";
            done.store(true, std::memory_order_release);
            return;
        }
        std::vector<char> buf(4u << 20);
        while (in && !cancel.load(std::memory_order_relaxed)) {
            in.read(buf.data(), std::streamsize(buf.size()));
            std::streamsize n = in.gcount();
            if (n <= 0) break;
            out.write(buf.data(), n);
            if (!out) {
                io_err = "write failed (disk full or I/O error)";
                break;
            }
            copied.fetch_add(uint64_t(n), std::memory_order_relaxed);
        }
        if (io_err.empty() && !cancel.load(std::memory_order_relaxed)) {
            if (in.bad()) io_err = "read failed (I/O error)";
            else if (copied.load(std::memory_order_relaxed) != total) io_err = "unexpected end of file while reading ISO";
        }
        if (io_err.empty() && !cancel.load(std::memory_order_relaxed)) {
            out.flush();
            if (!out) io_err = "flush failed (disk full or I/O error)";
        }
        done.store(true, std::memory_order_release);
    });

    while (!done.load(std::memory_order_acquire)) {
        if (setup && setup->IsOpen()) {
            uint64_t cur = copied.load(std::memory_order_relaxed);
            float frac = float(double(cur) / double(total));
            char detail[96];
            std::snprintf(detail, sizeof(detail), "%.1f / %.1f GB", double(cur) / double(1ull << 30),
                          double(total) / double(1ull << 30));
            if (!setup->UpdateProgress("Black VR", "COPYING GAME ISO", detail, frac,
                                       "Copying your disc image into app data so the original can be moved or deleted.")) {
                cancel.store(true, std::memory_order_relaxed);
            }
        }
        SDL_Delay(16);
    }
    worker.join();

    if (cancel.load(std::memory_order_relaxed)) {
        fs::remove(tmp, ec);
        return CopyResult::Cancelled;
    }
    if (!io_err.empty()) {
        fs::remove(tmp, ec);
        error = io_err;
        return CopyResult::Failed;
    }
    fs::rename(tmp, dest, ec);
    if (ec) {
        std::string rename_err = ec.message();
        fs::remove(tmp, ec);
        error = "could not finalize copy: " + rename_err;
        return CopyResult::Failed;
    }
    LOGR("Game: copied ISO to %s", PathToUtf8(dest).c_str());
    return CopyResult::Ok;
}

bool PromptForIsoFallback(const std::string& body) {
    static constexpr SDL_MessageBoxButtonData kButtons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Select ISO File..."},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Exit"},
    };
    SDL_MessageBoxData data{};
    data.flags = SDL_MESSAGEBOX_INFORMATION;
    data.title = "Black VR";
    data.message = body.c_str();
    data.numbuttons = 2;
    data.buttons = kButtons;
    int button_id = 0;
    return SDL_ShowMessageBox(&data, &button_id) && button_id == 1;
}
#endif

}  // namespace

bool FindGame(GameFiles& game) {
    fs::path assets = FindAssets();
    std::vector<fs::path> isos;
    std::error_code ec;
    if (!assets.empty())
        for (auto& e : fs::directory_iterator(assets, ec)) {
            std::u8string ext = e.path().extension().u8string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](char8_t c) { return char8_t(std::tolower(c)); });
            if (ext == u8".iso" && e.is_regular_file(ec)) isos.push_back(e.path());
        }
    std::sort(isos.begin(), isos.end());

    // the first copy with this xbe wins, the extracted files before any image; another release is kept to offer
    GameFiles other;
    std::unique_ptr<kernel::Disc> other_disc;
    fs::path other_name;
    auto consider = [&](const fs::path& name, std::vector<uint8_t> xbe, std::unique_ptr<kernel::Disc> disc) {
        std::string sha = Sha1(xbe);
        bool europe = sha == kEuropeSha1;
        if (europe) europe = ConvertEurope(xbe);
        std::string image_sha = europe ? Sha1(xbe) : sha;
        bool match = image_sha == kImageSha1;
        const char* release = europe ? ", Europe release" : "";
        LOGR("Game: %s in %s, sha1 %s%s%s", IMAGE_XBE, name.string().c_str(), sha.c_str(), release,
             match ? "" : ", another release");
        if (match) {
            game = {assets, std::move(xbe)};
            kernel::MountDisc(std::move(disc));
            return true;
        }
        if (other_name.empty()) {
            other = {assets, std::move(xbe)};
            other_disc = std::move(disc);
            other_name = name;
        }
        return false;
    };

    std::vector<uint8_t> xbe;
    // A build can keep only default.xbe beside an ISO. That is not an extracted game.
    bool extracted = !assets.empty() && fs::exists(assets / "GlobData.bin", ec) && ReadHostFile(assets / IMAGE_XBE, xbe);
    if (extracted && consider(assets, std::move(xbe), nullptr)) return true;
    for (const fs::path& iso : isos) {
        auto disc = std::make_unique<kernel::Disc>();
        std::string error;
        if (!disc->Open(iso, error)) {
            LOGW("game: %s: %s", iso.string().c_str(), error.c_str());
            continue;
        }
        if (!disc->Load(IMAGE_XBE, xbe)) {
            LOGW("game: %s has no %s", iso.string().c_str(), IMAGE_XBE);
            continue;
        }
        if (consider(iso, std::move(xbe), std::move(disc))) return true;
    }

#ifdef __ANDROID__
    if (assets.empty()) {
        assets = ExeDir() / "assets";
        fs::create_directories(assets, ec);
    }
    auto try_saf_fd = [&](int fd, std::string& reason) -> bool {
        if (fd < 0) return false;
        std::string name = CallActivityString("getSavedIsoName");
        auto disc = std::make_unique<kernel::Disc>();
        std::string error;
        if (!disc->OpenFd(fd, name, error)) {
            reason = name + ": " + error;
            LOGW("game: SAF %s", reason.c_str());
            return false;
        }
        if (!disc->Load(IMAGE_XBE, xbe)) {
            reason = name + " has no " + std::string(IMAGE_XBE);
            LOGW("game: SAF %s", reason.c_str());
            return false;
        }
        return consider(name, std::move(xbe), std::move(disc));
    };

    // Reopen a previously picked Android document URI without copying the 3 GB image.
    if (other_name.empty()) {
        std::string reason;
        int saved_fd = CallActivityInt("openSavedIsoFd");
        if (saved_fd >= 0 && try_saf_fd(saved_fd, reason)) return true;
    }

    // No ISO in assets/ or saved URI: let the player pick one directly on the headset.
    if (other_name.empty()) {
        bool setup_2d = vr::QuestSetupActive();
        bool copy_iso = setup_2d;
        std::string body =
            setup_2d
                ? "Select your original Xbox Black (.iso) disc image (USA or Europe).\n\n"
                  "Uncheck below to read the file in place instead of copying it."
                : "Select your original Xbox Black (.iso) disc image (USA or Europe).\n\n"
                  "Black VR reads game assets directly from this file, so keep it on your headset.";
        while (other_name.empty()) {
            bool confirmed =
                setup_2d
                    ? vr::ShowQuestActionPrompt("Black VR", "GAME ISO REQUIRED", body, "SELECT ISO FILE", "EXIT",
                                                "Copy ISO into game data folder", &copy_iso)
                    : vr::ShowQuestActionPrompt("Black VR", "GAME ISO REQUIRED", body, "SELECT ISO FILE", "EXIT");
            if (!confirmed) {
                LOGE("Game files not found in %s", assets.c_str());
                return false;
            }
            int picked_fd = CallActivityInt("pickIsoFd");
            if (picked_fd < 0) {
                body = "No file selected. Select your original Xbox Black (.iso) disc image to continue.";
                continue;
            }
            // try_saf_fd hands picked_fd to Disc, so keep an independent handle when copying.
            ScopedFd copy_fd(copy_iso ? dup(picked_fd) : -1);
            std::string reason;
            if (try_saf_fd(picked_fd, reason)) {
                if (!copy_iso) return true;
                if (copy_fd.fd < 0) copy_fd.reset(CallActivityInt("openSavedIsoFd"));
                fs::path dest = assets / "game.iso";
                std::string copy_err;
                CopyResult cr = CopyIsoFdWithProgress(copy_fd.fd, dest, copy_err);
                if (cr == CopyResult::Cancelled) {
                    kernel::MountDisc(nullptr);
                    CallActivityVoid("clearSavedIso");
                    return false;
                }
                if (cr == CopyResult::Failed) {
                    kernel::MountDisc(nullptr);
                    CallActivityVoid("clearSavedIso");
                    body = "Could not copy the ISO (" + copy_err + ").\n\n"
                           "Free up storage space or uncheck the box below to read the file in place.";
                    continue;
                }
                auto copied_disc = std::make_unique<kernel::Disc>();
                std::string open_err;
                if (!copied_disc->Open(dest, open_err)) {
                    kernel::MountDisc(nullptr);
                    CallActivityVoid("clearSavedIso");
                    body = "Copied ISO could not be opened (" + open_err + ").\n\n"
                           "Uncheck the box below to read the file in place, or try again.";
                    continue;
                }
                kernel::MountDisc(std::move(copied_disc));
                CallActivityVoid("clearSavedIso");
                return true;
            }
            if (!other_name.empty()) break;
            CallActivityVoid("clearSavedIso");
            body = "That file could not be used (" + reason + ").\n\n"
                   "Select your original Xbox Black (.iso) disc image (USA or Europe).";
        }
    }
#else
    auto scan_assets_dir = [&](const fs::path& dir) -> bool {
        if (dir.empty()) return false;
        std::vector<fs::path> local_isos;
        for (auto& e : fs::directory_iterator(dir, ec)) {
            std::u8string ext = e.path().extension().u8string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](char8_t c) { return char8_t(std::tolower(c)); });
            if (ext == u8".iso" && e.is_regular_file(ec)) local_isos.push_back(e.path());
        }
        std::sort(local_isos.begin(), local_isos.end());
        std::vector<uint8_t> local_xbe;
        bool has_extracted = fs::exists(dir / "GlobData.bin", ec) && ReadHostFile(dir / IMAGE_XBE, local_xbe);
        if (has_extracted) {
            fs::path prev_assets = assets;
            assets = dir;
            bool ok = consider(dir, std::move(local_xbe), nullptr);
            if (ok) return true;
            assets = prev_assets;
        }
        for (const fs::path& iso : local_isos) {
            auto disc = std::make_unique<kernel::Disc>();
            std::string error;
            if (!disc->Open(iso, error) || !disc->Load(IMAGE_XBE, local_xbe)) continue;
            fs::path prev_assets = assets;
            assets = dir;
            bool ok = consider(iso, std::move(local_xbe), std::move(disc));
            if (ok) return true;
            assets = prev_assets;
        }
        return false;
    };

    if (assets.empty()) assets = ExeDir() / "assets";
    auto try_iso_path = [&](const fs::path& iso, std::string& reason) -> bool {
        if (iso.empty() || !fs::is_regular_file(iso, ec)) {
            reason = "file not found";
            return false;
        }
        auto disc = std::make_unique<kernel::Disc>();
        std::string error;
        if (!disc->Open(iso, error)) {
            reason = PathToUtf8(iso.filename()) + ": " + error;
            LOGW("game: %s", reason.c_str());
            return false;
        }
        if (!disc->Load(IMAGE_XBE, xbe)) {
            reason = PathToUtf8(iso.filename()) + " has no " + std::string(IMAGE_XBE);
            LOGW("game: %s", reason.c_str());
            return false;
        }
        return consider(iso, std::move(xbe), std::move(disc));
    };

    // Reopen a previously picked ISO path without copying the 3 GB image into assets/.
    if (other_name.empty()) {
        fs::path saved = LoadSavedIsoPath();
        if (!saved.empty()) {
            std::string reason;
            if (try_iso_path(saved, reason)) return true;
            if (other_name.empty()) {
                LOGW("game: saved ISO %s unusable (%s), clearing", PathToUtf8(saved).c_str(), reason.c_str());
                ClearSavedIsoPath();
            }
        }
    }

    // No game in assets/ or saved path: show the two-setting setup form (Game ISO + Data Folder) before copying/building.
    if (other_name.empty()) {
        auto inspect_iso = [&](const fs::path& iso, std::string& display, uint64_t& size_out,
                               std::string& reason) -> bool {
            if (iso.empty() || !fs::is_regular_file(iso, ec)) {
                reason = "file not found";
                return false;
            }
            kernel::Disc disc;
            std::string error;
            if (!disc.Open(iso, error)) {
                reason = PathToUtf8(iso.filename()) + ": " + error;
                return false;
            }
            std::vector<uint8_t> tmp_xbe;
            if (!disc.Load(IMAGE_XBE, tmp_xbe)) {
                reason = PathToUtf8(iso.filename()) + " has no " + std::string(IMAGE_XBE);
                return false;
            }
            size_out = fs::file_size(iso, ec);
            std::string sha = Sha1(tmp_xbe);
            bool europe = (sha == kEuropeSha1);
            std::string image_sha = sha;
            if (europe) {
                if (ConvertEurope(tmp_xbe)) image_sha = Sha1(tmp_xbe);
            }
            const char* tag = "other release";
            if (image_sha == kImageSha1) tag = europe ? "Europe" : "USA";
            char sz_buf[32];
            if (size_out >= (1ull << 30)) {
                std::snprintf(sz_buf, sizeof(sz_buf), "%.1f GB", double(size_out) / double(1ull << 30));
            } else {
                std::snprintf(sz_buf, sizeof(sz_buf), "%llu MB", (unsigned long long)(size_out >> 20));
            }
            display = PathToUtf8(iso.filename()) + " (" + sz_buf + ", " + tag + ")";
            return true;
        };

        SetupWindow setup;
        bool has_window = setup.Open("Black VR");
        bool copy_iso = true;
        fs::path pending_dir = ExeDir();
        fs::path selected_iso;
        bool selected_is_extracted = false;
        uint64_t selected_iso_size = 0;
        std::string selected_iso_display = "Not selected";
        std::string status = "Select your original Xbox Black (.iso) disc image (USA or Europe).";
        bool status_error = false;

        auto inspect_existing_dir = [&](const fs::path& dir) {
            fs::path a = dir / "assets";
            std::vector<uint8_t> tmp_xbe;
            if (fs::exists(a / "GlobData.bin", ec) && ReadHostFile(a / IMAGE_XBE, tmp_xbe)) {
                selected_iso.clear();
                selected_is_extracted = true;
                selected_iso_size = 0;
                selected_iso_display = "Extracted game files in assets/";
                return;
            }
            std::vector<fs::path> local_isos;
            for (auto& e : fs::directory_iterator(a, ec)) {
                std::u8string ext = e.path().extension().u8string();
                std::transform(ext.begin(), ext.end(), ext.begin(),
                               [](char8_t c) { return char8_t(std::tolower(c)); });
                if (ext == u8".iso" && e.is_regular_file(ec)) local_isos.push_back(e.path());
            }
            std::sort(local_isos.begin(), local_isos.end());
            for (const fs::path& iso : local_isos) {
                std::string disp, reason;
                uint64_t sz = 0;
                if (inspect_iso(iso, disp, sz, reason)) {
                    selected_iso = iso;
                    selected_is_extracted = false;
                    selected_iso_size = sz;
                    selected_iso_display = disp;
                    return;
                }
            }
            std::ifstream sf(dir / "saved_iso.txt", std::ios::binary);
            std::string line;
            if (sf && std::getline(sf, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                if (!line.empty()) {
                    fs::path saved = Utf8ToPath(line);
                    std::string disp, reason;
                    uint64_t sz = 0;
                    if (inspect_iso(saved, disp, sz, reason)) {
                        selected_iso = saved;
                        selected_is_extracted = false;
                        selected_iso_size = sz;
                        selected_iso_display = disp;
                    }
                }
            }
        };

        while (other_name.empty()) {
            if (!has_window) {
                if (!PromptForIsoFallback(status)) {
                    LOGE("Game files not found in %s", PathToUtf8(assets).c_str());
                    return false;
                }
                fs::path picked;
                std::string dialog_err;
                PickStatus st = PickIsoFile(nullptr, picked, dialog_err);
                if (st == PickStatus::Error) {
                    LOGW("game: file dialog unavailable (%s)", dialog_err.c_str());
                    break;
                }
                if (st == PickStatus::Cancelled) {
                    status = "No file selected. Select your original Xbox Black (.iso) disc image to continue.";
                    continue;
                }
                std::string reason;
                if (try_iso_path(picked, reason)) {
                    SaveIsoPath(picked);
                    return true;
                }
                if (!other_name.empty()) break;
                status = "That file could not be used (" + reason + ").";
                continue;
            }

            std::string free_str = FormatFreeSpace(pending_dir);
            SetupWindow::SetupOptions opts;
            opts.title = "Black VR";
            opts.stage = "GAME SETUP";
            opts.status = status;
            opts.status_error = status_error;
            opts.rows[0] = {"GAME ISO", selected_iso_display, "BROWSE", selected_iso.empty() && !selected_is_extracted, {}};
            opts.rows[1] = {"DATA FOLDER", PathToUtf8(pending_dir), DataDirLocked() ? "" : "CHANGE", false,
                            free_str.empty() ? "" : (free_str + " free")};
            if (!selected_is_extracted) {
                opts.checkbox_label = "Copy ISO into game data folder";
                opts.checkbox_value = &copy_iso;
            }
            opts.primary_label = "RECOMPILE";
            opts.primary_enabled = (!selected_iso.empty() || selected_is_extracted);
            opts.secondary_label = "EXIT";
#ifdef _WIN32
            opts.footer = "BlackVR uses OpenXR. Virtual Desktop: set OpenXR Runtime to VDXR. "
                          "SteamVR: set SteamVR as your active OpenXR runtime.";
#endif

            SetupWindow::SetupAction act = setup.ShowSetup(opts);
            if (act == SetupWindow::SetupAction::Secondary) {
                LOGE("Game files not found in %s", PathToUtf8(assets).c_str());
                return false;
            }
            if (act == SetupWindow::SetupAction::Row0) {
                fs::path picked;
                std::string dialog_err;
                PickStatus st = PickIsoFile(&setup, picked, dialog_err);
                if (st == PickStatus::Error) {
                    LOGW("game: file dialog unavailable (%s)", dialog_err.c_str());
                    break;
                }
                if (st == PickStatus::Cancelled) continue;
                std::string disp, reason;
                uint64_t sz = 0;
                if (!inspect_iso(picked, disp, sz, reason)) {
                    status = "That file could not be used (" + reason + ").";
                    status_error = true;
                    continue;
                }
                selected_iso = picked;
                selected_is_extracted = false;
                selected_iso_size = sz;
                selected_iso_display = disp;
                status = "Ready. Adjust your data folder or click RECOMPILE to begin.";
                status_error = false;
                continue;
            }
            if (act == SetupWindow::SetupAction::Row1) {
                fs::path folder_picked;
                std::string dialog_err;
                PickStatus st = PickDataFolder(&setup, folder_picked, dialog_err);
                if (st == PickStatus::Error) {
                    status = "Could not open folder picker (" + dialog_err + ").";
                    status_error = true;
                    continue;
                }
                if (st == PickStatus::Cancelled) continue;
                fs::path resolved = ResolveDataDirChoice(folder_picked);
                std::string can_err;
                if (!CanUseDataDir(resolved, can_err)) {
                    status = "Could not use selected folder (" + can_err + ").";
                    status_error = true;
                    continue;
                }
                pending_dir = resolved;
                if (selected_is_extracted) {
                    selected_is_extracted = false;
                    selected_iso_display = "Not selected";
                }
                if (selected_iso.empty()) inspect_existing_dir(pending_dir);
                status = (!selected_iso.empty() || selected_is_extracted)
                             ? "Data folder updated. Click RECOMPILE to begin."
                             : "Data folder updated. Select your Black (.iso) disc image.";
                status_error = false;
                continue;
            }

            // Primary action: RECOMPILE — verify free space before creating or switching the data folder.
            auto iso_in_assets = [&](const fs::path& iso, const fs::path& dir) {
                std::error_code iec;
                fs::path a = dir / "assets";
                fs::path parent = iso.parent_path();
                return !parent.empty() && fs::exists(a, iec) && fs::equivalent(parent, a, iec);
            };
            fs::path space_dir = pending_dir;
            while (!space_dir.empty() && !fs::exists(space_dir, ec) && space_dir.has_parent_path() &&
                   space_dir.parent_path() != space_dir) {
                space_dir = space_dir.parent_path();
            }
            constexpr uint64_t kCompileHeadroom = 1ull << 30;
            bool will_copy = copy_iso && !selected_is_extracted && !iso_in_assets(selected_iso, pending_dir);
            uint64_t needed = will_copy ? (selected_iso_size + kCompileHeadroom) : kCompileHeadroom;
            fs::space_info sp = fs::space(space_dir, ec);
            if (!ec && sp.available < needed) {
                status_error = true;
                if (will_copy) {
                    char need[32];
                    std::snprintf(need, sizeof(need), "%.1f GB", double(needed) / double(1ull << 30));
                    status = std::string("Not enough space (needs at least ") + need + " free). " +
                             (DataDirLocked() ? "Free up space or uncheck Copy ISO."
                                              : "Change folder or uncheck Copy ISO.");
                } else {
                    status = std::string("Recompiling needs at least 1.0 GB free here. ") +
                             (DataDirLocked() ? "Free up space and try again." : "Change folder or free up space.");
                }
                continue;
            }

            if (pending_dir != ExeDir()) {
                std::string set_err;
                if (!SetDataDir(pending_dir, set_err)) {
                    status = "Could not use selected folder (" + set_err + ").";
                    status_error = true;
                    continue;
                }
            }
            assets = ExeDir() / "assets";

            if (selected_is_extracted) {
                if (scan_assets_dir(assets)) return true;
                if (!other_name.empty()) break;
                selected_is_extracted = false;
                selected_iso_display = "Not selected";
                status = "Extracted game files could not be loaded. Browse for your ISO instead.";
                status_error = true;
                continue;
            }

            std::string reason;
            if (try_iso_path(selected_iso, reason)) {
                if (iso_in_assets(selected_iso, ExeDir())) {
                    ClearSavedIsoPath();
                    return true;
                }
                if (copy_iso) {
                    fs::path dest = ExeDir() / "assets" / "game.iso";
                    std::string copy_err;
                    CopyResult cr = CopyIsoWithProgress(selected_iso, dest, &setup, copy_err);
                    if (cr == CopyResult::Cancelled) {
                        kernel::MountDisc(nullptr);
                        return false;
                    }
                    if (cr == CopyResult::Failed) {
                        kernel::MountDisc(nullptr);
                        status = "Could not copy ISO (" + copy_err + ").";
                        status_error = true;
                        continue;
                    }
                    auto copied_disc = std::make_unique<kernel::Disc>();
                    std::string open_err;
                    if (!copied_disc->Open(dest, open_err)) {
                        kernel::MountDisc(nullptr);
                        status = "Copied ISO could not be opened (" + open_err + ").";
                        status_error = true;
                        continue;
                    }
                    kernel::MountDisc(std::move(copied_disc));
                    ClearSavedIsoPath();
                    return true;
                }
                SaveIsoPath(selected_iso);
                return true;
            }
            if (!other_name.empty()) break;
            status = "That file could not be used (" + reason + ").";
            status_error = true;
        }
    }
#endif

    if (other_name.empty()) {
#ifdef __ANDROID__
        LOGE("Game files not found in %s", (ExeDir() / "assets").c_str());
        vr::ShowQuestMessage(
            "Black VR",
            "Copy your original Xbox Black .iso into:\n\n"
            "  Android/data/org.blackvr.game/files/assets/\n\n"
            "You can copy it over USB or with SideQuest, then launch Black VR again.");
#else
        ShowError(kGame.missing);
#endif
        return false;
    }
#ifdef __ANDROID__
    std::string msg = other_name.filename().string() +
                      " is a different release of the game than this build was made from, and will most likely "
                      "crash.\n\nStart it anyway?";
    if (!vr::ShowQuestActionPrompt("Black VR", "DIFFERENT RELEASE", msg, "START ANYWAY", "EXIT")) {
        CallActivityVoid("clearSavedIso");
        return false;
    }
#else
    std::wstring text = other_name.filename().wstring() +
                        L" is a different release of the game than this build was made from, and will most likely "
                        L"crash.\n\nStart it anyway?";
    if (!AskYesNo(text)) return false;
#endif
    game = std::move(other);
    kernel::MountDisc(std::move(other_disc));
    return true;
}

}  // namespace app
