// Portable configuration parser (INI-like). Values are clamped to safe ranges so that a damaged or
// tampered file can never make authentication dangerously permissive.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sstream>
#include <string>

namespace fl {

enum class LivenessMode { Passive, Adaptive, Strict };

struct Config {
    float threshold = 0.45f;        // cosine similarity to accept identity (0.35 - 0.80)
    float relaxedThreshold = 0.30f; // identity check while the head is turned during a challenge
    int   frames = 3;               // consecutive matching frames
    int   timeoutSec = 12;          // total scan budget
    int   camera = 0;
    int   minFacePx = 90;
    int   maxFails = 5;
    int   pauseSec = 300;
    LivenessMode liveness = LivenessMode::Strict;
    int   challengeSteps = 2;       // random head-pose steps in Strict mode
    bool  lightingNormalize = true;
};

inline std::string Trim(std::string s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}
inline std::string Lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
template <class T> T Clamp(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }

inline Config ParseConfig(const std::string& text) {
    Config c; std::istringstream in(text); std::string line;
    while (std::getline(in, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') continue;
        size_t eq = line.find('='); if (eq == std::string::npos) continue;
        std::string k = Lower(Trim(line.substr(0, eq))), v = Trim(line.substr(eq + 1));
        double n = atof(v.c_str());
        if (k == "threshold") c.threshold = (float)n;
        else if (k == "relaxed_threshold") c.relaxedThreshold = (float)n;
        else if (k == "frames") c.frames = (int)n;
        else if (k == "timeout_seconds") c.timeoutSec = (int)n;
        else if (k == "camera_index") c.camera = (int)n;
        else if (k == "min_face_px") c.minFacePx = (int)n;
        else if (k == "max_failed_scans") c.maxFails = (int)n;
        else if (k == "pause_seconds") c.pauseSec = (int)n;
        else if (k == "challenge_steps") c.challengeSteps = (int)n;
        else if (k == "lighting_normalize") c.lightingNormalize = (n != 0);
        else if (k == "liveness") {
            std::string l = Lower(v);
            c.liveness = (l == "passive") ? LivenessMode::Passive : (l == "adaptive") ? LivenessMode::Adaptive : LivenessMode::Strict;
        }
    }
    c.threshold = Clamp(c.threshold, 0.35f, 0.80f);
    c.relaxedThreshold = Clamp(c.relaxedThreshold, 0.25f, c.threshold);
    c.frames = Clamp(c.frames, 2, 10);
    c.timeoutSec = Clamp(c.timeoutSec, 5, 30);
    c.camera = Clamp(c.camera, 0, 9);
    c.minFacePx = Clamp(c.minFacePx, 60, 400);
    c.maxFails = Clamp(c.maxFails, 3, 20);
    c.pauseSec = Clamp(c.pauseSec, 30, 3600);
    c.challengeSteps = Clamp(c.challengeSteps, 1, 3);
    return c;
}

inline std::string DefaultConfigText() {
    return
        "[facelock]\r\n"
        "; Identity threshold (cosine similarity, 0.35-0.80). Higher = stricter, fewer false accepts.\r\n"
        "threshold=0.45\r\n"
        "; liveness: strict = random head-turn challenge every time (resists recorded video)\r\n"
        ";           adaptive = challenge only when passive checks look suspicious\r\n"
        ";           passive = no challenge (weakest; not recommended)\r\n"
        "liveness=strict\r\n"
        "challenge_steps=2\r\n"
        "frames=3\r\n"
        "timeout_seconds=12\r\n"
        "camera_index=0\r\n"
        "min_face_px=90\r\n"
        "lighting_normalize=1\r\n"
        "max_failed_scans=5\r\n"
        "pause_seconds=300\r\n";
}

}  // namespace fl
