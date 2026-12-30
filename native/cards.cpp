#include "core.hpp"
#include <cctype>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.Streams.h>

namespace {
string canonical(string name) {
    string key;
    for (unsigned char ch : name)
        if (ch < 128 && std::isalnum(ch))
            key += char(std::tolower(ch));
    if (key == "larryandlawrie")
        key = "larrylawrie";
    static const auto catalog = load("cfg/brawlers_info.json");
    if (catalog.contains(key))
        return key;
    string candidate;
    for (const auto &[id, info] : catalog.items()) {
        if (id.size() != key.size())
            continue;
        int errors = 0;
        for (size_t j = 0; j < key.size(); ++j) {
            if (id[j] == key[j])
                continue;
            if ((id[j] == 'g' && key[j] == 'c') || (id[j] == 'i' && key[j] == 'l') ||
                (id[j] == 'o' && key[j] == '0') || (id[j] == 's' && key[j] == '5'))
                ++errors;
            else
                errors += 2;
        }
        if (errors == 1) {
            if (!candidate.empty())
                return {};
            candidate = id;
        }
    }
    return candidate;
}

vector<string> readSheet(const vector<cv::Mat> &labels, bool alternate) {
    using namespace winrt::Windows;
    vector<string> result(labels.size());
    try {
        struct Apartment {
            Apartment() { winrt::init_apartment(); }
            ~Apartment() { winrt::uninit_apartment(); }
        } apartment;
        auto engine = Media::Ocr::OcrEngine::TryCreateFromLanguage(Globalization::Language(L"en-US"));
        if (!engine)
            return result;
        cv::Mat sheet(int(labels.size()) * 96, 960, CV_8UC1, cv::Scalar(255));
        for (int i = 0; i < int(labels.size()); ++i) {
            if (labels[i].empty())
                continue;
            const auto &label = labels[i];
            cv::Mat straight;
            cv::warpAffine(label, straight, cv::Matx23d(1., .15, 0., 0., 1., 0.),
                           {label.cols + 4, label.rows});
            if (alternate)
                cv::putText(sheet, "NAME", cv::Point(8, 96 * i + 46), cv::FONT_HERSHEY_SIMPLEX, 1.,
                            cv::Scalar(0), 2);
            auto dst = sheet(cv::Rect(210, 96 * i + 18, std::min((label.cols + 4) * (alternate ? 2 : 3), 710),
                                      alternate ? 33 : 50));
            if (label.cols < 32)
                cv::putText(sheet, "BRAWLER", cv::Point(234 + dst.cols, 96 * i + 14 + dst.rows),
                            cv::FONT_HERSHEY_SIMPLEX, alternate ? 1. : 1.55, cv::Scalar(0), 3);
            cv::resize(straight, dst, dst.size(), 0, 0, cv::INTER_CUBIC);
            cv::bitwise_not(dst, dst);
            cv::dilate(dst, dst, cv::getStructuringElement(cv::MORPH_RECT, {2, 2}));
        }
        auto bytes = Security::Cryptography::CryptographicBuffer::CreateFromByteArray(
            winrt::array_view<const uint8_t>(sheet.data, sheet.data + sheet.total()));
        auto bitmap = Graphics::Imaging::SoftwareBitmap::CreateCopyFromBuffer(
            bytes, Graphics::Imaging::BitmapPixelFormat::Gray8, sheet.cols, sheet.rows);
        const auto text = engine.RecognizeAsync(bitmap).get();
        for (const auto &line : text.Lines())
            for (const auto &word : line.Words()) {
                auto rect = word.BoundingRect();
                size_t index = size_t((rect.Y + rect.Height * .5) / 96);
                if (rect.X > 170 && index < result.size() && (labels[index].cols >= 32 || rect.X < 285))
                    result[index] += winrt::to_string(word.Text());
            }
        for (auto &name : result)
            name = canonical(name);
    } catch (const winrt::hresult_error &) {
        return vector<string>(labels.size());
    }
    return result;
}

cv::Mat cropInk(cv::Mat mask) {
    auto r = cv::boundingRect(mask);
    if (r.width < 6 || r.height < 8 || r.height > 28)
        return {};
    return mask(r).clone();
}

cv::Mat suffix(const cv::Mat &mask) {
    for (int x = mask.cols - 2; x >= mask.cols / 2; --x) {
        if (cv::countNonZero(mask.col(x)) == 0 && mask.cols - x > mask.rows * .45)
            return cropInk(mask.colRange(x + 1, mask.cols));
    }
    return {};
}
double similarity(const cv::Mat &a, const cv::Mat &b, bool split = false) {
    if (a.empty() || b.empty())
        return 0;
    double ratio = double(a.cols) * b.rows / (a.rows * b.cols);
    if (ratio < .78 || ratio > 1.28)
        return 0;
    cv::Mat x, y;
    cv::resize(a, x, {96, 24}, 0, 0, cv::INTER_LINEAR);
    cv::resize(b, y, x.size(), 0, 0, cv::INTER_LINEAR);
    double full = 1 - cv::norm(x, y, cv::NORM_L1) / (cv::sum(x)[0] + cv::sum(y)[0] + 1);
    if (split && full > .63) {
        auto sa = suffix(a), sb = suffix(b);
        if (!sa.empty() && !sb.empty())
            return .40 * full + .60 * similarity(sa, sb);
    }
    return full;
}

vector<cv::Mat> labelsAt(const cv::Mat &im, int cols) {
    vector<cv::Mat> labels(2 * cols);
    int matched = 0;
    const int stride = cols == 5 ? 303 : 253;
    for (int i = 0; i < 2 * cols; ++i) {
        const int col = i % cols, row = i / cols;
        int left = 54 + col * stride - 27 * row;
        if (cols == 6)
            left = (col < 3 ? 61 + col * 243 : 832 + (col - 3) * 243) - 27 * row;
        int y = cols == 5 ? 389 - 13 * col + 349 * row : 338 - 10 * col + 340 * row;
        cv::Rect area(left - 19, y - 46, stride - 6, 99);
        area &= cv::Rect(0, 0, im.cols, im.rows);
        cv::Mat dark, ink, upright;
        cv::Matx23d transform(1., -.08, 0., .043, 1., 0.);
        cv::warpAffine(im(area), upright, transform, area.size());
        cv::inRange(upright, cv::Scalar::all(0), cv::Scalar::all(59), dark);
        int start = -1;
        for (int k = 12; k < 65; ++k) {
            auto band = dark(cv::Rect(30, k, area.width - 60, 3));
            if (cv::countNonZero(band) > .91 * band.total() &&
                cv::countNonZero(dark(cv::Rect(30, k, area.width - 60, 25))) > .63 * 25 * (area.width - 60)) {
                start = k;
                break;
            }
        }
        if (start < 0)
            continue;
        ++matched;
        cv::inRange(upright.rowRange(start + 5, start + 30), cv::Scalar::all(cols == 6 ? 122 : 148),
                    cv::Scalar::all(255), ink);
        ink.colRange(0, 9).setTo(0);
        ink.colRange(i == 0 ? 140 : ink.cols - 14, ink.cols).setTo(0);
        if (i == 0)
            ink.colRange(0, cols == 6 ? 21 : 11).setTo(0);
        auto proj = cv::Mat();
        cv::reduce(ink, proj, 0, cv::REDUCE_MAX);
        int space = 0;
        for (int x = 0; x < ink.cols; ++x) {
            if (proj.at<uchar>(0, x))
                space = 0;
            else if (++space >= 19 && x > 38) {
                ink.colRange(x, ink.cols).setTo(0);
                break;
            }
        }

        labels[i] = cropInk(ink);
    }
    if (matched < 2 * cols - 2 ||
        std::ranges::count_if(labels, [](const auto &label) { return !label.empty(); }) < 2 * cols - 3)
        return {};
    return labels;
}
} // namespace

bool Lineup::inspect(const cv::Mat &rgb, Scene &s, double t) {
    cv::Mat tiny, red;
    cv::resize(rgb, tiny, {100, 56});
    cv::inRange(tiny, cv::Scalar(211, 0, 0), cv::Scalar(255, 131, 97), red);
    for (int y : {5, 28})
        if (cv::countNonZero(red(cv::Rect(20, y, 77, 18))) < 125)
            return false;
    cv::Mat image;
    cv::resize(rgb, image, {1600, 900});
    auto labels = labelsAt(image, 5);
    if (labels.empty())
        labels = labelsAt(image, 6);
    if (labels.empty())
        return false;
    if (last < 0 || t < last || t - last > 1.5 || names.size() != labels.size()) {
        names = labels;
        roster.clear();
        reads = 0;
    }
    last = t;
    s.lineup = int(names.size());
    if (reads < 2 && (roster.empty() || std::ranges::count(roster, string{}))) {
        int changed = 0;
        for (size_t i = 0; i < labels.size(); ++i)
            if (!labels[i].empty() && !names[i].empty() && similarity(labels[i], names[i]) < .70)
                ++changed;
        if (changed >= 4) {
            auto parsed = readSheet(labels, reads++ > 0);
            if (std::ranges::count(parsed, string{}) <= int(labels.size()) - 3) {
                if (roster.empty())
                    roster = std::move(parsed);
                else
                    for (size_t i = 0; i < parsed.size(); ++i)
                        if (roster[i].empty())
                            roster[i] = parsed[i];
            }
        } else if (!reads)
            s.menuPoint = V(960, 270);
    }
    s.identified = int(roster.size() - std::ranges::count(roster, string{}));
    return true;
}

void Lineup::identify(const cv::Mat &rgb, Scene &s) const {
    if (roster.empty())
        return;
    s.lineup = int(roster.size());
    s.identified = int(roster.size() - std::ranges::count(roster, string{}));
    for (auto &u : s.units) {
        if (u.kind != "enemy" || !u.healthBar || u.ambiguousHealth)
            continue;
        const auto p = *u.healthBar;
        const cv::Rect roi(
            cv::Point(cvRound((p.x - 120) * rgb.cols / 1600), cvRound((p.y - 49) * rgb.rows / 900)),
            cv::Point(cvRound((p.x + 120) * rgb.cols / 1600), cvRound((p.y - 21) * rgb.rows / 900)));
        if ((roi & cv::Rect(0, 0, rgb.cols, rgb.rows)) != roi || roi.empty())
            continue;
        cv::Mat local, mask;
        cv::resize(rgb(roi), local, {240, 28});
        cv::inRange(local, cv::Scalar(160, 63, 56), cv::Scalar(255, 205, 202), mask);
        for (int y = 0; y < local.rows; ++y)
            for (int x = 0; x < local.cols; ++x) {
                auto c = local.at<cv::Vec3b>(y, x);
                if (c[0] < c[1] + 38 || c[0] < c[2] + 30 || std::abs(int(c[1]) - c[2]) > 38)
                    mask.at<uchar>(y, x) = 0;
            }
        cv::Mat components, stats, centers;
        cv::connectedComponentsWithStats(mask, components, stats, centers);
        for (int j = 1; j < stats.rows; ++j) {
            int *a = stats.ptr<int>(j);
            if (a[4] < 5 || a[3] < 4 || a[3] > 21)
                mask.setTo(0, components == j);
        }
        auto label = cropInk(mask);
        double best = 0, second = 0;
        size_t index = 0;
        for (size_t i = 0; i < names.size(); ++i) {
            auto value = similarity(label, names[i], true);
            if (value > best) {
                second = best;
                best = value;
                index = i;
            } else
                second = std::max(second, value);
        }
        if (best > .76 && best - second > .028 && !roster[index].empty())
            u.identity = roster[index];
    }
}
