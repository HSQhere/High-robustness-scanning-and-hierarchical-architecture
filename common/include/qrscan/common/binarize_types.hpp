// 步骤 4（尺度估计 + 优化光照均衡）的公共类型与配置。
#pragma once

#include <string>

#include <opencv2/core.hpp>

#include "qrscan/common/types.hpp"

namespace qrscan::binarize {

enum class EstimatorKind {
  kScanline,
};

enum class DenoiseKind {
  kNone,
  kMedian3,
  kBilateral,
  kGaussian,
};

struct ScaleEstimate {
  Status status = Status::kNotFound;
  EstimatorKind method = EstimatorKind::kScanline;
  double module_px = 0.0;
  double confidence = 0.0;
  int support = 0;
  int candidates = 0;
  double fit_error = 0.0;
  bool ambiguous = false;
  double elapsed_ms = 0.0;
  std::string diagnostics;
};

struct BinarizeConfig {
  EstimatorKind estimator = EstimatorKind::kScanline;
  DenoiseKind denoise = DenoiseKind::kNone;

  // 当前主方案的冻结默认值；后续只做小范围微调。
  double mean_filter_factor = 2.0;
  double close_factor = 5.0;
  double scale_constant = 200.0;

  bool return_original = true;  // 仅用于调试展示；解码输入是 equalized。

  // 扫描线估计器参数。
  int scanline_median_kernel = 3;
  double scanline_scale_min = 1.25;
  double scanline_scale_max = 100.0;
  double scanline_fit_error_max = 0.48;
  double scanline_bin_width_px = 0.5;
  double scanline_adaptive_c = 3.0;
};

struct BinarizeQuality {
  double saturated_ratio = 0.0;
  double dark_ratio = 0.0;
  double mean_gray = 0.0;
  double std_gray = 0.0;
  double illumination_mean = 0.0;
  double illumination_std = 0.0;
  double illumination_cv = 0.0;   // std/mean，越小越平坦
  double local_contrast = 0.0;    // 均衡图标准差
  double sharpness = 0.0;         // 灰度 Laplacian 方差
  double missing_area_ratio = 0.0;
};

struct BinarizeResult {
  Status status = Status::kInvalidInput;
  cv::Mat original;       // 输入灰度的浅拷贝；默认保留
  cv::Mat illumination;
  cv::Mat equalized;      // 唯一正式解码输入，CV_8UC1 灰度图。
  ScaleEstimate scale;
  BinarizeQuality quality;
  double elapsed_ms = 0.0;
  double denoise_ms = 0.0;
  double equalize_ms = 0.0;
  std::string diagnostics;
};

const char* EstimatorKindName(EstimatorKind kind);
const char* DenoiseKindName(DenoiseKind kind);

}  // namespace qrscan::binarize
