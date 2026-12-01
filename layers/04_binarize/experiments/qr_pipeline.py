"""Current two-route QR experiment: equalization first, Paper 2 as backup."""
from pathlib import Path

import cv2
import numpy as np

DEFAULT_EQUALIZE = {"mean_factor": 2.0, "close_factor": 5.0,
                    "scale_constant": 200.0}


def odd(value, minimum=3):
    value = max(minimum, int(round(value)))
    return value + (value % 2 == 0)


def _finder_centers(binary, tol=0.15):
    """Median-free list of central runs matching dark/light 1:1:3:1:1."""
    out = []
    for axis in (0, 1):
        arr = binary if axis == 0 else binary.T
        h, w = arr.shape
        flat = arr.reshape(-1)
        changes = np.flatnonzero(flat[1:] != flat[:-1]) + 1
        bounds = np.unique(np.concatenate(
            (changes, np.arange(1, h, dtype=np.int64) * w)))
        starts = np.concatenate((np.array([0], dtype=np.int64), bounds))
        ends = np.concatenate((bounds, np.array([flat.size], dtype=np.int64)))
        lengths = (ends - starts).astype(np.int64)
        colors = flat[starts]
        rows = starts // w
        n = lengths.size - 4
        if n <= 0:
            continue
        runs = [lengths[i:n + i].astype(np.float64) for i in range(5)]
        mid = runs[2]
        with np.errstate(divide="ignore", invalid="ignore"):
            error = np.maximum.reduce([
                np.abs(runs[i] / mid - 1.0 / 3.0) for i in (0, 1, 3, 4)
            ]) * 3.0
        same_line = rows[:n] == rows[4:n + 4]
        ok = same_line & np.isfinite(error) & (error < tol) & (mid >= 1)
        for i in range(5):
            if i % 2 == 0:
                ok &= colors[i:n + i] == 0
            else:
                ok &= colors[i:n + i] == 255
        out.extend(mid[np.flatnonzero(ok)].astype(float).tolist())
    return out


def estimate_size(gray):
    """Estimate central 3-module Size from the actual input image."""
    gray = np.asarray(gray, dtype=np.uint8)
    median = cv2.medianBlur(gray, 3)
    h, w = gray.shape
    kernel = max(3, int(round(max(h, w) / 7.0)))
    tophat = cv2.morphologyEx(
        median, cv2.MORPH_TOPHAT,
        cv2.getStructuringElement(cv2.MORPH_RECT, (kernel, kernel)))
    for source, image in (("tophat", tophat),
                          ("hist", cv2.equalizeHist(median))):
        _, binary = cv2.threshold(image, 0, 255,
                                  cv2.THRESH_BINARY + cv2.THRESH_OTSU)
        centers = _finder_centers(binary)
        if centers:
            return float(np.median(centers)), source
    return float(min(h, w) / 10.0), "default"


def equalize(gray, mean_factor=2.0, close_factor=5.0, scale_constant=200.0):
    """Estimate illumination and return a grayscale image, never a binary."""
    gray = np.asarray(gray, dtype=np.uint8)
    size3, _ = estimate_size(gray)
    module = max(size3 / 3.0, 1.0)
    mean_window = odd(mean_factor * module)
    smoothed = cv2.blur(gray, (mean_window, mean_window))
    close_window = odd(max(module + 2.0, close_factor * module), 5)
    illumination = cv2.morphologyEx(
        smoothed, cv2.MORPH_CLOSE,
        cv2.getStructuringElement(cv2.MORPH_RECT,
                                  (close_window, close_window)))
    out = cv2.divide(gray.astype(np.float32),
                     np.maximum(illumination.astype(np.float32), 1.0),
                     scale=float(scale_constant))
    return np.clip(out, 0, 255).astype(np.uint8)


def _integral_stats(image, window):
    window = int(window)
    if window < 1:
        raise ValueError("window must be positive")
    radius = window // 2
    src = np.asarray(image, dtype=np.float64)
    padded = cv2.copyMakeBorder(src, radius, radius, radius, radius,
                                cv2.BORDER_REPLICATE)
    total = cv2.integral(padded)
    total_sq = cv2.integral(padded * padded)
    h, w = src.shape

    def sums(integral):
        return (integral[window:window + h, window:window + w]
                - integral[:h, window:window + w]
                - integral[window:window + h, :w] + integral[:h, :w])

    mean = sums(total) / float(window * window)
    variance = sums(total_sq) / float(window * window) - mean * mean
    return mean.astype(np.float32), np.sqrt(np.maximum(variance, 0)).astype(np.float32)


def paper2_backup(gray):
    """Paper 2 engineering backup: Sauvola at 2×Size, without clamping."""
    gray = np.asarray(gray, dtype=np.uint8)
    size, source = estimate_size(gray)
    median = cv2.medianBlur(gray, 3)
    kernel_size = max(3, int(round(max(gray.shape) / 7.0)))
    kernel = cv2.getStructuringElement(cv2.MORPH_RECT,
                                       (kernel_size, kernel_size))
    tophat = cv2.morphologyEx(median, cv2.MORPH_TOPHAT, kernel)
    source_image = (cv2.equalizeHist(median) if source == "hist" else tophat)
    window = max(1, int(round(2.0 * size)))
    mean, std = _integral_stats(source_image, window)
    threshold = mean * (1.0 + 0.2 * (std / 128.0 - 1.0))
    binary = np.where(source_image.astype(np.float32) > threshold,
                      255, 0).astype(np.uint8)
    binary = cv2.morphologyEx(binary, cv2.MORPH_OPEN,
                              cv2.getStructuringElement(cv2.MORPH_RECT, (3, 3)))
    return binary, 2.0 * size


def make_wechat(models_dir=None):
    """Use OpenCV 5 built-in ONNX; OpenCV 4 requires four Caffe files."""
    if not hasattr(cv2, "wechat_qrcode_WeChatQRCode"):
        raise RuntimeError("opencv-contrib-python with wechat_qrcode is required")
    if int(cv2.__version__.split(".", 1)[0]) >= 5:
        if models_dir:
            raise ValueError("OpenCV 5 uses built-in ONNX, not legacy Caffe files")
        return cv2.wechat_qrcode_WeChatQRCode(), "opencv5_builtin_onnx"
    if not models_dir:
        raise ValueError("OpenCV 4 requires --models")
    root = Path(models_dir)
    files = ["detect.prototxt", "detect.caffemodel", "sr.prototxt", "sr.caffemodel"]
    missing = [name for name in files if not (root / name).is_file()]
    if missing:
        raise FileNotFoundError(f"missing WeChat files: {', '.join(missing)}")
    return cv2.wechat_qrcode_WeChatQRCode(*(str(root / name) for name in files)), \
        "explicit_caffe"


def _decode(wx, image, expected):
    expected = (expected or "").strip()
    for inverted in (False, True):
        candidate = 255 - image if inverted else image
        try:
            texts, _ = wx.detectAndDecode(candidate)
            text = texts[0].strip() if texts else ""
        except Exception:
            text = ""
        if text == expected and expected:
            return {"ok": 1, "text": text, "inverted": int(inverted)}
    return {"ok": 0, "text": "", "inverted": 0}


def decode_with_fallback(gray, expected, wx, default_fn=equalize,
                         backup_fn=paper2_backup):
    """Decode optimized equalization first; compute Paper 2 only on failure."""
    default_image = default_fn(gray)
    default = _decode(wx, default_image, expected)
    if default["ok"]:
        return {"default_ok": 1, "backup_ok": 0, "ok": 1,
                "text": default["text"], "default_image": default_image,
                "backup_image": None, "used_backup": 0}
    backup_image, _ = backup_fn(gray)
    backup = _decode(wx, backup_image, expected)
    return {"default_ok": 0, "backup_ok": backup["ok"], "ok": backup["ok"],
            "text": backup["text"], "default_image": default_image,
            "backup_image": backup_image, "used_backup": 1}
