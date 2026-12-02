// Face detection (YuNet) + recognition (SFace) -> fl::Observation. Portable OpenCV code.
#pragma once
#include "quality.h"
#include "types.h"
#include <opencv2/dnn.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/videoio.hpp>
#include <string>

namespace fl {

class FaceEngine {
public:
    bool Init(const std::string& detectorPath, const std::string& recognizerPath) {
        try {
            det_ = cv::FaceDetectorYN::create(detectorPath, "", cv::Size(640, 480), 0.7f, 0.3f, 5000);
            rec_ = cv::FaceRecognizerSF::create(recognizerPath, "");
            return !det_.empty() && !rec_.empty();
        } catch (const std::exception&) { return false; }
    }

    // Analyse one frame. `normalize` enables lighting correction when the frame is badly lit.
    bool Analyze(const cv::Mat& frame, double t, bool normalize, bool wantEmbedding, Observation& o) {
        o = Observation(); o.t = t;
        if (frame.empty()) return false;
        try {
            cv::Mat work = frame;
            bool poor = normalize && PoorLighting(frame);
            if (poor) work = NormalizeLighting(frame);
            cv::Mat faces = Detect(work);
            if (faces.rows == 0 && normalize && !poor) { work = NormalizeLighting(frame); faces = Detect(work); }
            o.faceCount = faces.rows;
            if (faces.rows == 0) return true;

            int best = 0; float area = 0, second = 0;
            for (int i = 0; i < faces.rows; i++) {
                float a = faces.at<float>(i, 2) * faces.at<float>(i, 3);
                if (a > area) { second = area; area = a; best = i; } else if (a > second) second = a;
            }
            o.secondaryRatio = area > 0 ? second / area : 0;
            const cv::Mat row = faces.row(best);
            o.score = row.at<float>(0, 14);
            o.hasFace = true;
            o.faceW = row.at<float>(0, 2); o.faceH = row.at<float>(0, 3);
            auto P = [&](int c) { return Pt{row.at<float>(0, c), row.at<float>(0, c + 1)}; };
            Pt e1 = P(4), e2 = P(6), m1 = P(10), m2 = P(12);
            o.lm.eyeL = e1.x <= e2.x ? e1 : e2; o.lm.eyeR = e1.x <= e2.x ? e2 : e1;   // order by image x
            o.lm.mouthL = m1.x <= m2.x ? m1 : m2; o.lm.mouthR = m1.x <= m2.x ? m2 : m1;
            o.lm.nose = P(8);

            cv::Rect box((int)row.at<float>(0, 0), (int)row.at<float>(0, 1), (int)o.faceW, (int)o.faceH);
            box &= cv::Rect(0, 0, frame.cols, frame.rows);
            if (box.area() > 0) {
                cv::Mat crop = frame(box), g, small;
                cv::cvtColor(crop, g, cv::COLOR_BGR2GRAY);
                cv::resize(g, small, cv::Size(112, 112), 0, 0, cv::INTER_AREA);
                o.sharpness = (float)Sharpness(small);
                o.brightness = (float)cv::mean(g)[0];
                o.passiveSuspicion = (float)PassiveAnalyze(crop).suspicion;
            }
            if (wantEmbedding) {
                cv::Mat aligned, feat;
                rec_->alignCrop(work, row, aligned);
                rec_->feature(aligned, feat);
                if (feat.total() == (size_t)kDim) {
                    cv::Mat f32; feat.convertTo(f32, CV_32F);
                    for (int i = 0; i < kDim; i++) o.emb[i] = f32.at<float>(0, i);
                    o.hasEmb = true;
                }
            }
            return true;
        } catch (const cv::Exception&) { return false; }
    }

private:
    cv::Mat Detect(const cv::Mat& img) {
        cv::Mat faces; det_->setInputSize(img.size()); det_->detect(img, faces);
        if (faces.empty()) return cv::Mat(0, 15, CV_32F);
        return faces;
    }
    cv::Ptr<cv::FaceDetectorYN> det_;
    cv::Ptr<cv::FaceRecognizerSF> rec_;
};

}  // namespace fl
