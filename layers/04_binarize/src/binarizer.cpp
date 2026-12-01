// 步骤 4 门面：去噪 → 尺度估计 → 优化光照均衡 → 质量指标。
#include "qrscan/binarize/binarizer.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include "internal.hpp"

namespace qrscan::binarize {

const char* EstimatorKindName(EstimatorKind kind) {
  switch (kind) {
    case EstimatorKind::kScanline:
      return "scanline";
  }
  return "unknown";
}

const char* DenoiseKindName(DenoiseKind kind) {
  switch (kind) {
    case DenoiseKind::kNone:
      return "none";
    case DenoiseKind::kMedian3:
      return "median3";
    case DenoiseKind::kBilateral:
      return "bilateral";
    case DenoiseKind::kGaussian:
      return "gaussian";
  }
  return "unknown";
}

namespace {

double MillisecondsSince(const std::chrono::steady_clock::time_point& start) {
  return std::chrono::duration<double, std::milli>(
             std::chrono::steady_clock::now() - start)
      .count();
}

cv::Mat ApplyDenoise(const cv::Mat& gray, DenoiseKind kind) {
  cv::Mat output;
  switch (kind) {
    case DenoiseKind::kNone:
      return gray;
    case DenoiseKind::kMedian3:
      cv::medianBlur(gray, output, 3);
      return output;
    case DenoiseKind::kBilateral:
      cv::bilateralFilter(gray, output, 5, 50.0, 50.0);
      return output;
    case DenoiseKind::kGaussian:
      cv::GaussianBlur(gray, output, cv::Size(3, 3), 0.0);
      return output;
  }
  return gray;
}

void ComputeQuality(const cv::Mat& gray, const cv::Mat& illumination,
                    const cv::Mat& equalized, BinarizeQuality* quality) {
  const double total = static_cast<double>(gray.total());
  if (total <= 0.0) {
    return;
  }

  cv::Scalar mean;
  cv::Scalar stddev;
  cv::meanStdDev(gray, mean, stddev);
  quality->mean_gray = mean[0];
  quality->std_gray = stddev[0];

  cv::Mat mask;
  cv::compare(gray, 250, mask, cv::CMP_GE);
  quality->saturated_ratio = cv::countNonZero(mask) / total;
  cv::compare(gray, 5, mask, cv::CMP_LE);
  quality->dark_ratio = cv::countNonZero(mask) / total;

  if (!illumination.empty()) {
    cv::meanStdDev(illumination, mean, stddev);
    quality->illumination_mean = mean[0];
    quality->illumination_std = stddev[0];
    quality->illumination_cv =
        mean[0] > 1e-9 ? stddev[0] / mean[0] : 0.0;
  }
  if (!equalized.empty()) {
    cv::meanStdDev(equalized, mean, stddev);
    quality->local_contrast = stddev[0];
  }
  cv::Mat laplacian;
  cv::Laplacian(gray, laplacian, CV_64F);
  cv::meanStdDev(laplacian, mean, stddev);
  quality->sharpness = stddev[0] * stddev[0];
  quality->missing_area_ratio = 0.0;  // 没有掩膜时不伪造
}

void EqualizeIllumination(const cv::Mat& gray, double module_px,
                          const BinarizeConfig& config,
                          cv::Mat* illumination, cv::Mat* equalized) {
  const int mean_win =
      detail::OddAtLeast(config.mean_filter_factor * module_px, 3);
  cv::Mat smoothed;
  cv::blur(gray, smoothed, cv::Size(mean_win, mean_win));

  const int close_win = detail::OddAtLeast(
      std::max(module_px + 2.0, config.close_factor * module_px), 5);
  const cv::Mat kernel =
      cv::getStructuringElement(cv::MORPH_RECT, cv::Size(close_win, close_win));
  cv::morphologyEx(smoothed, *illumination, cv::MORPH_CLOSE, kernel);

  cv::Mat illumination_f;
  illumination->convertTo(illumination_f, CV_32F);
  cv::max(illumination_f, 1.0, illumination_f);

  cv::Mat gray_f;
  gray.convertTo(gray_f, CV_32F);
  cv::Mat equalized_f;
  cv::divide(gray_f, illumination_f, equalized_f, config.scale_constant);
  equalized_f.convertTo(*equalized, CV_8U);
}

bool ValidateConfig(const BinarizeConfig& config, std::string* error) {
  const auto positive_finite = [](double value) {
    return std::isfinite(value) && value > 0.0;
  };
  if (!positive_finite(config.mean_filter_factor) ||
      !positive_finite(config.close_factor) ||
      !positive_finite(config.scale_constant)) {
    if (error) {
      *error = "mean_filter_factor, close_factor and scale_constant must be "
               "finite and positive";
    }
    return false;
  }
  if (!positive_finite(config.scanline_scale_min) ||
      !positive_finite(config.scanline_scale_max) ||
      config.scanline_scale_max < config.scanline_scale_min ||
      !positive_finite(config.scanline_fit_error_max) ||
      !positive_finite(config.scanline_bin_width_px) ||
      !std::isfinite(config.scanline_adaptive_c)) {
    if (error) {
      *error = "invalid scanline numeric configuration";
    }
    return false;
  }
  if (config.scanline_median_kernel < 3 ||
      config.scanline_median_kernel % 2 == 0) {
    if (error) {
      *error = "scanline median kernel must be odd and at least 3";
    }
    return false;
  }
  return true;
}

}  // namespace

BinarizeResult Binarizer::Process(const cv::Mat& gray,
                                  const BinarizeConfig& config) const {
  const auto start = std::chrono::steady_clock::now();
  BinarizeResult result;
  try {
    std::string config_error;
    if (!ValidateConfig(config, &config_error)) {
      result.status = Status::kInvalidInput;
      result.diagnostics = "binarize: " + config_error;
      return result;
    }

  if (!detail::IsGray8(gray)) {
    result.status = Status::kInvalidInput;
    result.diagnostics = "binarize: input must be CV_8UC1";
    return result;
  }
  if (gray.rows < 32 || gray.cols < 32) {
    result.status = Status::kInvalidInput;
    result.diagnostics = "binarize: image smaller than 32x32";
    return result;
  }

  result.original = config.return_original ? gray : cv::Mat();

  const auto t_denoise = std::chrono::steady_clock::now();
  cv::Mat prepared = ApplyDenoise(gray, config.denoise);
  result.denoise_ms = MillisecondsSince(t_denoise);

  const auto t_scale = std::chrono::steady_clock::now();
  result.scale = EstimateScanline(prepared, config);
  result.scale.elapsed_ms = MillisecondsSince(t_scale);

  if (result.scale.status != Status::kOk || result.scale.module_px <= 0.0) {
    result.status = Status::kNotFound;
    result.diagnostics = result.scale.diagnostics;
    result.elapsed_ms = MillisecondsSince(start);
    return result;
  }

  const auto t_equalize = std::chrono::steady_clock::now();
  EqualizeIllumination(prepared, result.scale.module_px, config,
                       &result.illumination, &result.equalized);
  result.equalize_ms = MillisecondsSince(t_equalize);

  ComputeQuality(gray, result.illumination, result.equalized, &result.quality);
  result.status = Status::kOk;
  result.diagnostics = "estimator=" +
                       std::string(EstimatorKindName(result.scale.method)) +
                       " module_px=" + std::to_string(result.scale.module_px) +
                       " confidence=" + std::to_string(result.scale.confidence);
  result.elapsed_ms = MillisecondsSince(start);
  return result;
  } catch (const cv::Exception& exception) {
    result.status = Status::kInternalError;
    result.diagnostics = std::string("binarize: OpenCV exception: ") + exception.what();
    result.elapsed_ms = MillisecondsSince(start);
    return result;
  } catch (const std::exception& exception) {
    result.status = Status::kInternalError;
    result.diagnostics = std::string("binarize: exception: ") + exception.what();
    result.elapsed_ms = MillisecondsSince(start);
    return result;
  }
}

bool LoadBinarizeConfig(const std::string& path, BinarizeConfig* config,
                        std::string* error) {
  if (config == nullptr) {
    if (error) {
      *error = "null config";
    }
    return false;
  }
  try {
    cv::FileStorage fs(path, cv::FileStorage::READ);
    if (!fs.isOpened()) {
      if (error) {
        *error = "cannot open config: " + path;
      }
      return false;
    }
    const cv::FileNode version_node = fs.root()["api_version"];
    if (!version_node.isNone()) {
      int version = 0;
      version_node >> version;
      if (version != qrscan::kApiVersion) {
        if (error) {
          *error = "unsupported api_version; upgrade the config to v2";
        }
        return false;
      }
    }

    cv::FileNode node = fs["binarize"];
    if (node.isNone()) {
      node = fs.root();
    }
    if (node.isNone()) {
      if (error) {
        *error = "config has no binarize section";
      }
      return false;
    }

    for (const char* key : {"adaptive_window_factor", "adaptive_c",
                            "return_equalized", "return_binary"}) {
      if (!node[key].isNone()) {
        if (error) {
          *error = std::string("removed v1 field '") + key +
                   "': step 4 now returns only optimized equalized gray";
        }
        return false;
      }
    }

    auto read_string = [&](const cv::FileNode& parent, const char* key,
                           std::string* value) {
      const cv::FileNode child = parent[key];
      if (!child.isNone()) {
        child >> *value;
      }
    };
    auto read_double = [&](const cv::FileNode& parent, const char* key,
                           double* value) {
      const cv::FileNode child = parent[key];
      if (!child.isNone()) {
        child >> *value;
      }
    };
    auto read_int = [&](const cv::FileNode& parent, const char* key,
                        int* value) {
      const cv::FileNode child = parent[key];
      if (!child.isNone()) {
        child >> *value;
      }
    };
    auto read_bool = [&](const cv::FileNode& parent, const char* key,
                         bool* value) {
      const cv::FileNode child = parent[key];
      if (!child.isNone()) {
        int raw = *value ? 1 : 0;
        child >> raw;
        *value = raw != 0;
      }
    };

    std::string estimator;
    read_string(node, "estimator", &estimator);
    if (!estimator.empty() && estimator != "scanline") {
      if (error) {
        *error = "unsupported estimator: " + estimator;
      }
      return false;
    }
    config->estimator = EstimatorKind::kScanline;

    std::string denoise;
    read_string(node, "denoise", &denoise);
    if (denoise == "none") {
      config->denoise = DenoiseKind::kNone;
    } else if (denoise == "median3") {
      config->denoise = DenoiseKind::kMedian3;
    } else if (denoise == "bilateral") {
      config->denoise = DenoiseKind::kBilateral;
    } else if (denoise == "gaussian") {
      config->denoise = DenoiseKind::kGaussian;
    } else if (!denoise.empty()) {
      if (error) {
        *error = "unsupported denoise: " + denoise;
      }
      return false;
    }

    read_double(node, "mean_filter_factor", &config->mean_filter_factor);
    read_double(node, "close_factor", &config->close_factor);
    read_double(node, "scale_constant", &config->scale_constant);
    read_bool(node, "return_original", &config->return_original);

    const cv::FileNode scanline_node = node["scanline"];
    if (!scanline_node.isNone()) {
      read_int(scanline_node, "median_kernel",
               &config->scanline_median_kernel);
      read_double(scanline_node, "scale_min", &config->scanline_scale_min);
      read_double(scanline_node, "scale_max", &config->scanline_scale_max);
      read_double(scanline_node, "fit_error_max",
                  &config->scanline_fit_error_max);
      read_double(scanline_node, "bin_width_px",
                  &config->scanline_bin_width_px);
      read_double(scanline_node, "adaptive_c",
                  &config->scanline_adaptive_c);
    }
    return ValidateConfig(*config, error);
  } catch (const cv::Exception& exception) {
    if (error) {
      *error = exception.what();
    }
    return false;
  }
}

}  // namespace qrscan::binarize
