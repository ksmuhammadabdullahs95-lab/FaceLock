// Landmark based liveness geometry (portable).
//
// Idea: a flat photo or a video on a flat screen cannot change the *relative* position of the nose
// tip with respect to the eyes/mouth when it is tilted or moved (everything scales together), but a
// real 3-D head does. We measure yaw/pitch proxies normalised by face geometry and ask the person to
// turn toward a random direction. A recording cannot know the random direction in advance.
#pragma once
#include "types.h"
#include <cmath>

namespace fl {

struct Pose { float yaw = 0, pitch = 0; bool ok = false; };

// yaw   > 0 : nose shifted toward the image-right (the person turned to THEIR left)
// pitch > 0 : nose shifted toward the mouth (the person looks down)
inline Pose EstimatePose(const Landmarks& lm) {
    Pose p;
    float ex = lm.eyeR.x - lm.eyeL.x, ey = lm.eyeR.y - lm.eyeL.y;
    float iod = std::sqrt(ex * ex + ey * ey);
    if (iod < 8.f) return p;
    float ux = ex / iod, uy = ey / iod;          // along the eye line (roll compensated)
    float vx = -uy, vy = ux;                      // perpendicular, pointing down the face
    Pt em{(lm.eyeL.x + lm.eyeR.x) / 2, (lm.eyeL.y + lm.eyeR.y) / 2};
    Pt mm{(lm.mouthL.x + lm.mouthR.x) / 2, (lm.mouthL.y + lm.mouthR.y) / 2};
    float nx = lm.nose.x - em.x, ny = lm.nose.y - em.y;
    float mx = mm.x - em.x, my = mm.y - em.y;
    float mouthDown = mx * vx + my * vy;
    if (mouthDown < 4.f) return p;                // degenerate / upside down
    p.yaw = (nx * ux + ny * uy) / iod;
    p.pitch = (nx * vx + ny * vy) / mouthDown;
    p.ok = true;
    return p;
}

enum class Dir { Left, Right, Up, Down };

inline const char* DirText(Dir d) {
    switch (d) {
    case Dir::Left:  return "Slowly turn your head to the left";
    case Dir::Right: return "Slowly turn your head to the right";
    case Dir::Up:    return "Slowly tilt your head up";
    default:         return "Slowly tilt your head down";
    }
}

// Signed movement of `cur` away from `base` in the requested direction (>= delta => satisfied).
inline float DirProgress(Dir d, const Pose& base, const Pose& cur) {
    switch (d) {
    case Dir::Left:  return  (cur.yaw - base.yaw);
    case Dir::Right: return -(cur.yaw - base.yaw);
    case Dir::Up:    return -(cur.pitch - base.pitch);
    default:         return  (cur.pitch - base.pitch);
    }
}
inline float DirNeeded(Dir d, float yawDelta, float pitchDelta) {
    return (d == Dir::Left || d == Dir::Right) ? yawDelta : pitchDelta;
}

}  // namespace fl
