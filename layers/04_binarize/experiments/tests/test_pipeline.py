import unittest
from pathlib import Path

import cv2
import numpy as np

from qr_pipeline import (DEFAULT_EQUALIZE, decode_with_fallback, equalize,
                         estimate_size, paper2_backup)


class _FakeWeChat:
    def __init__(self, expected):
        self.expected = expected

    def detectAndDecode(self, image):
        text = self.expected if np.mean(image) > 200 else ""
        return ((text,) if text else ()), None


class TestCurrentPipeline(unittest.TestCase):
    def test_optimized_equalization_is_frozen_and_expands_flat_gray(self):
        self.assertEqual(DEFAULT_EQUALIZE, {"mean_factor": 2.0,
                                            "close_factor": 5.0,
                                            "scale_constant": 200.0})
        out = equalize(np.full((60, 60), 100, np.uint8))
        self.assertEqual(out.dtype, np.uint8)
        self.assertTrue(np.all(out == 200))

    def test_blank_image_uses_documented_size_fallback(self):
        size, source = estimate_size(np.full((120, 120), 127, np.uint8))
        self.assertEqual(source, "default")
        self.assertAlmostEqual(size, 12.0)

    def test_paper2_backup_returns_binary_on_retained_real_roi(self):
        root = Path(__file__).resolve().parent.parent
        gray = cv2.imread(str(root / "data" / "szentandrasi_light" / "roi600" /
                              "20110817_013.png"), cv2.IMREAD_GRAYSCALE)
        self.assertIsNotNone(gray)
        binary, size = paper2_backup(gray)
        self.assertEqual(binary.shape, gray.shape)
        self.assertEqual(binary.dtype, np.uint8)
        self.assertTrue(set(np.unique(binary)).issubset({0, 255}))
        self.assertGreater(size, 0)

    def test_small_dataset_keeps_source_scopes_separate(self):
        from run import build_items
        items = build_items(max_bases=2, tune_bases=1)
        self.assertEqual(len(items), 43)
        scopes = {(it["dataset"], it["scope"]) for it in items}
        self.assertIn(("real", "tune_source"), scopes)
        self.assertIn(("real", "heldout"), scopes)
        self.assertIn(("paper1", "reference"), scopes)
        self.assertEqual(sum(it["dataset"] == "synthetic" and
                             it["scope"] == "heldout" for it in items), 18)

    def test_successful_default_does_not_compute_backup(self):
        def forbidden_backup(_):
            raise AssertionError("backup must not run")
        result = decode_with_fallback(
            np.zeros((30, 30), np.uint8), "payload", _FakeWeChat("payload"),
            default_fn=lambda _: np.full((30, 30), 255, np.uint8),
            backup_fn=forbidden_backup)
        self.assertEqual(result["default_ok"], 1)
        self.assertEqual(result["ok"], 1)
        self.assertIsNone(result["backup_image"])

    def test_failed_default_uses_paper2_backup(self):
        result = decode_with_fallback(
            np.zeros((30, 30), np.uint8), "payload", _FakeWeChat("payload"),
            default_fn=lambda _: np.full((30, 30), 100, np.uint8),
            backup_fn=lambda _: (np.full((30, 30), 255, np.uint8), 10.0))
        self.assertEqual(result["default_ok"], 0)
        self.assertEqual(result["backup_ok"], 1)
        self.assertEqual(result["ok"], 1)
        self.assertEqual(result["text"], "payload")


if __name__ == "__main__":
    unittest.main()
