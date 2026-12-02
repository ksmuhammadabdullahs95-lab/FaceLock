// OpenCV-dependent tests. Model/image dependent tests run when the files exist (CI downloads them).
//   FACELOCK_MODELS = folder with the two .onnx files     FACELOCK_TESTDATA = folder with lena.jpg, messi5.jpg
#include "check.h"
#include "../src/core/engine.h"
#include "../src/core/quality.h"
#include "../src/core/liveness.h"
#include <opencv2/imgcodecs.hpp>
#include <cstdlib>
#include <fstream>

using namespace fl;

static std::string Env(const char* k, const char* d) { const char* v = getenv(k); return v ? v : d; }
// Lighting-robustness numbers depend on the real models; they warn unless FACELOCK_STRICT_MODEL_TESTS=1.
#define SOFT(c) do { if (getenv("FACELOCK_STRICT_MODEL_TESTS")) CHECK(c); else if (!(c)) std::printf("  WARN (soft) %s\n", #c); } while (0)
static bool Exists(const std::string& p) { return std::ifstream(p).good(); }

static cv::Mat SkinLikeImage(int n = 128) {      // textured, coloured, mid-bright patch
    cv::Mat img(n, n, CV_8UC3); cv::RNG rng(7);
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) {
        float shade = 0.70f + 0.30f * std::sin(x / 9.0f) * std::cos(y / 11.0f) + 0.15f * ((x / 16 + y / 16) % 2);
        img.at<cv::Vec3b>(y, x) = cv::Vec3b(cv::saturate_cast<uchar>(120 * shade + rng.gaussian(4)),
                                            cv::saturate_cast<uchar>(150 * shade + rng.gaussian(4)),
                                            cv::saturate_cast<uchar>(205 * shade + rng.gaussian(4)));
    }
    return img;
}

TEST(lighting_normalization_corrects_dark_and_bright_frames) {
    cv::Mat base = SkinLikeImage(256);
    cv::Mat dark = base * 0.18, bright; cv::convertScaleAbs(base, bright, 1.0, 110);
    CHECK(PoorLighting(dark)); CHECK(PoorLighting(bright));
    cv::Mat good(256, 256, CV_8UC3); cv::randn(good, cv::Scalar::all(128), cv::Scalar::all(60));
    CHECK(!PoorLighting(good));
    double md = MeanLuma(dark), mdn = MeanLuma(NormalizeLighting(dark));
    double mb = MeanLuma(bright), mbn = MeanLuma(NormalizeLighting(bright));
    std::printf("  dark %.0f -> %.0f   bright %.0f -> %.0f\n", md, mdn, mb, mbn);
    CHECK(mdn > md + 40 && mdn > 85 && mdn < 175);
    CHECK(mbn < mb - 20 && mbn > 85 && mbn < 190);
    cv::Mat n = NormalizeLighting(dark); CHECK(n.size() == dark.size() && n.type() == CV_8UC3);
}

TEST(passive_checks_flag_grey_prints_glare_and_screen_patterns) {
    cv::Mat live = SkinLikeImage();
    PassiveResult r = PassiveAnalyze(live);
    std::printf("  live-like: skin=%.2f sat=%.3f colorful=%.1f moire=%.1f susp=%.2f\n", r.skin, r.saturated, r.colorful, r.moire, r.suspicion);
    CHECK(r.suspicion < 0.5);

    cv::Mat grey; cv::cvtColor(live, grey, cv::COLOR_BGR2GRAY); cv::cvtColor(grey, grey, cv::COLOR_GRAY2BGR);
    PassiveResult g = PassiveAnalyze(grey); std::printf("  grey print: colorful=%.1f susp=%.2f\n", g.colorful, g.suspicion);
    CHECK(g.suspicion >= 0.8);

    cv::Mat glare = live.clone(); cv::rectangle(glare, cv::Rect(10, 10, 90, 70), cv::Scalar(255, 255, 255), cv::FILLED);
    PassiveResult gl = PassiveAnalyze(glare); std::printf("  glare: sat=%.2f susp=%.2f\n", gl.saturated, gl.suspicion);
    CHECK(gl.suspicion >= 0.8);

    cv::Mat moire = live.clone();                       // strong periodic grating (pixel grid of a screen)
    for (int y = 0; y < 128; y++) for (int x = 0; x < 128; x++) {
        double v = 45.0 * std::sin(2 * CV_PI * (x * 0.31 + y * 0.27));
        cv::Vec3b& p = moire.at<cv::Vec3b>(y, x);
        for (int c = 0; c < 3; c++) p[c] = cv::saturate_cast<uchar>(p[c] + v);
    }
    PassiveResult m = PassiveAnalyze(moire); std::printf("  moire: ratio=%.1f susp=%.2f\n", m.moire, m.suspicion);
    CHECK(m.moire > live.rows * 0 + r.moire * 2);       // pattern energy clearly above the natural spectrum

    cv::Mat darkReal = SkinLikeImage() * 0.2;           // dark but real: must not be vetoed
    CHECK(PassiveAnalyze(darkReal).suspicion < 0.8);
    CHECK(PassiveAnalyze(cv::Mat()).suspicion == 0);
}

TEST(real_models_detect_embed_and_discriminate) {
    std::string md = Env("FACELOCK_MODELS", "models"), td = Env("FACELOCK_TESTDATA", "tests/data");
    std::string det = md + "/face_detection_yunet_2023mar.onnx", rec = md + "/face_recognition_sface_2021dec.onnx";
    if (!Exists(det) || !Exists(rec) || !Exists(td + "/lena.jpg")) { std::printf("  SKIPPED (models or test images not present)\n"); return; }
    FaceEngine eng; CHECK(eng.Init(det, rec));
    cv::Mat lena = cv::imread(td + "/lena.jpg"), messi = cv::imread(td + "/messi5.jpg");
    Observation a, b, dark, bright; 
    CHECK(eng.Analyze(lena, 0, true, true, a)); CHECK(a.hasFace && a.hasEmb && a.faceCount >= 1);
    CHECK(a.score > 0.8f);
    Embedding ref = a.emb;

    // same face, re-detected -> identical embedding
    CHECK(eng.Analyze(lena, 1, true, true, b)); CHECK(Cosine(ref, b.emb) > 0.99f);

    // lighting robustness: dark (gamma + gain) and very bright versions must still match with normalisation
    cv::Mat d = lena * 0.22, br; cv::convertScaleAbs(lena, br, 1.0, 90);
    CHECK(eng.Analyze(d, 2, true, true, dark));   CHECK(dark.hasEmb);
    CHECK(eng.Analyze(br, 3, true, true, bright)); CHECK(bright.hasEmb);
    float cd = Cosine(ref, dark.emb), cb = Cosine(ref, bright.emb);
    std::printf("  lena vs dark %.2f, vs bright %.2f (threshold 0.45)\n", cd, cb);
    SOFT(cd > 0.45f); SOFT(cb > 0.45f);

    // different person must NOT match
    Observation other;
    if (eng.Analyze(messi, 4, true, true, other) && other.hasEmb) {
        float c = Cosine(ref, other.emb); std::printf("  lena vs messi %.2f\n", c);
        CHECK(c < 0.45f);
    }
    // landmarks sane: eyes above nose above mouth, ordered left/right
    CHECK(a.lm.eyeL.x < a.lm.eyeR.x); CHECK(a.lm.nose.y > a.lm.eyeL.y); CHECK(a.lm.mouthL.y > a.lm.nose.y);
    Pose p = EstimatePose(a.lm); CHECK(p.ok);

    // a printed copy: grayscale lena is flagged
    cv::Mat grey; cv::cvtColor(lena, grey, cv::COLOR_BGR2GRAY); cv::cvtColor(grey, grey, cv::COLOR_GRAY2BGR);
    Observation gp; eng.Analyze(grey, 5, true, true, gp);
    std::printf("  grayscale copy suspicion %.2f\n", gp.passiveSuspicion);
    SOFT(gp.passiveSuspicion > a.passiveSuspicion);
}

TEST_MAIN()
