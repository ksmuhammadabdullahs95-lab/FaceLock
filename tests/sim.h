// Synthetic observation generators shared by the tests.
#pragma once
#include "../src/core/session.h"
#include "../src/core/enroll_session.h"
#include <random>

namespace sim {
using namespace fl;

inline Embedding RandomEmb(std::mt19937& g) {
    std::normal_distribution<float> n(0.f, 1.f); Embedding e{};
    double s = 0; for (auto& v : e) { v = n(g); s += v * v; }
    s = std::sqrt(s); for (auto& v : e) v /= (float)s; return e;
}
// Same person, different frame: cos(sample, base) ~ 0.78, cos(sample, sample) ~ 0.6 (like real SFace data)
inline Embedding Sample(const Embedding& base, std::mt19937& g, float noise = 0.8f) {
    Embedding n = RandomEmb(g), e{};
    for (int i = 0; i < kDim; i++) e[i] = base[i] + noise * n[i];
    return e;
}
// Geometry of a 3-D head: nose offset (yaw) and nose depth along the face (pitch) are free parameters.
inline Observation Face(double t, const Embedding& emb, float yaw, float pitch, float scale = 1.f, float cx = 320, float cy = 240) {
    Observation o; o.t = t; o.faceCount = 1; o.hasFace = true; o.score = 0.97f;
    o.faceW = 160 * scale; o.faceH = 190 * scale;
    float iod = 60 * scale;
    o.lm.eyeL = {cx - iod / 2, cy}; o.lm.eyeR = {cx + iod / 2, cy};
    o.lm.mouthL = {cx - 18 * scale, cy + 55 * scale}; o.lm.mouthR = {cx + 18 * scale, cy + 55 * scale};
    o.lm.nose = {cx + yaw * iod, cy + pitch * 55 * scale};
    o.hasEmb = true; o.emb = emb; o.sharpness = 120; o.brightness = 130; o.passiveSuspicion = 0.05f;
    return o;
}
constexpr float kPitch0 = 0.55f;

// A cooperative live person: reads the prompt and performs it.
inline void LivePose(const std::string& msg, float& yaw, float& pitch) {
    yaw = 0; pitch = kPitch0;
    if (msg.find("left") != std::string::npos)  yaw = 0.22f;
    if (msg.find("right") != std::string::npos) yaw = -0.22f;
    if (msg.find("up") != std::string::npos)    pitch = kPitch0 - 0.20f;
    if (msg.find("down") != std::string::npos)  pitch = kPitch0 + 0.20f;
}
}  // namespace sim
