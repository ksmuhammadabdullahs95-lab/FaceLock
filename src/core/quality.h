// Image quality, lighting normalisation and passive anti-spoof heuristics (OpenCV, portable).
#pragma once
#include "types.h"
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>

namespace fl {

inline double MeanLuma(const cv::Mat& bgr) {
    cv::Mat g; cv::cvtColor(bgr, g, cv::COLOR_BGR2GRAY); return cv::mean(g)[0];
}
inline double Sharpness(const cv::Mat& gray) {
    cv::Mat l; cv::Laplacian(gray, l, CV_64F);
    cv::Scalar m, s; cv::meanStdDev(l, m, s); return s[0] * s[0];
}

// Is the frame lit badly enough to need correction?
inline bool PoorLighting(const cv::Mat& bgr) {
    cv::Mat g; cv::cvtColor(bgr, g, cv::COLOR_BGR2GRAY);
    cv::Scalar m, s; cv::meanStdDev(g, m, s);
    return m[0] < 85 || m[0] > 185 || s[0] < 35;
}

// Gamma toward a mid-grey target, then CLAHE on the lightness channel. Keeps colour.
inline cv::Mat NormalizeLighting(const cv::Mat& bgr) {
    double m = std::max(1.0, std::min(254.0, MeanLuma(bgr)));
    double gamma = std::log(125.0 / 255.0) / std::log(m / 255.0);
    gamma = std::min(3.0, std::max(0.45, gamma));
    cv::Mat lut(1, 256, CV_8U);
    for (int i = 0; i < 256; i++) lut.at<uchar>(i) = cv::saturate_cast<uchar>(255.0 * std::pow(i / 255.0, gamma));
    cv::Mat g; cv::LUT(bgr, lut, g);
    cv::Mat lab; cv::cvtColor(g, lab, cv::COLOR_BGR2Lab);
    std::vector<cv::Mat> ch; cv::split(lab, ch);
    cv::createCLAHE(2.0, cv::Size(8, 8))->apply(ch[0], ch[0]);
    cv::merge(ch, lab);
    cv::Mat out; cv::cvtColor(lab, out, cv::COLOR_Lab2BGR);
    return out;
}

struct PassiveResult { double skin = 0, saturated = 0, colorful = 0, moire = 0, luma = 0, suspicion = 0; };

// Cheap single-frame heuristics. They are WEAK evidence (they catch grey prints, glossy glare, strong
// screen moire) and are only used to veto obvious fakes; the head-turn challenge is the real defence.
inline PassiveResult PassiveAnalyze(const cv::Mat& faceBgr) {
    PassiveResult r;
    if (faceBgr.empty()) return r;
    cv::Mat f; cv::resize(faceBgr, f, cv::Size(128, 128), 0, 0, cv::INTER_AREA);
    cv::Mat gray; cv::cvtColor(f, gray, cv::COLOR_BGR2GRAY);
    r.luma = cv::mean(gray)[0];

    cv::Mat ycc, skin; cv::cvtColor(f, ycc, cv::COLOR_BGR2YCrCb);
    cv::inRange(ycc, cv::Scalar(0, 133, 77), cv::Scalar(255, 173, 127), skin);
    r.skin = (double)cv::countNonZero(skin) / (128.0 * 128.0);

    cv::Mat sat; cv::threshold(gray, sat, 250, 255, cv::THRESH_BINARY);
    r.saturated = (double)cv::countNonZero(sat) / (128.0 * 128.0);

    std::vector<cv::Mat> ch; cv::split(f, ch);
    cv::Mat B, G, R; ch[0].convertTo(B, CV_32F); ch[1].convertTo(G, CV_32F); ch[2].convertTo(R, CV_32F);
    cv::Mat rg = R - G, yb = 0.5f * (R + G) - B;
    cv::Scalar mrg, srg, myb, syb; cv::meanStdDev(rg, mrg, srg); cv::meanStdDev(yb, myb, syb);
    r.colorful = std::sqrt(srg[0] * srg[0] + syb[0] * syb[0]) + 0.3 * std::sqrt(mrg[0] * mrg[0] + myb[0] * myb[0]);

    // periodic-pattern (screen moire) strength in the mid/high frequency band
    cv::Mat fg; gray.convertTo(fg, CV_32F);
    cv::Mat win; cv::createHanningWindow(win, fg.size(), CV_32F);
    cv::Mat w = fg.mul(win), planes[] = {w, cv::Mat::zeros(w.size(), CV_32F)}, cx, mag;
    cv::merge(planes, 2, cx); cv::dft(cx, cx);
    cv::split(cx, planes); cv::magnitude(planes[0], planes[1], mag);
    double peak = 0, sum = 0; int n = 0;
    for (int y = 0; y < 128; y++) for (int x = 0; x < 128; x++) {
        int fy = y > 64 ? 128 - y : y, fx = x > 64 ? 128 - x : x;
        double rad = std::sqrt((double)fx * fx + (double)fy * fy);
        if (rad < 22 || rad > 60 || fx < 3 || fy < 3) continue;
        double v = mag.at<float>(y, x); peak = std::max(peak, v); sum += v; n++;
    }
    r.moire = n ? peak / (sum / n + 1e-6) : 0;

    auto ramp = [](double v, double lo, double hi) { return std::min(1.0, std::max(0.0, (v - lo) / (hi - lo))); };
    double sSkin = 0.8 * ramp(0.25 - r.skin, 0.0, 0.2);
    double sSat = ramp(r.saturated, 0.06, 0.18);
    double sCol = r.luma >= 60 ? ramp(6.0 - r.colorful, 0.0, 4.0) : 0.0;   // grey prints; ignore very dark scenes
    double sMoire = ramp(r.moire, 60, 120);
    r.suspicion = std::max(std::max(sSkin, sSat), std::max(sCol, sMoire));
    return r;
}

}  // namespace fl
