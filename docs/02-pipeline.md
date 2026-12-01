# 02 流水线：步骤、状态机与回退

> 本文描述**目标流程**。步骤 4 已实现并单路化：scanline + 优化光照均衡；其余阶段为接口骨架。
> 步骤编号：1 采集+ROI、2 重映射/裁切、3 修补/透视、4 尺度估计+优化光照均衡、5 解码+三帧校验、6 质量判别、7-1/7-2 恢复分支。

## 1. 完整数据流

```mermaid
flowchart TD
    subgraph S0["初始化"]
        A0["相机固定参数"]
    end

    subgraph S1["步骤 1：采集与 ROI"]
        A1["采集原始帧"]
        A2["ROI 检测"]
        A3{"命中?"}
    end

    subgraph S2["步骤 2：几何"]
        B1["ROI 四角重映射"]
        B2["原分辨率裁切"]
        B3{"模块过小?"}
        B4["可选超分"]
    end

    subgraph S3["步骤 3：修补与透视"]
        C1{"边界损坏?"}
        C2["传统 CV 修补"]
        C3["透视校正"]
    end

    subgraph S4["步骤 4：尺度与优化均衡"]
        D1["可选去噪"]
        D2["scanline 估计 module_px"]
        D3["mean=2×module"]
        D4["close=5×module 估计光照"]
        D5["gray / illumination × 200"]
        D6["输出均衡灰度图 equalized"]
    end

    subgraph S5["步骤 5：解码与三帧校验"]
        E1["WeChat QR 主后端"]
        E2{"文本非空?"}
        E3["任务码校验"]
        E4{"三帧一致?"}
    end

    subgraph S6["步骤 6：质量判别"]
        F1["饱和 / 暗区 / 尺度置信度"]
        F2["代价函数选择动作"]
    end

    subgraph S7A["步骤 7-1：多重曝光"]
        G1["调整曝光后重新采集"]
    end

    subgraph S7B["步骤 7-2：CNN 修补"]
        H1["受损区域掩膜 + 修补"]
    end

    ACC["输出任务码 + 诊断"]
    FAIL["失败 + 可解释原因"]

    A0 --> A1 --> A2 --> A3
    A3 -->|"是"| B1
    A3 -->|"否"| FAIL
    B1 --> B2 --> B3
    B3 -->|"是"| B4
    B4 --> C1
    B3 -->|"否"| C1
    C1 -->|"是"| C2
    C2 --> C3
    C1 -->|"否"| C3
    C3 --> D1
    D1 --> D2 --> D3 --> D4 --> D5 --> D6
    D6 --> E1
    E1 --> E2
    E2 -->|"空"| E1
    E2 -->|"非空"| E3
    E3 --> E4
    E4 -->|"通过"| ACC
    E4 -->|"不通过"| F1
    F1 --> F2
    F2 -->|"微调参数 / 重试估计"| D1
    F2 -->|"过曝/欠曝"| G1
    G1 --> E1
    F2 -->|"局部损坏"| H1
    H1 --> E1
    F2 -->|"几何不可信"| B1
    F2 -->|"不可恢复"| FAIL
```

## 2. 每步的输入、输出与失败语义

| 步骤 | 输入 | 输出 | 成功条件 | 失败语义 |
|---|---|---|---|---|
| 初始化 | 配置 | `CameraSettings` | 参数在相机界内 | `kInvalidInput` / `kModelUnavailable` |
| 采集 | `CameraSettings` | `Frame` | 非空、曝光未截断 | `kTimeout` / `kInvalidInput` |
| ROI | 640×640 副本 | `RoiProposal` | 四角合理 | `kNotFound` |
| 重映射/裁切 | 原图 + quad | `RoiImage` | 输出非空 | `kInvalidInput` |
| 超分 | `RoiImage` + `module_px` | 放大 ROI | 模块达到下限 | `kLowConfidence` / `kModelUnavailable` |
| 透视/修补 | `RoiImage` | 校正/修补 ROI | 无伪影 | `kInvalidInput` / `kLowConfidence` |
| 步骤 4 | 灰度 ROI | `illumination` + `equalized` | `module_px > 0` | `kNotFound` / `kInvalidInput` |
| 解码 | `equalized` | `DecodeResult` | 文本非空 | `kNotFound` |
| 任务码 | 文本 | 合法任务码或诊断 | 符合赛规 | `kLowConfidence` |
| 三帧 | 3 个结果 | 接受/歧义/重试 | 相同合法码 | `kLowConfidence` |
| 质量 | 图像 + 诊断 | `QualityReport` + `Action` | 证据足够 | `kLowConfidence` |
| 多重曝光 | 相机参数 | 融合帧 | 无新增饱和 | `kTimeout` |
| CNN 修补 | ROI + 掩膜 | 修补 ROI | 不确定性低 | `kModelUnavailable` |

## 3. 三帧校验与回退

### 3.1 接受规则

1. 任一帧解出文本且任务码合法 → 候选。
2. 连续 3 帧中至少 2 帧相同合法码 → 接受。
3. 单帧合法时按质量置信度决定，默认接受并标记 `single_frame_accept=true`。
4. 两帧不同合法码标记 `ambiguity`，不静默选择。
5. 非空但非法的文本不产生任务码。

### 3.2 回退层级

1. **重试同一均衡路**：使用低置信度诊断重新进入步骤 4；仅用于估计异常或配置错误。
2. **微调当前方案**：在 mean2/close5 附近做受控参数重试，不改成另一条二值化路线。
3. **回到步骤 2/3**：几何或修补可疑时重新裁切/校正。
4. **多重曝光**：饱和或欠曝信息不可逆时优先。
5. **CNN 修补**：局部损坏且未饱和时使用。
6. **失败**：返回可解释原因。

### 3.3 关键约束

- 步骤 4 的生产输出是**单张均衡灰度图**，不再实现原图/二值图三路回退。
- 历史三路 union 仅作旧实验记录，不再作为验收要求。
- 修补/生成必须带掩膜与不确定性；多重曝光只做光照加权。

## 4. 判别器与代价函数

### 4.1 质量字段

| 字段 | 用途 |
|---|---|
| `saturated_ratio` | 判断过曝不可恢复 |
| `dark_ratio` | 判断欠曝/阴影 |
| `missing_area_ratio` | 判断是否需要修补或重拍 |
| `module_px` + `scale_confidence` | 判断尺度估计是否可信 |
| `illumination_cv` / `local_contrast` | 判断均衡是否有效 |
| `sharpness` | 判断模糊/对焦 |
| `cnn_latency_ms` / `cnn_uncertainty` | 修补分支代价 |

### 4.2 动作集合

| 动作 | 适用条件 |
|---|---|
| `kRetryEstimator` | 尺度置信度低或估计异常 |
| `kBackToGeometry` | 角点/透视可疑 |
| `kMultiExposure` | 饱和/欠曝比例高 |
| `kInpaint` | 局部损坏、未饱和 |
| `kSuperRes` | 模块过小 |
| `kFail` | 信息不可恢复或预算耗尽 |

没有 `kDecodeOtherRoute`：步骤 4 不再切换预处理路线。

### 4.3 代价函数

```text
C(a) = w_fail * P_fail(a) + w_lat * T(a)/T_ref + w_risk * R(a)
```

权重放配置并实验标定；选择可用动作中代价最小者。

## 5. 编排状态机

```mermaid
stateDiagram-v2
    state "初始化" as Init
    state "采集" as Capture
    state "ROI 检测" as Detect
    state "几何处理" as Geometry
    state "修补/透视" as Restore
    state "优化均衡" as Binarize
    state "解码" as Decode
    state "三帧校验" as Validate
    state "质量判别" as Judge
    state "多重曝光" as MultiExposure
    state "CNN 修补" as Inpaint
    state "接受" as Accept
    state "失败" as Fail

    [*] --> Init
    Init --> Capture
    Capture --> Detect
    Detect --> Geometry: ROI 命中
    Detect --> Fail: 未命中
    Geometry --> Restore
    Restore --> Binarize
    Binarize --> Decode
    Decode --> Validate
    Validate --> Accept: 合法且一致
    Validate --> Judge: 空/不一致/非法
    Judge --> Binarize: 重试估计/微调参数
    Judge --> MultiExposure: 过曝/欠曝
    Judge --> Inpaint: 局部损坏
    Judge --> Geometry: 几何不可信
    Judge --> Fail: 不可恢复/超预算
    MultiExposure --> Decode
    Inpaint --> Decode
```

## 6. 预算与超时

- 静止扫码最多 3 帧；多重曝光预算由现场标定。
- 每阶段独立预算，超时返回 `kTimeout`。
- 总时长与 p50/p95 目标在 Jetson + 真实相机实测后冻结。

## 7. 失败分类

`NO_FRAME`、`NO_ROI`、`GEOMETRY_FAILED`、`SCALE_NOT_FOUND`、`INFORMATION_LOST`、`NO_DECODED_TEXT`、`INVALID_TASK_CODE`、`AMBIGUOUS`、`BACKEND_UNAVAILABLE`、`TIMEOUT`。

## 8. 当前范围边界

- 只处理静止二维码；不做运动去模糊、视频跟踪、多码同帧。
- 超分、修补、多重曝光仍为可选分支接口。
- 已饱和像素不可由步骤 4 恢复；失败诊断应引导重拍或上游处理。
