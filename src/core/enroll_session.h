// Guided "move your head in a circle" enrollment (portable, unit tested).
//
// Phases: [Verify (improve mode only)] -> Center (frontal samples, fixes the baseline pose)
//         -> Circle (samples bucketed into 16 pose sectors; ring segments light up as each is covered).
#pragma once
#include "liveness.h"
#include "types.h"
#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

namespace fl {

struct EnrollParams {
    int sectors = 16, minSectors = 10, centerNeed = 4, minSamples = 14, maxSamples = 26;
    float minFacePx = 110, minScore = 0.90f, minSharp = 20.f, minBright = 45.f, maxBright = 225.f;
    float sameThreshold = 0.30f;      // every sample must resemble the first frontal sample
    float minMag = 0.10f;             // pose distance from the baseline needed to count for a sector
    float yawScale = 1.0f, pitchScale = 0.7f;
    double minGapSec = 0.30, timeoutSec = 90;
    float suspicionVeto = 0.80f;
    // improve mode
    bool improve = false;
    std::vector<Embedding> existing;
    float verifyThreshold = 0.45f;    // the current face must match existing data first
    float improveMatch = 0.50f;       // every new sample must also resemble existing data
    float dedupe = 0.95f;             // skip near-duplicate samples
    int maxRejects = 12;
};

struct EnrollState {
    bool done = false, failed = false, accepted = false;
    std::string message;
    float progress = 0;               // 0..1
    uint32_t sectorMask = 0;
    int sectorsCovered = 0, samples = 0;
    bool hasAngle = false; float angle = 0;   // radians, direction of the current head offset (for UI)
};

class EnrollSession {
public:
    EnrollSession(const EnrollParams& p, double t0) : p_(p), t0_(t0) { if (p_.improve) phase_ = Phase::Verify; }

    EnrollState Feed(const Observation& o) {
        if (done_) return Snap(false);
        if (o.t - t0_ > p_.timeoutSec) return Finish(false, "Enrollment timed out. Please try again.");
        if (failedImprove_) return Finish(false, "This doesn't look like the enrolled face.");
        std::string why = Quality(o);
        if (!why.empty()) { Msg(why); consecVerify_ = 0; return Snap(false); }
        Pose pose = EstimatePose(o.lm);
        if (!pose.ok || !o.hasEmb) { Msg("Face the camera"); return Snap(false); }

        if (phase_ == Phase::Verify) {
            if (BestMatch(o.emb, p_.existing) >= p_.verifyThreshold) {
                if (++consecVerify_ >= 3) { phase_ = Phase::Center; Msg("Verified. Keep still..."); }
                else Msg("Verifying it's you...");
            } else { consecVerify_ = 0; if (++rejects_ >= p_.maxRejects * 2) return Finish(false, "This doesn't look like the enrolled face."); Msg("Verifying it's you..."); }
            return Snap(false);
        }

        bool gap = o.t - lastAccept_ >= p_.minGapSec;
        if (phase_ == Phase::Center) {
            if (std::fabs(pose.yaw) > 0.18f) { Msg("Look straight at the camera"); return Snap(false); }
            Msg("Position your face in the circle");
            if (gap && Consistent(o)) {
                Accept(o); base_.yaw += pose.yaw; base_.pitch += pose.pitch; centerN_++;
                if (centerN_ >= p_.centerNeed) {
                    base_.yaw /= centerN_; base_.pitch /= centerN_; base_.ok = true;
                    phase_ = Phase::Circle; Msg("Now slowly move your head in a circle");
                }
            }
            return Snap(gap);
        }

        // Circle
        float dx = (pose.yaw - base_.yaw) / p_.yawScale, dy = (pose.pitch - base_.pitch) / p_.pitchScale;
        float mag = std::sqrt(dx * dx + dy * dy);
        angle_ = std::atan2(dy, dx); if (angle_ < 0) angle_ += 6.2831853f; hasAngle_ = mag >= p_.minMag * 0.6f;
        Msg("Slowly move your head in a circle");
        if (gap && mag >= p_.minMag && (int)samples_.size() < p_.maxSamples) {
            int sec = (int)(angle_ / 6.2831853f * p_.sectors) % p_.sectors;
            if (!(mask_ & (1u << sec)) && Consistent(o)) { Accept(o); mask_ |= (1u << sec); }
        }
        if (Covered() >= p_.minSectors && (int)samples_.size() >= p_.minSamples) return Finish(true, "Face registered");
        return Snap(false);
    }

    const std::vector<Embedding>& samples() const { return samples_; }
    int Covered() const { int c = 0; for (int i = 0; i < p_.sectors; i++) if (mask_ & (1u << i)) c++; return c; }

private:
    enum class Phase { Verify, Center, Circle };
    void Msg(const std::string& m) { msg_ = m; }

    std::string Quality(const Observation& o) {
        if (!o.hasFace || o.faceCount == 0) return "No face found";
        if (o.faceCount > 1) return "Only one person in view, please";
        if (o.score < p_.minScore) return "Look at the camera";
        if (o.faceW < p_.minFacePx) return "Move a little closer";
        if (o.brightness < p_.minBright) return "Too dark - find more light";
        if (o.brightness > p_.maxBright) return "Too bright - reduce glare";
        if (o.sharpness < p_.minSharp) return "Hold still";
        if (o.passiveSuspicion >= p_.suspicionVeto) return "Use your real face, not a photo or screen";
        return "";
    }
    bool Consistent(const Observation& o) {
        if (!samples_.empty() && Cosine(o.emb, samples_[0]) < p_.sameThreshold) return false;
        if (p_.improve) {
            if (BestMatch(o.emb, p_.existing) < p_.improveMatch) { ++rejects_; if (rejects_ >= p_.maxRejects * 4) failedImprove_ = true; return false; }
            if (BestMatch(o.emb, p_.existing) >= p_.dedupe) return false;
        }
        if (!samples_.empty() && BestMatch(o.emb, samples_) >= p_.dedupe) return false;
        return true;
    }
    void Accept(const Observation& o) { samples_.push_back(o.emb); lastAccept_ = o.t; accepted_ = true; }
    EnrollState Finish(bool ok, const std::string& m) { done_ = true; ok_ = ok; msg_ = m; EnrollState s = Snap(false); s.done = true; s.failed = !ok; return s; }
    EnrollState Snap(bool) {
        EnrollState s; s.done = done_; s.failed = done_ && !ok_; s.accepted = accepted_; accepted_ = false;
        s.message = failedImprove_ && !done_ ? "This doesn't look like the enrolled face." : msg_;
        s.sectorMask = mask_; s.sectorsCovered = Covered(); s.samples = (int)samples_.size();
        float c = std::min(1.f, (float)centerN_ / (float)p_.centerNeed);
        float r = std::min(1.f, (float)Covered() / (float)p_.minSectors);
        s.progress = done_ && ok_ ? 1.f : 0.2f * c + 0.8f * r;
        s.hasAngle = hasAngle_ && phase_ == Phase::Circle; s.angle = angle_;
        return s;
    }

    EnrollParams p_;
    double t0_, lastAccept_ = -10;
    Phase phase_ = Phase::Center;
    bool done_ = false, ok_ = false, accepted_ = false, hasAngle_ = false, failedImprove_ = false;
    std::string msg_ = "Position your face in the circle";
    std::vector<Embedding> samples_;
    Pose base_;
    int centerN_ = 0, consecVerify_ = 0, rejects_ = 0;
    uint32_t mask_ = 0;
    float angle_ = 0;
};

}  // namespace fl
