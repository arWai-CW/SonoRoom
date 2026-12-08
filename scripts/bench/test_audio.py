import unittest

import numpy as np

from audio import RATE, measure, stimulus


class AudioTest(unittest.TestCase):
    def test_known_delay_gain_and_dropout(self):
        source = stimulus()
        delay = round(0.0275 * RATE)
        captured = np.pad(source[:-delay] * 0.5, (delay, 0))
        captured[5 * RATE:5 * RATE + RATE // 10] = 0
        result = measure(source, captured)
        self.assertTrue(result["received"])
        self.assertEqual(result["markers"], result["expected_markers"])
        self.assertEqual(result["median_ms"], 27.5)
        self.assertAlmostEqual(result["quiet_10ms_pct"], 0.476, places=3)
        self.assertTrue(all(abs(value + 6.02) < 0.01 for value in result["tone_db"].values()))

    def test_no_audio_is_not_a_low_latency_result(self):
        source = stimulus()
        result = measure(source, np.zeros_like(source))
        self.assertFalse(result["received"])
        self.assertEqual(result["markers"], 0)
        self.assertIsNone(result["median_ms"])
        self.assertIsNone(result["quiet_10ms_pct"])


if __name__ == "__main__":
    unittest.main()
