// Camera loops shared by FaceLockAuth.exe (sign-in screen) and the FaceLock app (test / enroll).
// The camera is always released before the function returns.
#pragma once
#include "config.h"
#include "engine.h"
#include "enroll_session.h"
#include "session.h"
#include <atomic>
#include <algorithm>
#include <chrono>
#include <functional>
#include <cstdlib>

namespace fl {

enum ExitCode { kExitOk = 0, kExitNotRecognized = 1, kExitError = 2, kExitPaused = 3, kExitLiveness = 4, kExitTimeout = 5 };

struct RunHooks {
    std::function<void(const std::string&)> status;                              // short user-facing text
    std::function<void(const cv::Mat&, const Observation&, const void*)> frame;   // preview (GUI only)
    const std::atomic<bool>* cancel = nullptr;
};

// Opens the built-in/USB webcam. DirectShow first (fast), Media Foundation as fallback.
inline bool OpenWebcam(cv::VideoCapture& cap, int preferred) {
#ifdef _WIN32
    _putenv_s("OPENCV_VIDEOIO_MSMF_ENABLE_HW_TRANSFORMS", "0");   // avoids a multi-second MSMF start-up delay
#endif
    int idx[] = {preferred, 0, 1, 2};
    for (int api : {(int)cv::CAP_DSHOW, (int)cv::CAP_MSMF}) {
        for (int i : idx) {
            if (cap.open(i, api)) { cap.set(cv::CAP_PROP_FRAME_WIDTH, 640); cap.set(cv::CAP_PROP_FRAME_HEIGHT, 480); return true; }
        }
    }
    return false;
}

inline double NowSec() {
    using namespace std::chrono;
    return duration_cast<duration<double>>(steady_clock::now().time_since_epoch()).count();
}

// Reads frames; returns false if the camera never delivers a usable (non-black) picture.
inline bool WarmUp(cv::VideoCapture& cap, cv::Mat& frame, const RunHooks& h) {
    int ok = 0, bad = 0;
    for (int i = 0; i < 90 && ok < 6; i++) {
        if (h.cancel && *h.cancel) return false;
        if (!cap.read(frame) || frame.empty()) { if (++bad > 45) return false; continue; }
        if (MeanLuma(frame) > 3.0) ok++; else if (++bad > 60) return false;   // camera covered / shutter closed
    }
    return ok >= 3;
}

inline int RunAuthentication(FaceEngine& eng, cv::VideoCapture& cap, const Config& cfg,
                             const std::vector<Embedding>& refs, const RunHooks& h, StepOut* finalOut = nullptr) {
    cv::Mat frame;
    if (!WarmUp(cap, frame, h)) { cap.release(); if (h.status) h.status("Camera unavailable"); return kExitError; }
    AuthSession sess(AuthParams::From(cfg), refs, NowSec(), (uint32_t)(NowSec() * 1e6) | 1u);
    std::string lastMsg; int readFails = 0; StepOut out;
    for (;;) {
        if (h.cancel && *h.cancel) { cap.release(); return kExitError; }
        if (!cap.read(frame) || frame.empty()) {
            if (++readFails > 60) { cap.release(); if (h.status) h.status("Camera unavailable"); return kExitError; }
            continue;
        }
        readFails = 0;
        Observation o;
        eng.Analyze(frame, NowSec(), cfg.lightingNormalize, true, o);
        out = sess.Feed(o);
        if (h.frame) h.frame(frame, o, &out);
        if (h.status && out.message != lastMsg) { lastMsg = out.message; h.status(out.message); }
        if (out.result != Result::Running) break;
    }
    cap.release();                                   // camera off immediately
    if (finalOut) *finalOut = out;
    if (out.result == Result::Success) return kExitOk;
    switch (out.reason) {
    case Reason::NotRecognized:  return kExitNotRecognized;
    case Reason::LivenessFailed: return kExitLiveness;
    default:                     return kExitTimeout;
    }
}

// Returns true when enrollment completed; samples are written to `out`.
inline bool RunEnrollment(FaceEngine& eng, cv::VideoCapture& cap, const Config& cfg, const EnrollParams& ep,
                          const RunHooks& h, std::vector<Embedding>& out, std::string& error) {
    cv::Mat frame;
    if (!WarmUp(cap, frame, h)) { cap.release(); error = "Camera unavailable"; return false; }
    EnrollSession sess(ep, NowSec());
    int readFails = 0;
    for (;;) {
        if (h.cancel && *h.cancel) { cap.release(); error = "Cancelled"; return false; }
        if (!cap.read(frame) || frame.empty()) { if (++readFails > 60) { cap.release(); error = "Camera unavailable"; return false; } continue; }
        readFails = 0;
        Observation o;
        eng.Analyze(frame, NowSec(), cfg.lightingNormalize, true, o);
        EnrollState st = sess.Feed(o);
        if (h.frame) h.frame(frame, o, &st);
        if (h.status) h.status(st.message);
        if (st.done) {
            cap.release();
            if (st.failed) { error = st.message; return false; }
            out = sess.samples(); return true;
        }
    }
}

}  // namespace fl
