# 步骤 4：优化均衡单路（Paper 2 仅作历史对照）

## 结论

**当前生产只采用一条路径**：`mean=2×module、close=5×module、scale=200` 的动态光照均衡，输出灰度图直接送 WeChat，**不经过二值化，也不设置 Paper 2 生产备用**。

Paper 2 `Sauvola 2×Size、k=0.2、R=128、3×3 opening` 及其两路覆盖只保留作历史实验对照。Niblack 和 Paper 1 二值化不再作为当前方案。

## 二值化与仅均衡的差距

所有方法使用同一输入、OpenCV 5 内建 WeChat ONNX 模型，并要求去首尾空白后的解码文本与真值一致。所有路径都在实际退化输入上估计 Size。

主验证集为：18 张排除调参来源的 real、5 张 Paper 1 输入图、324 张按来源 ROI 隔离的 held-out synthetic。

| 路径 | real | Paper 1 图 | held-out synthetic | synthetic 正确率 |
|---|---:|---:|---:|---:|
| 原图 | 18/18 | 5/5 | 168/324 | 51.9% |
| 默认均衡 mean1/close3/s200 | 18/18 | 5/5 | 219/324 | 67.6% |
| **优化均衡 mean2/close5/s200** | **18/18** | **5/5** | **222/324** | **68.5%** |
| Paper 1 最佳调参二值化 | 18/18 | 4/5 | 130/324 | 40.1% |
| Paper 2 2×Size（历史对照） | **18/18** | **5/5** | **213/324** | **65.7%** |
| **优化均衡或 Paper 2** | **18/18** | **5/5** | **231/324** | **71.3%** |

相对原图，优化均衡在主验证中救回 61 张、损失 7 张，净增 54；Paper 2 历史单臂救回 55 张、损失 10 张，净增 45。两路合并比仅优化均衡再多覆盖 9 张，这是不采用生产备用的已知覆盖率代价。

“优化均衡或 Paper 2”是从同图单臂结果计算的历史覆盖并集；离线 `run.py` 保留该早停组合用于复核。生产当前只执行优化均衡单路，不调用 Paper 2。

暗区 `gray≤80` 的 p95−p5 中位数：

| 数据集 | 原图 | 默认均衡 | 优化均衡 |
|---|---:|---:|---:|
| real | 50 | 86 | **92** |
| synthetic | 53 | 121 | **125** |
| Paper 1 图 | 51 | 178 | **202** |

这说明均衡能扩大暗区动态范围，但不保证每张图都能解码；已经饱和的高亮区域无法靠均衡或二值化恢复。

## 图片证据

绿框表示 WeChat 正确解码，红框表示失败。图片只保留原图、默认均衡、优化均衡、Paper 1 最佳调参和 Paper 2 历史对照五列。

![五路对比](results/current/comparison.png)

![暗区均衡](results/current/dark_equalization.png)

## 保留的数据

`results/current/` 仅保留主验证数据：

- `per_image.csv`：347 张主验证输入 × 五个必要对照臂，共 1735 行。
- `by_condition_validation.csv`：synthetic 按光照类型和严重度汇总。
- `metrics.json`：正确率、配对变化和两路覆盖。
- `run_meta.json`：模型身份、环境、来源 ROI 划分及冻结参数。
- 上述两张 PNG。

原始输入位于 `data/`：22 个 600×600 实拍 ROI、5 张 Paper 1 输入图及其 manifest。原始实拍 JPG 也保留，避免删除 Git 忽略的数据后无法重新裁切。396 张 synthetic 在运行时生成，不占额外磁盘。

数据来源：Szentandrási QR 子集与 Chen 等 Paper 1 Figure 9–13（Electronics 2023, 12, 4134），均按原数据说明的 CC BY 4.0 使用。Paper 1 只保留 `type*_a.png` 实际输入；manifest 中旧 `size3` 字段不参与当前自动估计。

## 运行

需要 `numpy` 和带 `wechat_qrcode` 的 `opencv-contrib-python`。

```bash
cd layers/04_binarize/experiments
python -m pip install -r requirements.txt

# 最小测试
python -m unittest discover -s tests -v

# 小冒烟：2 个来源 ROI，tune-source/held-out 各 1 个
python run.py --max-bases 2 --tune-bases 1 --out results/smoke

# 完整复验；输出不会覆盖 results/current 的历史主证据
python run.py --out results/reproduced
```

OpenCV 5 明确使用内建 ONNX。OpenCV 4 才需要 `--models /path/to/wechat_qrcode`，目录包含 detect/sr 四个 Caffe 文件。

新入口只实现原图、默认均衡、优化均衡、Paper 2 和两路早停组合。Paper 1 的旧调参算法不重复保留，其实验行作为历史对照留在 CSV 中。`--tune-bases` 仅用于复现原来的来源隔离，不再进行参数扫描。

## 边界

- ROI 已由解码器四边形裁切并透视校正，结果不是端到端检测率。
- 论文作者的 80 张数据未公开，不声称复现论文的 95%/98.75% 等头条百分比。
- 历史耗时尚为单次本机测量，只作相对比较，不是 Jetson 或稳定生产延迟。
- 生产 C++ 已升级为 API v2 并切换为优化均衡单路；离线 Paper 2 代码只用于复核历史对照，不代表生产备用。
