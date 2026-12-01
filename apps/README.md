# apps：命令行与评估入口

## `qrscan_cli`

单图/单帧调试：

```text
qrscan_cli --image <path> [--config <json>] [--estimator scanline] --out <dir>
```

输出：

- `input_gray.png`
- `illumination.png`
- `equalized.png`
- `montage.png`：input / illumination / equalized 三栏
- `result.json`：API v2、模块尺度、耗时和质量指标，不含解码或 binary 字段

`--mean-factor`、`--close-factor`、`--scale-constant` 用于小范围微调，默认 2/5/200。旧 `--adaptive-c` 和未知参数明确报错。

## `qrscan_eval`

批量评估：

```text
qrscan_eval --config <json> --dataset <dir> --out <run_dir>
```

输出 `run_meta.json`、`metrics.json`、`per_image.csv`、`report.md`。`original` 仅作基线，`equalized` 是正式单路指标；不再输出 binary 或 union。

## 规则

- `apps/` 负责文件 I/O、参数解析、数据集遍历；阶段模块保持无文件 I/O。
- 所有入口支持 `--config`，v1 配置和已删除字段明确报错。
- 退出码：0 成功；非 0 表示运行失败（不是“没解出码”）。
- 不在这里实现算法；只编排阶段与输出。

## 当前状态

两个入口均已实现，并已完成步骤 4 v2 单路化。
