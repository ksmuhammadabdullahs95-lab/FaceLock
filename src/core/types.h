// Portable (no Windows, no OpenCV) data types shared by the matcher, liveness and sessions.
#pragma once
#include <array>
#include <cmath>
#include <string>
#include <vector>

namespace fl {

constexpr int kDim = 128;                    // SFace embedding size
using Embedding = std::array<float, kDim>;

struct Pt { float x = 0, y = 0; };

// Landmarks in IMAGE coordinates: eyeL is the eye on the left side of the image
// (the person's right eye), eyeR on the right side. YuNet outputs them in this order.
struct Landmarks { Pt eyeL, eyeR, nose, mouthL, mouthR; };

// Everything the sessions need to know about one camera frame.
struct Observation {
    double t = 0;                // seconds, monotonic
    int faceCount = 0;           // faces detected in the frame
    float secondaryRatio = 0;    // area of 2nd-largest face / largest face
    bool hasFace = false;        // largest face passed the detector's score threshold
    float score = 0;             // detector confidence
    float faceW = 0, faceH = 0;  // pixels
    Landmarks lm;
    bool hasEmb = false;
    Embedding emb{};
    float sharpness = 100;       // variance of Laplacian on the face crop
    float brightness = 128;      // mean luma of the face crop
    float passiveSuspicion = 0;  // 0 = looks like a live face, 1 = looks like print/screen
};

inline float Cosine(const Embedding& a, const Embedding& b) {
    double d = 0, na = 0, nb = 0;
    for (int i = 0; i < kDim; i++) { d += (double)a[i] * b[i]; na += (double)a[i] * a[i]; nb += (double)b[i] * b[i]; }
    if (na <= 0 || nb <= 0) return -1.f;
    return (float)(d / (std::sqrt(na) * std::sqrt(nb)));
}
inline float BestMatch(const Embedding& e, const std::vector<Embedding>& refs) {
    float best = -1.f;
    for (auto& r : refs) { float c = Cosine(e, r); if (c > best) best = c; }
    return best;
}

}  // namespace fl
