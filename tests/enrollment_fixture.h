#pragma once
#include "Enrollment.h"
#include <opencv2/calib3d.hpp>
namespace fixture {
inline fs::Face face(double yaw, double pitch, bool mirror = false) {
    std::vector<cv::Point3d> model{{-32, -32, 0}, {32, -32, 0}, {0, 0, -30}, {-25, 30, -2}, {25, 30, -2}};
    double y = yaw * CV_PI / 180, p = pitch * CV_PI / 180;
    cv::Mat ry = (cv::Mat_<double>(3, 3) << cos(y), 0, sin(y), 0, 1, 0, -sin(y), 0, cos(y));
    cv::Mat rx = (cv::Mat_<double>(3, 3) << 1, 0, 0, 0, cos(p), -sin(p), 0, sin(p), cos(p));
    cv::Mat r;
    cv::Rodrigues(ry * rx, r);
    cv::Mat k = (cv::Mat_<double>(3, 3) << 640, 0, 320, 0, 640, 240, 0, 0, 1);
    cv::Mat t = (cv::Mat_<double>(3, 1) << 0, 0, 400);
    std::vector<cv::Point2d> points;
    cv::projectPoints(model, r, t, k, cv::noArray(), points);
    fs::Face f;
    f.score = .99f;
    f.box = {220, 130, 200, 220};
    for (int i = 0; i < 5; ++i)
        f.landmarks[i] = {float(mirror ? 639 - points[i].x : points[i].x), float(points[i].y)};
    return f;
}
inline fs::Face stageFace(int i) {
    return i < 5    ? face(0, 0)
           : i < 8  ? face(-20, 0)
           : i < 11 ? face(20, 0)
           : i < 13 ? face(0, -14)
                    : face(0, 14);
}
inline QString offer(fs::EnrollmentCollector &c, const fs::Observation &o, fs::Clock::time_point at) {
    c.consume({o}, at - std::chrono::milliseconds(400));
    c.consume({o}, at - std::chrono::milliseconds(200));
    return c.consume({o}, at);
}
} // namespace fixture
