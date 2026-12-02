#include "check.h"
#include "sim.h"
#include "../src/core/lockout.h"

using namespace fl; using namespace sim;

TEST(config_parsing_and_clamping) {
    Config c = ParseConfig("[facelock]\nthreshold=0.10\nframes=99\nliveness=passive\ntimeout_seconds=1\nmin_face_px=5\n");
    CHECK(c.threshold >= 0.35f);              // cannot be loosened below the safe floor
    CHECK(c.frames == 10); CHECK(c.timeoutSec == 5); CHECK(c.minFacePx == 60);
    CHECK(c.liveness == LivenessMode::Passive);
    Config d = ParseConfig(DefaultConfigText());
    CHECK(d.liveness == LivenessMode::Strict); CHECK(d.challengeSteps == 2); CHECK(d.threshold == 0.45f);
    Config e = ParseConfig("garbage\n=\nthreshold=abc\n");
    CHECK(e.threshold >= 0.35f);
}

TEST(cosine_and_best_match) {
    std::mt19937 g(1); Embedding a = RandomEmb(g), b = RandomEmb(g);
    CHECK(std::fabs(Cosine(a, a) - 1.f) < 1e-4);
    CHECK(std::fabs(Cosine(a, b)) < 0.35f);
    std::vector<Embedding> refs{b, a};
    CHECK(BestMatch(a, refs) > 0.99f);
    Embedding z{}; CHECK(Cosine(z, a) == -1.f);
}

TEST(lockout_policy) {
    LockoutState s; long long now = 1000;
    for (int i = 0; i < 4; i++) s = OnFailure(s, now, 5, 300);
    CHECK(PauseRemaining(s, now, 5, 300) == 0);
    s = OnFailure(s, now, 5, 300);                      // 5th failure -> paused
    CHECK(PauseRemaining(s, now, 5, 300) == 300);
    CHECK(PauseRemaining(s, now + 301, 5, 300) == 0);
    s = OnFailure(s, now + 301, 5, 300);                // 6th failure doubles the pause
    CHECK(PauseRemaining(s, now + 301, 5, 300) == 600);
    CHECK(PauseRemaining(s, now - 5000, 5, 300) > 0);   // clock rolled back: stays paused
    for (int i = 0; i < 30; i++) s = OnFailure(s, now + 1000 + i, 5, 300);
    CHECK(PauseSeconds(s, 5, 300) <= 3600);
    CHECK(OnSuccess().fails == 0);
    LockoutState p = ParseLockout(SerializeLockout(s)); CHECK(p.fails == s.fails && p.last == s.last);
    CHECK(ParseLockout("junk").fails == 0);
}

TEST(pose_estimation_distinguishes_3d_from_photo) {
    std::mt19937 g(2); Embedding e = RandomEmb(g);
    Pose front = EstimatePose(Face(0, e, 0.f, kPitch0).lm);
    Pose turned = EstimatePose(Face(0, e, 0.22f, kPitch0).lm);
    CHECK(front.ok && turned.ok);
    CHECK(turned.yaw - front.yaw > 0.2f);
    // A photo tilted/moved/zoomed keeps the nose at the same relative position: pose must not change.
    Pose photo = EstimatePose(Face(0, e, 0.f, kPitch0, 0.6f, 200, 300).lm);
    CHECK(std::fabs(photo.yaw - front.yaw) < 0.01f && std::fabs(photo.pitch - front.pitch) < 0.01f);
    // In-plane roll must not look like a head turn.
    Landmarks r = Face(0, e, 0.f, kPitch0).lm; float a = 0.35f, c = std::cos(a), s = std::sin(a);
    auto rot = [&](Pt& p) { float x = p.x - 320, y = p.y - 240; p.x = 320 + c * x - s * y; p.y = 240 + s * x + c * y; };
    rot(r.eyeL); rot(r.eyeR); rot(r.nose); rot(r.mouthL); rot(r.mouthR);
    Pose rolled = EstimatePose(r); CHECK(std::fabs(rolled.yaw - front.yaw) < 0.02f);
    CHECK(!EstimatePose(Landmarks()).ok);
}

static AuthParams P(LivenessMode m, int steps = 2) { AuthParams p; p.mode = m; p.steps = steps; return p; }

// Runs a cooperative live person against a session; returns the final output.
static StepOut RunLive(AuthSession& s, const Embedding& emb, std::mt19937& g, int* challengesSeen = nullptr, double maxT = 30) {
    std::string msg = "Looking for you..."; StepOut out; float yaw, pitch; int cs = 0;
    for (double t = 0; t < maxT; t += 0.05) {
        LivePose(msg, yaw, pitch);
        if (msg.rfind("Slowly", 0) != 0 && msg != "Face the camera") { yaw = 0; pitch = kPitch0; }
        out = s.Feed(Face(t, Sample(emb, g), yaw, pitch));
        if (out.message != msg && out.message.rfind("Slowly", 0) == 0) cs++;
        msg = out.message;
        if (out.result != Result::Running) break;
    }
    if (challengesSeen) *challengesSeen = cs;
    return out;
}

TEST(strict_live_person_succeeds) {
    std::mt19937 g(3);
    for (uint32_t seed = 1; seed <= 25; seed++) {
        Embedding e = RandomEmb(g); std::vector<Embedding> refs{Sample(e, g), Sample(e, g), Sample(e, g)};
        AuthSession s(P(LivenessMode::Strict), refs, 0, seed);
        int cs = 0; StepOut o = RunLive(s, e, g, &cs);
        CHECK(o.result == Result::Success); CHECK(cs >= 2);
    }
}

TEST(strict_photo_is_rejected) {
    std::mt19937 g(4);
    for (uint32_t seed = 1; seed <= 10; seed++) {
        Embedding e = RandomEmb(g); std::vector<Embedding> refs{Sample(e, g), Sample(e, g)};
        AuthSession s(P(LivenessMode::Strict), refs, 0, seed);
        StepOut out;
        for (double t = 0; t < 30; t += 0.05) {          // photo: perfect identity, pose never changes (zoom/shift only)
            float sc = 1.f + 0.1f * std::sin(t * 2), cx = 320 + 20 * std::sin(t * 3);
            out = s.Feed(Face(t, Sample(e, g, 0.2f), 0.f, kPitch0, sc, cx, 240));
            if (out.result != Result::Running) break;
        }
        CHECK(out.result == Result::Failed); CHECK(out.reason == Reason::LivenessFailed); CHECK(out.countsAsFailure);
    }
}

TEST(strict_replayed_video_cannot_follow_random_prompts) {
    std::mt19937 g(5); int succ = 0, total = 40;
    for (int seed = 1; seed <= total; seed++) {
        Embedding e = RandomEmb(g); std::vector<Embedding> refs{Sample(e, g), Sample(e, g)};
        AuthSession s(P(LivenessMode::Strict), refs, 0, seed * 7919);
        StepOut out;
        // pre-recorded video: the person turns left, right, up, down in a fixed 8-second loop
        for (double t = 0; t < 30; t += 0.05) {
            double ph = std::fmod(t, 8.0); float yaw = 0, pitch = kPitch0;
            if (ph > 1 && ph < 2) yaw = 0.22f; else if (ph > 3 && ph < 4) yaw = -0.22f;
            else if (ph > 5 && ph < 6) pitch = kPitch0 - 0.2f; else if (ph > 7 && ph < 8) pitch = kPitch0 + 0.2f;
            out = s.Feed(Face(t, Sample(e, g), yaw, pitch));
            if (out.result != Result::Running) break;
        }
        if (out.result == Result::Success) succ++;
    }
    std::printf("  replay attack success rate: %d/%d\n", succ, total);
    CHECK(succ <= total / 4);     // far below a live person's 100%; honest residual risk is documented
}

TEST(left_only_video_never_passes_two_step_challenge) {
    std::mt19937 g(6);
    for (int seed = 1; seed <= 40; seed++) {
        Embedding e = RandomEmb(g); std::vector<Embedding> refs{Sample(e, g)};
        AuthSession s(P(LivenessMode::Strict, 2), refs, 0, seed);
        StepOut out;
        for (double t = 0; t < 30; t += 0.05) {
            float yaw = std::fmod(t, 2.0) < 1.0 ? 0.22f : 0.f;
            out = s.Feed(Face(t, Sample(e, g), yaw, kPitch0));
            if (out.result != Result::Running) break;
        }
        CHECK(out.result != Result::Success);
    }
}

TEST(impostor_is_rejected_and_counts_as_failure) {
    std::mt19937 g(7); Embedding owner = RandomEmb(g), other = RandomEmb(g);
    AuthSession s(P(LivenessMode::Strict), {Sample(owner, g), Sample(owner, g)}, 0, 1);
    StepOut out; 
    for (double t = 0; t < 30; t += 0.05) { out = s.Feed(Face(t, Sample(other, g), 0, kPitch0)); if (out.result != Result::Running) break; }
    CHECK(out.result == Result::Failed); CHECK(out.reason == Reason::NotRecognized); CHECK(out.countsAsFailure);
}

TEST(identity_swap_during_challenge_is_rejected) {
    std::mt19937 g(8); Embedding owner = RandomEmb(g), other = RandomEmb(g);
    AuthSession s(P(LivenessMode::Strict), {Sample(owner, g), Sample(owner, g)}, 0, 9);
    std::string msg; StepOut out; float yaw, pitch; bool swapped = false;
    for (double t = 0; t < 30; t += 0.05) {
        LivePose(msg, yaw, pitch); if (msg.rfind("Slowly", 0) != 0) { yaw = 0; pitch = kPitch0; }
        if (s.InChallenge()) swapped = true;
        out = s.Feed(Face(t, Sample(swapped ? other : owner, g), yaw, pitch));
        msg = out.message; if (out.result != Result::Running) break;
    }
    CHECK(out.result == Result::Failed); CHECK(out.countsAsFailure);
}

TEST(no_face_times_out_without_counting_a_failure) {
    std::mt19937 g(9); Embedding e = RandomEmb(g);
    AuthParams p = P(LivenessMode::Strict); p.timeoutSec = 5;
    AuthSession s(p, {e}, 0, 1); StepOut out;
    for (double t = 0; t < 10; t += 0.1) { Observation o; o.t = t; out = s.Feed(o); if (out.result != Result::Running) break; }
    CHECK(out.result == Result::Failed); CHECK(out.reason == Reason::NoFace); CHECK(!out.countsAsFailure);
}

TEST(passive_and_adaptive_modes) {
    std::mt19937 g(10); Embedding e = RandomEmb(g); std::vector<Embedding> refs{Sample(e, g), Sample(e, g)};
    { AuthSession s(P(LivenessMode::Passive), refs, 0, 1); StepOut o; int n = 0;
      for (double t = 0; t < 5 && o.result == Result::Running; t += 0.05, n++) o = s.Feed(Face(t, Sample(e, g), 0, kPitch0));
      CHECK(o.result == Result::Success); CHECK(n <= 6); }
    { AuthSession s(P(LivenessMode::Adaptive), refs, 0, 1); StepOut o;
      for (double t = 0; t < 5 && o.result == Result::Running; t += 0.05) o = s.Feed(Face(t, Sample(e, g), 0, kPitch0));
      CHECK(o.result == Result::Success); CHECK(!s.InChallenge() || o.result == Result::Success); }
    { AuthSession s(P(LivenessMode::Adaptive), refs, 0, 1); StepOut o;       // suspicious but below veto
      for (double t = 0; t < 1 && o.result == Result::Running; t += 0.05) { Observation f = Face(t, Sample(e, g), 0, kPitch0); f.passiveSuspicion = 0.5f; o = s.Feed(f); }
      CHECK(s.InChallenge()); }
}

TEST(passive_veto_blocks_obvious_fakes) {
    std::mt19937 g(11); Embedding e = RandomEmb(g); AuthSession s(P(LivenessMode::Passive), {e}, 0, 1); StepOut o;
    for (double t = 0; t < 5 && o.result == Result::Running; t += 0.05) { Observation f = Face(t, Sample(e, g, 0.2f), 0, kPitch0); f.passiveSuspicion = 0.95f; o = s.Feed(f); }
    CHECK(o.result == Result::Failed); CHECK(o.reason == Reason::LivenessFailed);
}

TEST(small_far_and_crowded_faces_are_ignored) {
    std::mt19937 g(12); Embedding e = RandomEmb(g); AuthSession s(P(LivenessMode::Passive), {e}, 0, 1);
    Observation far = Face(0.1, Sample(e, g, 0.1f), 0, kPitch0); far.faceW = 40;
    CHECK(s.Feed(far).result == Result::Running);
    Observation crowd = Face(0.2, Sample(e, g, 0.1f), 0, kPitch0); crowd.faceCount = 2; crowd.secondaryRatio = 0.9f;
    for (int i = 0; i < 6; i++) { crowd.t += 0.05; CHECK(s.Feed(crowd).result == Result::Running); }
    Observation turned = Face(0.5, Sample(e, g, 0.1f), 0.5f, kPitch0);   // heavily turned: not used for identity
    for (int i = 0; i < 6; i++) { turned.t += 0.05; CHECK(s.Feed(turned).result == Result::Running); }
}

// ---------------- enrollment ----------------
static Observation EnrolFace(double t, const Embedding& e, std::mt19937& g, float yaw, float pitch) {
    Observation o = Face(t, Sample(e, g, 0.6f), yaw, pitch); o.faceW = 200; return o;
}
static EnrollState RunCircle(EnrollSession& s, const Embedding& e, std::mt19937& g, double t0, double dur) {
    EnrollState st;
    for (double t = t0; t < t0 + dur; t += 0.05) {
        double ph = t - t0; float yaw = 0, pitch = kPitch0;
        if (ph > 2.0) { double th = (ph - 2.0) * 0.9; yaw = 0.22f * (float)std::cos(th); pitch = kPitch0 + 0.12f * (float)std::sin(th); }
        st = s.Feed(EnrolFace(t, e, g, yaw, pitch)); if (st.done) break;
    }
    return st;
}

TEST(enrollment_circle_completes_with_enough_diverse_samples) {
    std::mt19937 g(13); Embedding e = RandomEmb(g); EnrollParams p; EnrollSession s(p, 0);
    EnrollState st = RunCircle(s, e, g, 0, 40);
    CHECK(st.done && !st.failed); CHECK(st.progress == 1.f);
    CHECK(s.samples().size() >= 14 && s.samples().size() <= 26); CHECK(s.Covered() >= 10);
    for (auto& x : s.samples()) CHECK(Cosine(x, s.samples()[0]) >= 0.30f);
}

TEST(enrollment_rejects_bad_conditions) {
    std::mt19937 g(14); Embedding e = RandomEmb(g); EnrollParams p; EnrollSession s(p, 0);
    Observation o = EnrolFace(0.1, e, g, 0, kPitch0);
    o.faceCount = 2; CHECK(s.Feed(o).message.find("one person") != std::string::npos);
    o = EnrolFace(0.2, e, g, 0, kPitch0); o.brightness = 20; CHECK(s.Feed(o).message.find("dark") != std::string::npos);
    o = EnrolFace(0.3, e, g, 0, kPitch0); o.faceW = 60; CHECK(s.Feed(o).message.find("closer") != std::string::npos);
    o = EnrolFace(0.4, e, g, 0, kPitch0); o.passiveSuspicion = 0.95f; CHECK(s.Feed(o).message.find("real face") != std::string::npos);
    CHECK(s.samples().empty());
}

TEST(enrollment_ignores_a_second_person_mid_scan) {
    std::mt19937 g(15); Embedding e = RandomEmb(g), other = RandomEmb(g); EnrollParams p; EnrollSession s(p, 0);
    for (double t = 0; t < 3; t += 0.05) s.Feed(EnrolFace(t, e, g, 0, kPitch0));
    size_t before = s.samples().size();
    for (double t = 3; t < 8; t += 0.05) s.Feed(EnrolFace(t, other, g, 0.2f, kPitch0));
    CHECK(s.samples().size() == before);
}

TEST(improve_mode_requires_the_enrolled_face) {
    std::mt19937 g(16); Embedding e = RandomEmb(g), other = RandomEmb(g);
    EnrollParams p; p.improve = true; for (int i = 0; i < 6; i++) p.existing.push_back(Sample(e, g));
    { EnrollSession s(p, 0); EnrollState st = RunCircle(s, other, g, 0, 60); CHECK(st.done && st.failed); CHECK(s.samples().empty()); }
    { EnrollSession s(p, 0); EnrollState st = RunCircle(s, e, g, 0, 60); CHECK(st.done && !st.failed); CHECK(s.samples().size() >= 14); }
}

TEST_MAIN()
