// 步骤 4 单元/冒烟测试：无第三方测试框架，返回非 0 表示失败。
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <string>

#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include "qrscan/binarize/binarizer.hpp"

namespace fs = std::filesystem;
using qrscan::Status;
using qrscan::binarize::BinarizeConfig;
using qrscan::binarize::BinarizeResult;
using qrscan::binarize::Binarizer;
using qrscan::binarize::EstimatorKind;

namespace {

int g_failures = 0;

void Check(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << "\n";
    ++g_failures;
  }
}

bool ReadGray(const fs::path& path, cv::Mat* gray) {
  const cv::Mat image = cv::imread(path.string(), cv::IMREAD_UNCHANGED);
  if (image.empty() || image.depth() != CV_8U) {
    return false;
  }
  if (image.channels() == 1) {
    *gray = image;
    return true;
  }
  if (image.channels() == 3) {
    cv::cvtColor(image, *gray, cv::COLOR_BGR2GRAY);
    return true;
  }
  if (image.channels() == 4) {
    cv::cvtColor(image, *gray, cv::COLOR_BGRA2GRAY);
    return true;
  }
  return false;
}

BinarizeConfig BaseConfig() {
  BinarizeConfig config;
  config.estimator = EstimatorKind::kScanline;
  config.denoise = qrscan::binarize::DenoiseKind::kNone;
  return config;
}

void CheckModule(const BinarizeResult& result, double expected,
                 double tolerance, const std::string& label) {
  Check(result.status == Status::kOk, label + ": status ok");
  Check(result.scale.module_px > 0.0, label + ": module > 0");
  Check(std::abs(result.scale.module_px - expected) <= tolerance,
        label + ": module " + std::to_string(result.scale.module_px) +
            " expected " + std::to_string(expected) + " +/- " +
            std::to_string(tolerance));
  Check(!result.equalized.empty(), label + ": equalized not empty");
  Check(result.equalized.type() == CV_8UC1, label + ": equalized CV_8UC1");
  Check(!result.illumination.empty(), label + ": illumination not empty");
  Check(result.equalized.size() == result.illumination.size(),
        label + ": output sizes match");
}

void WriteText(const fs::path& path, const std::string& text) {
  std::ofstream output(path);
  output << text;
}

void CheckConfigMigration() {
  const fs::path root = fs::temp_directory_path() / "qrscan_step4_v2_tests";
  fs::create_directories(root);
  BinarizeConfig loaded;
  std::string error;

  const fs::path current = root / "current.json";
  WriteText(current, R"({
    "api_version": 2,
    "binarize": {
      "estimator": "scanline", "denoise": "none",
      "mean_filter_factor": 2.0, "close_factor": 5.0,
      "scale_constant": 200.0,
      "scanline": {"adaptive_c": 4.5}
    }
  })");
  Check(qrscan::binarize::LoadBinarizeConfig(current.string(), &loaded, &error),
        "v2 config loads: " + error);
  Check(std::abs(loaded.scanline_adaptive_c - 4.5) < 1e-9,
        "scanline adaptive_c remains an estimator parameter");

  const fs::path rootless = root / "rootless.json";
  WriteText(rootless, R"({"mean_filter_factor": 2.0, "close_factor": 5.0,
                          "scale_constant": 200.0})");
  Check(qrscan::binarize::LoadBinarizeConfig(rootless.string(), &loaded, &error),
        "rootless tuning config remains supported: " + error);

  const fs::path old_version = root / "old_version.json";
  WriteText(old_version, R"({"api_version": 1, "binarize": {}})");
  Check(!qrscan::binarize::LoadBinarizeConfig(old_version.string(), &loaded,
                                               &error),
        "v1 config rejected");

  const fs::path old_binary = root / "old_binary.json";
  WriteText(old_binary, R"({"binarize": {"adaptive_c": 0.0}})");
  Check(!qrscan::binarize::LoadBinarizeConfig(old_binary.string(), &loaded,
                                               &error),
        "final adaptive_c rejected");

  const fs::path old_return = root / "old_return.json";
  WriteText(old_return, R"({"binarize": {"return_binary": false}})");
  Check(!qrscan::binarize::LoadBinarizeConfig(old_return.string(), &loaded,
                                               &error),
        "return_binary rejected even when false");
}

void CheckInvalidNumerics(const cv::Mat& clean, const Binarizer& binarizer) {
  BinarizeConfig config;
  config.scale_constant = 0.0;
  Check(binarizer.Process(clean, config).status == Status::kInvalidInput,
        "zero scale_constant rejected");

  config = BinarizeConfig();
  config.mean_filter_factor = std::numeric_limits<double>::quiet_NaN();
  Check(binarizer.Process(clean, config).status == Status::kInvalidInput,
        "NaN mean_filter_factor rejected");

  config = BinarizeConfig();
  config.close_factor = -1.0;
  Check(binarizer.Process(clean, config).status == Status::kInvalidInput,
        "negative close_factor rejected");

  config = BinarizeConfig();
  config.scanline_scale_min = 10.0;
  config.scanline_scale_max = 1.0;
  Check(binarizer.Process(clean, config).status == Status::kInvalidInput,
        "inverted scanline range rejected");
}

}  // namespace

int main() {
  const fs::path data_dir = QRSCAN_TEST_DATA_DIR;
  const Binarizer binarizer;

  cv::Mat clean;
  Check(ReadGray(data_dir / "clean_200_00.png", &clean),
        "read clean_200_00.png");

  BinarizeConfig config = BaseConfig();
  Check(qrscan::kApiVersion == 2, "public API version is 2");
  Check(config.mean_filter_factor == 2.0, "default mean factor is 2");
  Check(config.close_factor == 5.0, "default close factor is 5");
  Check(config.scale_constant == 200.0, "default scale constant is 200");

  BinarizeResult scanline = binarizer.Process(clean, config);
  CheckModule(scanline, 8.0, 0.5, "scanline clean_200");

  // 扫描线在强模糊上必须仍能估对模块尺度。
  cv::Mat blur;
  Check(ReadGray(data_dir / "blur_1_00.png", &blur), "read blur_1_00.png");
  BinarizeResult blur_result = binarizer.Process(blur, config);
  CheckModule(blur_result, 9.6, 0.7, "scanline blur_1");

  // 非灰度输入必须明确报错，而不是隐式转换。
  cv::Mat color(64, 64, CV_8UC3, cv::Scalar(255, 255, 255));
  BinarizeResult invalid = binarizer.Process(color, config);
  Check(invalid.status == Status::kInvalidInput, "color input rejected");

  // 确定性：同一输入 + 配置，两次光照图和均衡图逐像素一致。
  BinarizeResult first = binarizer.Process(clean, config);
  BinarizeResult second = binarizer.Process(clean, config);
  Check(!first.equalized.empty() && !second.equalized.empty(),
        "determinism: equalized");
  if (!first.equalized.empty() && !second.equalized.empty()) {
    Check(cv::norm(first.equalized, second.equalized, cv::NORM_INF) == 0.0,
          "determinism: equalized bit-exact");
    Check(cv::norm(first.illumination, second.illumination, cv::NORM_INF) == 0.0,
          "determinism: illumination bit-exact");
  }

  // 全数据集冒烟：统计成功数，不要求每张都正确。
  int total = 0;
  int success = 0;
  for (const auto& entry : fs::directory_iterator(data_dir)) {
    if (!entry.is_regular_file() || entry.path().extension() != ".png") {
      continue;
    }
    cv::Mat gray;
    if (!ReadGray(entry.path(), &gray)) {
      continue;
    }
    ++total;
    const BinarizeResult result = binarizer.Process(gray, BaseConfig());
    if (result.status == Status::kOk && result.scale.module_px > 0.0 &&
        !result.equalized.empty()) {
      ++success;
    }
  }
  std::cout << "dataset smoke: " << success << "/" << total << " succeeded\n";
  Check(total >= 53, "dataset has at least 53 images");
  Check(success >= 51, "dataset smoke success >= 51");

  CheckConfigMigration();
  CheckInvalidNumerics(clean, binarizer);

  if (g_failures == 0) {
    std::cout << "ALL TESTS PASSED\n";
    return 0;
  }
  std::cerr << g_failures << " test(s) failed\n";
  return 1;
}
