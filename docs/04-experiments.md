# 04 实验：数据、指标、矩阵与复现规范

> 目标：让任何队员拿到同一份数据、同一份配置、同一个 commit，就能复现同一张表。
> 当前实验只覆盖**步骤 4（尺度估计 + 优化光照均衡）**；其余阶段只有接口，没有可报告的数据。

## 1. 数据集

### 1.1 数据来源

| 数据集 | 位置 | 内容 | 用途 | 是否入库 |
|---|---|---|---|---|
| `qr_samples` | `layers/04_binarize/data/input/qr_samples/` | 53 张唯一图：40 光照 + 11 基础条件 + 2 透视条件 | 步骤 4 主实验 | **是** |
| 实拍 ROI | 后续阶段自行采集 | 多角度、遮挡、镜面光、色温、缩放 | 真实失败边界 | 当前未纳入 |

当前仓库只保留步骤 4 需要的 53 张唯一图（1.7 MB），不依赖外部路径、环境变量或数据集注册表。清单见 `layers/04_binarize/data/input/qr_samples/manifest.csv`。

### 1.2 划分规则

- **调参集 / 冻结验收集物理隔离**，同一帧及其裁切、增强派生图不得跨集。
- 当前只有合成集，**没有正式验收集**；所有结果只能称“实验”，不能称“验收通过”。
- 40 张光照样本与 11 个基础条件用于调参/行为检查；2 个透视条件只做行为检查；正式冻结集待现场采集后建立。
- 任何新增样本必须登记：来源、采集参数、真值、许可、是否可入库。

### 1.3 真值与命名

- 文件名含义：`<条件>_<参数>_<序号>.png`，例如 `far_120_00.png`、`illum_glare_hard_a090_00.png`。
- 模块真值来自生成器（旧 `tools/qr_eval`）：
  - `clean_320=12.8 px`、`clean_200=8.0`、`far_120=4.8`、`far_80=3.2`、`dim/blur=9.6`；
  - `illum_*=8.0`；
  - 旋转图按扫描线投影 `9.6 / cos(θ)` 计（仅对扫描线有意义）。
- 透视条件没有精确单模块真值，只统计解码与失败模式。
- `manifest.csv` 记录期望文本（当前统一 `156+123+516+231`）与真值。

## 2. 指标

### 2.1 模块尺度估计

| 指标 | 定义 | 说明 |
|---|---|---|
| `fail` | 没有返回有效 `module_px` | 不能把 0 当有效值 |
| `ambiguous` | 最高分箱支持度 < 2 | 有值但不可信 |
| `error_mean/max` | `|estimate - gt|` 的均值/最大值（px） | 只在有真值的图上统计 |
| `le_0_5` / `le_1` | 误差 ≤0.5 / ≤1.0 px 的图数 | 便于看分布 |
| `latency_p50/p95` | 估计器自身耗时 | 不含下游解码 |

### 2.2 解码

必须分别报告：

- `original`：原图直接解码，仅作评估基线。
- `equalized`：优化均衡灰度图解码，作为正式生产单路指标。
- 按后端分：`cv2.QRCodeDetector`、`WeChatQRCode`、`ZXing`、`Quirc`。
- 任务码合法率：文本非空 **且** `ParseTaskCode` 通过。

不再报告 binary 或多路 union。历史 union 可以解释旧实验，但不能作为当前生产正确率。

### 2.3 质量与代价

| 指标 | 定义 | 用途 |
|---|---|---|
| `saturated_ratio` | 灰度 ≥250 的像素比例 | 判断信息是否不可逆丢失 |
| `dark_ratio` | 灰度 ≤5 的像素比例 | 判断欠曝/阴影死区 |
| `missing_area_ratio` | 不可读模块面积 / 码面积 | 触发修补/重拍 |
| `psnr/ssim` | 与 clean 参考图比较 | 合成集增强质量 |
| `cnn_latency_ms` | 修补/超分模型耗时 | 代价函数 |
| `cnn_uncertainty` | 重建残差/不确定性 | 生成结果可信度 |

### 2.4 延迟

- 报告 p50/p95/p99，不用平均值代替尾延迟。
- 必须注明：机器、CPU/GPU、OpenCV/后端版本、图像尺寸、是否含模型加载。
- 旧实验的 Python 耗时**不能**直接当作 C++/Jetson 指标。

## 3. 步骤 4 实验矩阵

### E4.1 估计器对照（核心）

| 变体 | 说明 |
|---|---|
| `scanline` | 多阈值 + 1:1:3:1:1 游程，0.5 px 分箱，支持度/拟合误差打分 |

> 2026-11-24 已移除 `canny_*` 与 `hybrid`。下表其余行与后续历史数据仅用于解释旧实验，不能再复现。

数据：40 张 `illum_*`、11 个基础条件、2 个透视条件（各取一张唯一图，共 53 张）。
输出：模块误差、失败/歧义、original/equalized 基线解码、p50/p95 耗时。
当前 C++ smoke 采用 scanline + 优化均衡单路；旧 Canny/hybrid 数字只作历史摘要。

### E4.2 当前方案的小范围微调

| 因子 | 水平（按实际实验记录） | 观察指标 |
|---|---|---|
| 去噪 | none / median3（必要时再比较其他） | equalized 正确率、模块误差、耗时 |
| 均值窗 | 2×module 附近少量候选 | 暗区动态范围、失败集合 |
| 闭运算核 | 5×module 附近少量候选 | 光照图平坦度、失败集合 |
| 缩放常数 | 以 200 为中心的少量候选 | 灰度对比与过曝比例 |

每次只变一个因子；不再扫描 adaptive C、阈值方式或新增二值化路线。

### E4.3 单路失败分析

- 主报告必须给 equalized 单路正确率，不用 union 掩盖失败。
- 对失败图记录：尺度估计、饱和比例、暗区动态范围、模糊与几何状态。
- 只有重复实验显示稳定收益且成本可接受，才调整冻结默认值。

### E4.4 真实 ROI 抽查

- 从后续现场采集的 ROI 帧（多角度/遮挡/镜面光/色温/缩放）抽帧后跑步骤 4。
- 观察 `saturated_ratio`、`missing_area_ratio` 是否能区分可恢复与不可恢复。

### E4.5 C++ 与 Python 黄金对照

- 同一输入与参数下比较 `illumination/equalized`，逐像素容差 `≤1`。
- 模块尺度差异为 0（量化后）或浮点容差 `≤1e-3 px`。
- 扫描线内部的 Otsu/自适应掩膜不是最终二值输出，不要求生成 binary 参考图。

### E4.6 与解码的联合实验

- 固定 WeChat，报告 equalized 单路成功率、Process 与解码耗时、三帧收益。
- original 只作基线；任务码合法率单独统计，不能只看文本非空。

### E4.7 当前生产方向

- 代码、数据和最终说明统一在 [`layers/04_binarize/experiments/README.md`](../layers/04_binarize/experiments/README.md)。
- 生产只采用 `mean2/close5/scale200` 优化均衡灰度图直送 WeChat，**不设置 Paper 2 备用**。
- held-out synthetic 历史对照：原图 168/324、优化均衡 222/324、Paper 1 最佳调参 130/324；Paper 2 与两路并集只用于解释取舍。
- 不再保留 Niblack、严格论文中间图或旧参数扫描；Paper 1 仅保留最终对照行。

## 4. 旧实验基线（历史摘要，不再复现）

> 来源：旧 `perception` 工程，Python + OpenCV 4.10，合成集；**不是 C++/Jetson 数据**。
> 详细数据见旧仓库 `tests/qrv2/qr_dynamic_illumination_demo/experiments/README.md`。

### 4.1 估计器对照（40 张光照 + 11 基础 + 2 透视）

| 数据集 | 变体 | 失败 | 模块误差 mean/max (px) | 三路解码 orig/eq/bin/union | p50 |
|---|---|---:|---|---|---:|
| 40 光照 | scanline | 0 | 0 / 0 | 37 / 39 / 39 / **40** | 105–116 ms |
| 40 光照 | canny_norm | 0 | 0.06 / 0.143 | 37 / 39 / 39 / **40** | 23–25 ms |
| 40 光照 | canny_norm_round | 0 | 0 / 0 | 37 / 39 / 39 / **40** | 23–25 ms |
| 11 基础 | scanline | 0 | 0.078 / 0.215 | 11 / 11 / 10 / **11** | 137–153 ms |
| 11 基础 | canny_strict | **2** | 0.83 / 6.457 | 9 / 9 / 8 / 9 | 19–22 ms |
| 11 基础 | canny_norm | 0 | 0.931 / 6.171 | 11 / 11 / 10 / **11** | 32–33 ms |
| 2 透视 | scanline | 0 | — | 1 / 1 / 1 / 1 | 98–109 ms |
| 2 透视 | canny_norm | 0 | — | 1 / 1 / 1 / 1 | 19 ms |

> 表中 `orig/eq/bin/union` 是成功张数；2 个透视条件里只有 `persp_15` 可解，`persp_30` 三路都失败。

关键结论：

1. 正常 8 px 模块上，Canny 与扫描线解码等价；Canny 在 Python 下快 4.5–7 倍。
2. `canny_strict` 是尺度相关的，小模块/大角度会直接失败；`canny_norm` 更接近论文“比例向量”的原意。
3. `blur_1` 上所有 Canny 变体都估成 3.0–3.4 px（真值 9.6），扫描线正确；必须加置信度门控 + 回退。
4. 透视下两者都不可靠；透视问题应由 ROI/几何解决，不是尺度估计器。
5. 二值图单路最高 39/40，三路并集 40/40；**不能只保留二值图**。

### 4.2 边界

- 旧实验是 280×280 合成图和少量 1280×800 实拍帧，不是 8MP ROI。
- 光照集部分样本原图即可解码，提升主要集中在 `glare_hard`；不能夸大成“通用提升”。
- 论文参数（Canny 阈值、Close1 核、比例容差）未公开，当前是工程复现，不是官方实现。

### 4.3 C++ 实测（2026-11-23，OpenCV 4.14）

环境：MSYS2 GCC 16.2、OpenCV 4.14、`denoise=none`、53 张唯一图。
历史表格保留用于追溯，旧结果文件已清理；当前有效结果见 [`experiments/README.md`](../layers/04_binarize/experiments/README.md)。

| 数据集 | 变体 | 失败 | 歧义 | 模块误差 mean/max (px) | 三路解码 orig/eq/bin/union | p50/p95 (ms) |
|---|---|---:|---:|---|---:|---:|
| 40 光照 | scanline | 0 | 0 | 0.00 / 0.00 | 37/38/39/**40** | 1.46 / 1.75 |
| 40 光照 | canny_norm | 0 | 0 | 0.06 / 0.14 | 37/38/39/**40** | 1.16 / 1.38 |
| 40 光照 | hybrid | 0 | 0 | 0.06 / 0.14 | 37/38/39/**40** | 2.32 / 2.88 |
| 11 基础 | scanline | 0 | 0 | 0.08 / 0.21 | 11/11/10/**11** | 2.34 / 4.17 |
| 11 基础 | canny_strict | 2 | 3 | 0.83 / 6.46 | 11/9/8/**11** | 1.50 / 3.93 |
| 11 基础 | canny_norm | 0 | 0 | 0.93 / 6.17 | 11/11/10/**11** | 1.41 / 3.64 |
| 11 基础 | hybrid | 0 | 0 | **0.04 / 0.19** | 11/11/10/**11** | 3.42 / 5.57 |
| 2 透视 | scanline / canny_norm / hybrid | 0 | 0 | — | 1/1/1/**1** | 1.2–2.8 |
| 全部 53 | scanline | 0 | 0 | 0.02 / 0.21 | 49/50/50/**52** | 1.51 / 2.58 |
| 全部 53 | canny_norm | 0 | 0 | 0.25 / 6.17 | 49/50/50/**52** | 1.17 / 1.78 |
| 全部 53 | hybrid | 0 | 0 | **0.06 / 0.19** | 49/50/50/**52** | 2.39 / 3.70 |

C++ 结论：

1. `hybrid` 在 53 张上 0 失败，模块误差 max 0.19 px；`blur_1` 与 `rot_45` 都正确回退到扫描线。
2. `canny_strict` 仍有 2 张失败、5 张歧义；`canny_norm` 无失败，但 `blur_1` 误差 6.17 px（“自信地错”）。
3. `hybrid` 的 p50 约 2.4 ms，代价是同时跑两路；相比 Python 的 100+ ms 已不是瓶颈。
4. 解码仍用 `cv2.QRCodeDetector` 的非空文本计数，任务码合法性尚未接入。
5. 与旧 Python 基线相比，Equalized 单路从 39/40 变为 38/40，属于 OpenCV 版本/解码器差异；union 仍为 40/40。

## 5. 复现规范

### 5.1 目录

```text
layers/<阶段>/experiments/
├── configs/                 # 本实验的 JSON 配置
├── results/
│   └── <run_id>/
│       ├── run_meta.json    # commit / 版本 / 配置哈希 / 数据哈希 / 机器
│       ├── metrics.json     # 聚合指标
│       ├── per_image.csv    # 逐图结果
│       └── report.md        # 人读报告
└── README.md                # 如何运行
```

`data/output/` 只放可视化中间图（默认不入 Git）；`experiments/results/` 放可提交的小结果文件。

### 5.2 `run_meta.json` 必填

```json
{
  "run_id": "20261123T120000Z_scanline_vs_canny",
  "git_commit": "<sha>",
  "git_dirty": false,
  "api_version": 2,
  "opencv_version": "4.x.x",
  "backend_versions": {"wechat": "...", "zxing": "..."},
  "config_path": "configs/estimator_compare.json",
  "config_sha256": "...",
  "dataset_manifest": "layers/04_binarize/data/input/qr_samples/manifest.csv",
  "dataset_sha256": "...",
  "machine": {"os": "...", "cpu": "...", "gpu": "...", "ram_gb": 0},
  "started_at": "...",
  "finished_at": "..."
}
```

### 5.3 运行入口（待实现）

```text
apps/qrscan_eval --config <json> --dataset <registry-key> --out <run_dir>
apps/qrscan_cli  --image <path> --estimator scanline --out <dir>
```

在入口实现前，实验脚本可以先用 Python 参考实现；结果必须标注“未接入 C++”。

## 5.1 当前方案的复现边界

步骤 4 的当前实验与生产均收敛为“优化均衡灰度图直送 WeChat”。Paper 2 `2×Size` 和两路并集只保留作历史对照，不进入生产路由。冻结参数、主验证结果、两张对比图和运行命令统一维护在
[`layers/04_binarize/experiments/README.md`](../layers/04_binarize/experiments/README.md)，不再保留独立论文复现文档和旧参数扫描入口。

保留的逐图数据仍区分调参来源与 held-out 来源；所有路径从实际输入自动估计 Size。Paper 1 最佳调参只作历史对照，没有对齐 GT 时不报告 PSNR/SSIM/模块错误率。OpenCV 5 使用内建 WeChat ONNX；历史单次延迟不能视为 Jetson 指标。

## 6. 报告模板

```markdown
# <实验名> 结果

## 设置
- 数据：<数据集/子集/数量/真值>
- 配置：<路径 + 哈希>
- 环境：<commit/OpenCV/后端/机器>
- 对照：<变体列表>

## 聚合结果
| 变体 | 失败 | 歧义 | 模块误差 mean/max | 解码 orig/equalized | p50/p95 |
...

## 逐图异常
| 图 | 现象 | 原因 | 是否可回退 |
...

## 结论
1. ...
2. ...

## 限制
- ...
```

## 7. 数据许可与大文件

- 外部数据集（Szentandrási、Dubská 等）必须保留 LICENSE 与 PROVENANCE；不得把未授权数据提交到仓库。
- 视频、完整数据集、模型权重中体积较大的部分不入普通 Git；当前步骤 4 的 53 张图直接随仓库提交。
- 删除/移动数据前必须确认没有实验引用；清单哈希变化要写进 `run_meta.json`。

## 8. 当前缺口

- [ ] 正式 8MP 相机、120° 视场、真实光照的 ROI 验收集。
- [ ] C++ 实现与 Python 黄金对照。
- [ ] Jetson Orin NX 上的 p50/p95 延迟。
- [ ] 多重曝光/修补网络的真实样本与代价标定。
- [ ] 任务码合法率的独立统计（旧实验主要看文本非空）。
