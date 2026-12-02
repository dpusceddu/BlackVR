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
#include <cctype>
#include <fstream>

#include "app/app.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/crypto.h"
#include "kernel/disc.h"
#ifdef __ANDROID__
#include <SDL3/SDL_system.h>
#include <jni.h>

#include "vr/quest_screen.h"
#endif

extern const char kImageSha1[];  // the xbe recompiled into this executable, written by CMake
#ifndef _WIN32
extern const uint8_t kEuropePatch[];  // europe.patch, written by CMake (tools/embed.cmake)
extern const size_t kEuropePatchSize;
#endif

namespace app {

namespace {

namespace fs = std::filesystem;

// assets beside the exe or in any folder above it (the build output)
fs::path FindAssets() {
    auto dir = ExeDir();
    std::error_code ec;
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

#ifdef __ANDROID__
int CallActivityInt(const char* method) {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return -1;
    jclass cls = env->GetObjectClass(activity);
    jmethodID mid = cls ? env->GetMethodID(cls, method, "()I") : nullptr;
    int result = mid ? int(env->CallIntMethod(activity, mid)) : -1;
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        result = -1;
    }
    if (cls) env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return result;
}

std::string CallActivityString(const char* method) {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return "game.iso";
    jclass cls = env->GetObjectClass(activity);
    jmethodID mid = cls ? env->GetMethodID(cls, method, "()Ljava/lang/String;") : nullptr;
    std::string out = "game.iso";
    if (mid) {
        auto jstr = static_cast<jstring>(env->CallObjectMethod(activity, mid));
        if (env->ExceptionCheck()) {
            env->ExceptionClear();
        } else if (jstr) {
            if (const char* utf = env->GetStringUTFChars(jstr, nullptr)) {
                out = utf;
                env->ReleaseStringUTFChars(jstr, utf);
            }
            env->DeleteLocalRef(jstr);
        }
    }
    if (cls) env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    return out;
}

void CallActivityVoid(const char* method) {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return;
    jclass cls = env->GetObjectClass(activity);
    jmethodID mid = cls ? env->GetMethodID(cls, method, "()V") : nullptr;
    if (mid) {
        env->CallVoidMethod(activity, mid);
        if (env->ExceptionCheck()) env->ExceptionClear();
    }
    if (cls) env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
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
        std::string body =
            "Select your original Xbox Black (.iso) disc image (USA or Europe).\n\n"
            "You can pick it from Downloads or anywhere on your Quest, or copy it into:\n"
            "Android/data/org.blackvr.game/files/assets/";
        while (other_name.empty()) {
            if (!vr::ShowQuestActionPrompt("Black VR", "GAME ISO REQUIRED", body, "SELECT ISO FILE", "EXIT")) {
                LOGE("Game files not found in %s", assets.c_str());
                return false;
            }
            int picked_fd = CallActivityInt("pickIsoFd");
            if (picked_fd < 0) {
                body = "No file was selected.\n\n"
                       "Press A to choose your original Xbox Black (.iso) disc image, or copy it into:\n"
                       "Android/data/org.blackvr.game/files/assets/";
                continue;
            }
            std::string reason;
            if (try_saf_fd(picked_fd, reason)) return true;
            if (!other_name.empty()) break;
            CallActivityVoid("clearSavedIso");
            body = "That file could not be used (" + reason + ").\n\n"
                   "Please select your original Xbox Black (.iso) disc image (USA or Europe).";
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
    std::wstring text = other_name.filename().wstring() +
                        L" is a different release of the game than this build was made from, and will most likely "
                        L"crash.\n\nStart it anyway?";
    if (!AskYesNo(text)) return false;
    game = std::move(other);
    kernel::MountDisc(std::move(other_disc));
    return true;
}

}  // namespace app
