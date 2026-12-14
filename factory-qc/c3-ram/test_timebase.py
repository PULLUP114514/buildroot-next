import math
import unittest
from unittest.mock import Mock, patch

import ble
import loader
import timebase


class ClockTests(unittest.TestCase):
    def test_known_signed_rate_and_brackets(self):
        # Over 2 s a 360 us lead/lag equals exactly ±180 ppm.
        d1 = [(100, 100), (48_000_100, 48_000_100)]
        for diff in (360, -360, 0):
            sample = timebase.calculate([300, 2_000_300 + diff], [0, 0], d1)
            expected = diff / 2
            self.assertAlmostEqual(sample["relative_ppm"], expected, places=4)
            lo, hi = sample["conservative_ppm"]
            self.assertLess(lo, expected)
            self.assertGreater(hi, expected)
            self.assertLess(hi - lo, 19)

    def test_wrap_and_asymmetric_brackets(self):
        sample = timebase.calculate([0xfffffff0, 1_750_000 - 16], [1, 2],
                                    [(12, 40), (42_000_012, 42_000_048)])
        self.assertEqual(sample["c3_delta_us"], 1_750_000)
        self.assertGreater(sample["relative_ppm"], 0)
        self.assertLess(sample["conservative_ppm"][0], 0)

    def test_invalid_duration_or_wide_or_inverted_brackets(self):
        good_d1 = [(0, 40), (42_000_000, 42_000_040)]
        cases = [
            ([1, 100], [1, 1], good_d1),
            ([1, 1_750_000], [1, 100], good_d1),
            ([1, 1_750_000], [0, 0], [(2, 1), (42_000_001,42_000_002)]),
            ([1, 1_750_000], [1, 1], [(0, 24000), good_d1[1]]),
            ([0, 1 << 32], [1, 1], good_d1),
        ]
        for before, width, d1 in cases:
            with self.subTest(before=before, width=width, d1=d1), self.assertRaises(ValueError):
                timebase.calculate(before, width, d1)

    def transport(self, deltas):
        t = Mock()
        t.exchange.side_effect = lambda req, _: b"EPCPONG1 " + req.split()[1] + b" uart-ready 0 0000\n"
        intervals = iter(deltas)
        def respond(request, timeout):
            self.assertEqual(timeout, 2.45)
            token = request.split()[1]
            delta = next(intervals)
            if delta is None:
                token = b"stale"
                delta = 1_750_000
            return (b"\xa6\xa6EPCLOCK1 " + token + f" 10 0 {10+delta} 0\r\n".encode(),
                    [(0, 40), (42_000_000, 42_000_040)])
        t.timed_exchange.side_effect = respond
        return t

    def test_full_measurement_records_median_and_distinct_raw_evidence(self):
        t = self.transport([1_750_021, 1_750_023, 1_750_024, 1_750_100])
        rc, detail, data = timebase.run(t)
        self.assertEqual(rc, 0)
        self.assertIn("relative_ppm=+13.", detail)
        self.assertEqual(t.timed_exchange.call_count, 4)
        self.assertEqual(len({sample['nonce'] for sample in data["samples"]}), 4)
        self.assertTrue(math.isclose(data["relative_ppm"], 23.5/1.75, abs_tol=.0001))
        self.assertEqual(data["samples"][1]["c3_before_us"], [10, 1_750_033])
        self.assertEqual(data["samples"][1]["d1_brackets_ticks"][1], [42_000_000, 42_000_040])

    def test_partial_receipts_do_not_produce_an_aggregate(self):
        rc, detail, data = timebase.run(self.transport([1_750_000, None]))
        self.assertEqual(rc, 1)
        self.assertIn("1/4", detail)
        self.assertNotIn("relative_ppm", data)
        self.assertEqual(len(data["samples"]), 2)
        self.assertIn("uart_tail_hex", data["samples"][1])

    def test_one_load_independent_verdicts_even_on_radio_timeout(self):
        for scan in (True, False):
            with self.subTest(scan=scan), patch.object(loader, "load") as load, \
                    patch.object(ble, "probe", side_effect=TimeoutError("timeout")) as probe:
                t = self.transport([1_750_315]*4)
                radio, (rc, detail, _) = ble.run_combo(t, b"image", scan=scan)
                load.assert_called_once_with(t, b"image")
                self.assertEqual(probe.call_count, int(scan))
                self.assertEqual(radio[0], 1 if scan else 2)
                self.assertEqual(rc, 0)
                self.assertIn("relative_ppm=+180.000", detail)

    def test_progress_reports_each_sample_round(self):
        events = []
        t = self.transport([1_750_020] * 4)
        rc, _, _ = timebase.run(t, progress=lambda cur, tot: events.append((cur, tot)))
        self.assertEqual(rc, 0)
        self.assertEqual(events, [(0, 4), (1, 4), (2, 4), (3, 4), (4, 4)])


if __name__ == "__main__":
    unittest.main()
