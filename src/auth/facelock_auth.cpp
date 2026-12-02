// FaceLockAuth.exe --authenticate --sid <SID>
// Started by the credential provider only while the sign-in screen's Face Unlock tile is active.
// Opens the webcam, runs the scan (identity + liveness), prints "STATUS <text>" lines for the tile and
// exits. The camera is released before exit. No image is ever written, logged or transmitted.
//
// Exit codes: 0 verified | 1 not recognised | 2 error (camera/models/data) | 3 paused after repeated
//             failures | 4 liveness check failed | 5 timed out / no face
#include "../win/win_common.h"
#include "../core/runners.h"
#include <cstdio>
#include <ctime>

static void Say(const std::string& s) { std::printf("STATUS %s\n", s.c_str()); std::fflush(stdout); }

static std::string NarrowPath(const std::wstring& p) {            // OpenCV opens models with narrow paths
    wchar_t sh[MAX_PATH * 2];
    DWORD n = GetShortPathNameW(p.c_str(), sh, MAX_PATH * 2);
    std::wstring use = (n && n < MAX_PATH * 2) ? std::wstring(sh) : p;
    int len = WideCharToMultiByte(CP_ACP, 0, use.c_str(), (int)use.size(), nullptr, 0, nullptr, nullptr);
    std::string s(len, 0); WideCharToMultiByte(CP_ACP, 0, use.c_str(), (int)use.size(), &s[0], len, nullptr, nullptr);
    return s;
}

int wmain(int argc, wchar_t** argv) {
    std::wstring sid; bool auth = false;
    for (int i = 1; i < argc; i++) {
        std::wstring a = argv[i];
        if (a == L"--authenticate") auth = true; else if (a == L"--sid" && i + 1 < argc) sid = argv[++i];
    }
    if (!auth || !fl::ValidSid(sid)) return fl::kExitError;

    fl::Config cfg = fl::LoadConfig();
    fl::LockoutState lk = fl::ReadLockout();
    long long now = (long long)time(nullptr);
    long long left = fl::PauseRemaining(lk, now, cfg.maxFails, cfg.pauseSec);
    if (left > 0) { Say("Paused after failed attempts. Use your PIN or password."); fl::Log("auth paused"); return fl::kExitPaused; }

    std::vector<fl::Embedding> refs;
    if (!fl::LoadTemplates(sid, refs)) { Say("Face data unavailable"); fl::Log("auth: templates unavailable"); return fl::kExitError; }

    wchar_t exe[MAX_PATH]; GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring dir(exe); dir = dir.substr(0, dir.find_last_of(L'\\'));
    fl::FaceEngine eng;
    if (!eng.Init(NarrowPath(dir + L"\\models\\face_detection_yunet_2023mar.onnx"),
                  NarrowPath(dir + L"\\models\\face_recognition_sface_2021dec.onnx"))) {
        Say("Face models unavailable"); fl::Log("auth: model load failed"); return fl::kExitError;
    }

    cv::VideoCapture cap;
    if (!fl::OpenWebcam(cap, cfg.camera)) { Say("Camera unavailable"); fl::Log("auth: camera open failed"); return fl::kExitError; }

    fl::RunHooks hooks; hooks.status = Say;
    fl::StepOut out;
    int code = fl::RunAuthentication(eng, cap, cfg, refs, hooks, &out);   // releases the camera

    if (code == fl::kExitOk) fl::WriteLockout(fl::OnSuccess());
    else if (out.countsAsFailure) fl::WriteLockout(fl::OnFailure(lk, now, cfg.maxFails, cfg.pauseSec));
    char b[64]; snprintf(b, sizeof b, "auth result=%d", code); fl::Log(b);
    return code;
}
