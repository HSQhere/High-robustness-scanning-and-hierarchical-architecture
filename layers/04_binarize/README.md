# 04_binarize：尺度估计与优化光照均衡

> 历史目录名和 C++ 类型名 `binarize` 为兼容保留；当前生产流程**不再输出二值图**。

## 1. 当前职责

输入 `CV_8UC1` 灰度 ROI，完成：

1. 可选去噪；
2. 用 scanline 估计单模块宽度 `module_px`；
3. 以 `mean=2×module、close=5×module、scale=200` 估计光照并做除法均衡；
4. 返回光照背景、均衡灰度图、尺度与质量指标。

`equalized` 是**唯一正式解码输入**。`original` 只用于 CLI/评估的调试对照，不构成另一条生产解码路径。

## 2. 当前算法

```text
gray
→ optional denoise
→ scanline module_px
→ meanBlur(window = OddAtLeast(2 × module_px, 3))
→ Close(window = OddAtLeast(max(module_px + 2, 5 × module_px), 5))
→ equalized = gray / max(illumination, 1) × 200
→ quality
```

scanline 内部仍使用 Otsu/自适应阈值生成候选掩膜，再寻找 `1:1:3:1:1` 游程。这些掩膜只服务于尺度估计，**不是输出给解码器的二值图**，不得误删。

当前只有 scanline，因此 `Binarizer::Process` 直接调用 `EstimateScanline`，不再使用估计器多态工厂或堆分配。

## 3. 输入 / 输出

### 输入

- 8-bit 单通道灰度图；
- 宽高均至少 32；
- 颜色图由 CLI 显式转灰度，核心接口不隐式转换。

### `BinarizeResult`

| 字段 | 含义 |
|---|---|
| `original` | 可选调试输入浅拷贝，不是生产回退 |
| `illumination` | 闭运算估计的光照背景 |
| `equalized` | 唯一正式解码输入，`CV_8UC1` |
| `scale` | `module_px`、支持度、置信度、歧义、耗时 |
| `quality` | 饱和、暗区、光照平坦度、局部对比度、清晰度 |
| `elapsed_ms` | 整个 `Process`，不含解码 |

API 当前为 **v2**。`binary`、`binary_ms`、`binary_dark_ratio`、最终 `adaptive_*`、`return_equalized` 和 `return_binary` 已删除。

## 4. 默认配置

| 参数 | 当前默认 | 方向 |
|---|---:|---|
| `mean_filter_factor` | **2.0** | 围绕 2 做小范围微调 |
| `close_factor` | **5.0** | 围绕 5 做小范围微调 |
| `scale_constant` | **200** | 仅作灰度倍率对照 |
| `denoise` | `none` | 小样本比较 median3 等，不默认增加成本 |
| `scanline.adaptive_c` | 3.0 | 仅尺度估计内部参数 |

`return_original` 仅控制调试输出。JSON 示例为 v2；显式旧版本或旧二值化字段会返回迁移错误，不能静默继续使用。

## 5. C++ 接口与文件

```cpp
qrscan::binarize::Binarizer binarizer;
BinarizeConfig config;  // mean=2, close=5, scale=200
BinarizeResult result = binarizer.Process(gray, config);
// 正式解码：decoder.Decode(result.equalized)
```

- `include/qrscan/binarize/binarizer.hpp`：`Binarizer`、独立 `EstimateScanline`、配置加载。
- `src/binarizer.cpp`：去噪、均衡、质量和 JSON 解析。
- `src/scale_estimator_scanline.cpp`：scanline 尺度估计。

目录/类型名暂不改名，避免与算法无关的跨层迁移。

## 6. CLI 与评估

单图 CLI 输出：

```text
input_gray.png
illumination.png
equalized.png
montage.png       # input / illumination / equalized 三栏
result.json       # api_version=2
```

批量 eval 保留 `original` 仅作基线，主指标为 `equalized`。CSV、JSON 和报告不再包含 binary 或 union；预处理耗时不包含解码。

## 7. 实验结论与边界

主验证 held-out synthetic：

- 原图 168/324；
- 优化均衡 222/324；
- Paper 1 最佳调参 130/324。

实验中的 Paper 2 `2×Size` 与两路并集仅保留作历史对照，**当前生产先采用优化均衡单路，不设置 Paper 2 备用回退**。实验数据和图片见 [`experiments/README.md`](experiments/README.md)。

C++ 与 Python 实验的尺度估计器和解码器并不完全相同，因此 Python 正确率不能直接视为生产保证。53 张 C++ smoke 主要验证尺度与输出契约；目标 WeChat 的联合回归仍需单独执行。

## 8. 后续微调方向

只允许围绕当前单路做受控小实验：

1. `mean_filter_factor` 在 2 附近、`close_factor` 在 5 附近的小范围组合；
2. `scale_constant` 与去噪对暗区动态范围和失败集合的影响；
3. scanline 在小模块、模糊和透视下的稳定性；
4. 真实 ROI 上的 equalized 单路正确率、Process p50/p95 与失败原因。

不再扩展 adaptive C、Niblack、Paper 1 二值化或多路 union。已饱和的高亮区域不可通过均衡恢复，应转上游曝光/重拍或失败诊断，而不是在步骤 4 内新增算法路线。

## 9. 验证

```bash
cmake --build build -j 4
./build/test_binarize

./build/qrscan_cli \
  --image layers/04_binarize/data/input/qr_samples/clean_200_00.png \
  --config config/pipeline.example.json --out out/step4_v2

./build/qrscan_eval \
  --dataset layers/04_binarize/data/input/qr_samples \
  --config config/pipeline.example.json --variants scanline --no-save \
  --out layers/04_binarize/experiments/results/current_cpp
```

测试检查默认参数、均衡与光照图确定性、53 张 smoke、v2 配置加载和旧字段拒绝。性能结论必须注明机器、OpenCV 和数据集，不把单次测量写成固定延迟承诺。
