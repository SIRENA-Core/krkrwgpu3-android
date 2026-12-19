import contextlib
import io
import unittest
from unittest.mock import patch

import soak


class CoverageTest(unittest.TestCase):
    def test_status(self):
        phases = [(name, "ok") for name, _ in soak.PHASES_ORDER]
        with patch.object(soak, "PHASE_RESULTS", phases), \
                patch.object(soak, "FRAME_RESULTS", [1, 2, 3]), \
                patch.dict(soak.STATS, rotate=10, rotate_attempts=10, audio=10, audio_attempts=10,
                           home_resume=10, frame_attempts=3), \
                contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(soak.summary_line(True), 0)
            soak.STATS["rotate"] = 0
            self.assertEqual(soak.summary_line(True), 2)
            soak.STATS["rotate"] = 10
            soak.FRAME_RESULTS.pop()
            self.assertEqual(soak.summary_line(True), 2)
            soak.FRAME_RESULTS.append(3)
            phases[2] = ("l2d", "skipped")
            self.assertEqual(soak.summary_line(True), 2)
            self.assertEqual(soak.summary_line(False, "ANR"), 1)


class VolumeTest(unittest.TestCase):
    def setUp(self):
        self.enterContext(patch.object(soak, "PENDING_VOLUME", None))
        self.enterContext(patch.object(soak.time, "sleep"))
        self.enterContext(patch.object(soak, "wait_foreground"))
        self.write = self.enterContext(patch.object(soak, "shell"))
        self.query = self.enterContext(patch.object(soak, "shell_optional"))

    def level(self, value):
        return f"[V] volume is {value} in range [0..15]"

    def test_limits(self):
        for before, after in ((0, 1), (15, 14), (5, 4)):
            self.query.side_effect = list(map(self.level, (before, after, before)))
            self.assertEqual(soak.volume_probe(), (before, after))
            self.assertEqual(self.write.call_args.args[-1], str(before))
            self.assertIsNone(soak.PENDING_VOLUME)

    def test_unreadable(self):
        self.query.return_value = None
        self.assertIsNone(soak.volume_probe())
        self.write.assert_not_called()

    def test_unchanged(self):
        self.query.return_value = self.level(5)
        self.assertIsNone(soak.volume_probe())

    def test_interrupted(self):
        self.query.return_value = self.level(5)
        self.write.side_effect = [KeyboardInterrupt, ""]
        with self.assertRaises(KeyboardInterrupt):
            soak.volume_probe()
        self.assertEqual(self.write.call_args.args[-1], "5")
        self.assertIsNone(soak.PENDING_VOLUME)

    def test_ignored_set(self):
        self.query.side_effect = list(map(self.level, (5, 4, 4, 5)))
        self.assertEqual(soak.volume_probe(), (5, 4))
        self.assertEqual(self.write.call_args.args[-1], "KEYCODE_VOLUME_UP")

    def test_failed_restore_can_retry(self):
        self.query.side_effect = list(map(self.level, (5, 4, 4, 4, 5)))
        with self.assertRaises(soak.SoakFailure):
            soak.volume_probe()
        soak.restore_volume()
        self.assertIsNone(soak.PENDING_VOLUME)


class FrameLayerTest(unittest.TestCase):
    def test_select_active_child(self):
        layers = ("RequestedLayerState{TVP wgpu#1 parentId=0}\n"
                  "RequestedLayerState{[BBQ] TVP wgpu#1#2 parentId=1}\n"
                  "RequestedLayerState{TVP wgpu#3 parentId=0}")
        with patch.object(soak, "shell_optional", return_value=layers), \
                patch.object(soak, "latency_sample", side_effect=[None, {5, 10}, {3}]):
            self.assertEqual(soak.find_frame_layer(), "[BBQ] TVP wgpu#1#2")
