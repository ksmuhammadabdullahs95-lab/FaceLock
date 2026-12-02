// Sign-in decision logic (portable, unit tested). One AuthSession == one scan attempt.
//
//   Identify : the live face must match an enrolled template on `frames` consecutive frontal frames.
//   Challenge: (Strict, or Adaptive when passive checks look suspicious) the person must follow
//              `steps` random head-movement prompts while the face keeps matching. A photo cannot move
//              its nose relative to its eyes and a recording cannot know the random prompts.
#pragma once
#include "config.h"
#include "liveness.h"
#include "types.h"
#include <algorithm>
#include <utility>
#include <cstdint>
#include <string>
#include <vector>

namespace fl {

struct AuthParams {
    float threshold = 0.45f, relaxed = 0.30f;
    int frames = 3;
    double timeoutSec = 12;
    int minFacePx = 90;
    LivenessMode mode = LivenessMode::Strict;
    int steps = 2;
    float yawDelta = 0.12f, pitchDelta = 0.14f;
    double stepTimeoutSec = 4.5;
    float maxIdentityYaw = 0.22f;
    float minScore = 0.80f;
    float suspicionVeto = 0.80f;      // passive checks that strongly indicate a print/screen
    float adaptiveSuspicion = 0.35f;  // Adaptive mode: challenge when average suspicion is above this
    int maxIdentityBreaks = 3;
    int maxMismatchFrames = 20;
    int maxVetoFrames = 8;
    static AuthParams From(const Config& c) {
        AuthParams p; p.threshold = c.threshold; p.relaxed = c.relaxedThreshold; p.frames = c.frames;
        p.timeoutSec = c.timeoutSec; p.minFacePx = c.minFacePx; p.mode = c.liveness; p.steps = c.challengeSteps;
        return p;
    }
};

enum class Result { Running, Success, Failed };
enum class Reason { None, NoFace, NotRecognized, LivenessFailed, Timeout };

struct StepOut {
    Result result = Result::Running;
    Reason reason = Reason::None;
    std::string message;        // short text for the sign-in tile
    bool countsAsFailure = false;  // should this feed the lockout counter?
    bool challenging = false;
};

class AuthSession {
public:
    AuthSession(const AuthParams& p, std::vector<Embedding> refs, double t0, uint32_t seed = 12345u)
        : p_(p), refs_(std::move(refs)), t0_(t0), rng_(seed ? seed : 1u) {}

    StepOut Feed(const Observation& o) {
        if (done_) return last_;
        if (o.t - t0_ > p_.timeoutSec) return Fail(mismatches_ >= 3 ? Reason::NotRecognized : (vetoes_ ? Reason::LivenessFailed : Reason::NoFace),
                                                   mismatches_ >= 3 || vetoes_ >= 3, "Face sign-in timed out. Use your PIN or password.");
        return phase_ == Phase::Identify ? Identify(o) : Challenge(o);
    }
    bool Done() const { return done_; }
    bool InChallenge() const { return phase_ == Phase::Challenge; }
    bool WantsEmbedding() const { return true; }

private:
    enum class Phase { Identify, Challenge };

    StepOut Run(const std::string& m) { StepOut s; s.message = m; s.challenging = phase_ == Phase::Challenge; last_ = s; return s; }
    StepOut Fail(Reason r, bool count, const std::string& m) {
        done_ = true; StepOut s; s.result = Result::Failed; s.reason = r; s.countsAsFailure = count; s.message = m; last_ = s; return s;
    }
    StepOut Ok() { done_ = true; StepOut s; s.result = Result::Success; s.message = "Recognized"; last_ = s; return s; }

    uint32_t Rand() { rng_ ^= rng_ << 13; rng_ ^= rng_ >> 17; rng_ ^= rng_ << 5; return rng_; }

    StepOut Identify(const Observation& o) {
        bool ambiguous = o.faceCount > 1 && o.secondaryRatio > 0.5f;
        if (!o.hasFace || o.score < p_.minScore) { consecutive_ = 0; poses_.clear(); return Run("Looking for you..."); }
        if (ambiguous) { consecutive_ = 0; poses_.clear(); return Run("Only one person, please"); }
        if (o.faceW < (float)p_.minFacePx) { consecutive_ = 0; poses_.clear(); return Run("Move a little closer"); }
        Pose pose = EstimatePose(o.lm);
        if (!pose.ok || std::fabs(pose.yaw) > p_.maxIdentityYaw) { consecutive_ = 0; poses_.clear(); return Run("Face the camera"); }
        if (o.passiveSuspicion >= p_.suspicionVeto) {
            consecutive_ = 0; poses_.clear();
            if (++vetoes_ >= p_.maxVetoFrames) return Fail(Reason::LivenessFailed, true, "Could not verify a live face.");
            return Run("Could not verify a live face");
        }
        if (!o.hasEmb) return Run("Looking for you...");
        float best = BestMatch(o.emb, refs_);
        if (best >= p_.threshold) {
            consecutive_++; poses_.push_back(pose); suspicionSum_ += o.passiveSuspicion; suspicionN_++;
            if (consecutive_ >= p_.frames) return BeginChallengeOrSucceed(o.t);
            return Run("Recognizing...");
        }
        consecutive_ = 0; poses_.clear(); mismatches_++;
        if (mismatches_ >= p_.maxMismatchFrames) return Fail(Reason::NotRecognized, true, "Face not recognized. Use your PIN or password.");
        return Run("Looking for you...");
    }

    StepOut BeginChallengeOrSucceed(double t) {
        float avgSusp = suspicionN_ ? suspicionSum_ / suspicionN_ : 0.f;
        bool challenge = p_.mode == LivenessMode::Strict || (p_.mode == LivenessMode::Adaptive && avgSusp >= p_.adaptiveSuspicion);
        if (!challenge) return Ok();
        base_ = Pose();
        for (auto& q : poses_) { base_.yaw += q.yaw; base_.pitch += q.pitch; }
        base_.yaw /= (float)poses_.size(); base_.pitch /= (float)poses_.size(); base_.ok = true;
        for (int i = 0; i < p_.steps; i++) {
            Dir d; do { d = (Dir)(Rand() % 4); } while (i > 0 && d == dirs_.back());
            dirs_.push_back(d);
        }
        phase_ = Phase::Challenge; step_ = 0; stepStart_ = t; waitCenter_ = false; hold_ = 0;
        return Run(DirText(dirs_[0]));
    }

    StepOut Challenge(const Observation& o) {
        if (o.t - stepStart_ > p_.stepTimeoutSec)
            return Fail(Reason::LivenessFailed, true, "Liveness check not completed. Use your PIN or password.");
        if (!o.hasFace) return Run(waitCenter_ ? "Face the camera" : DirText(dirs_[step_]));
        if (o.hasEmb && BestMatch(o.emb, refs_) < p_.relaxed) {
            if (++identityBreaks_ >= p_.maxIdentityBreaks) return Fail(Reason::LivenessFailed, true, "Face changed during the check.");
        }
        Pose pose = EstimatePose(o.lm);
        if (!pose.ok) return Run(DirText(dirs_[step_]));
        if (waitCenter_) {
            if (std::fabs(pose.yaw - base_.yaw) < 0.5f * p_.yawDelta && std::fabs(pose.pitch - base_.pitch) < 0.5f * p_.pitchDelta) {
                waitCenter_ = false; stepStart_ = o.t; hold_ = 0; return Run(DirText(dirs_[step_]));
            }
            return Run("Face the camera");
        }
        float prog = DirProgress(dirs_[step_], base_, pose);
        if (prog >= DirNeeded(dirs_[step_], p_.yawDelta, p_.pitchDelta)) {
            if (++hold_ >= 2) {                                   // debounce single-frame landmark glitches
                hold_ = 0;
                if (++step_ >= (int)dirs_.size()) return Ok();
                waitCenter_ = true; stepStart_ = o.t;
                return Run("Face the camera");
            }
        } else hold_ = 0;
        return Run(DirText(dirs_[step_]));
    }

    AuthParams p_;
    std::vector<Embedding> refs_;
    double t0_;
    uint32_t rng_;
    Phase phase_ = Phase::Identify;
    bool done_ = false;
    StepOut last_;
    int consecutive_ = 0, mismatches_ = 0, vetoes_ = 0, identityBreaks_ = 0;
    std::vector<Pose> poses_;
    float suspicionSum_ = 0; int suspicionN_ = 0;
    Pose base_;
    std::vector<Dir> dirs_;
    int step_ = 0, hold_ = 0;
    double stepStart_ = 0;
    bool waitCenter_ = false;
};

}  // namespace fl
