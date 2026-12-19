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
                patch.dict(soak.STATS, rotate=10, rotate_attempts=10, audio=10,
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
