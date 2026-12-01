// 步骤 4 的公开接口。
#pragma once

#include "qrscan/common/binarize_types.hpp"

namespace qrscan::binarize {

// 对外门面：去噪 → 尺度估计 → 优化光照均衡 → 质量指标。
class Binarizer {
 public:
  BinarizeResult Process(const cv::Mat& gray, const BinarizeConfig& config) const;
};

// 独立入口，便于实验与单元测试。
ScaleEstimate EstimateScanline(const cv::Mat& gray, const BinarizeConfig& config);

// 配置解析：读取 JSON 中的 "binarize" 节；失败时保留默认值并返回 false。
bool LoadBinarizeConfig(const std::string& path, BinarizeConfig* config,
                        std::string* error);

}  // namespace qrscan::binarize
