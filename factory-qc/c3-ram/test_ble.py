import unittest
from unittest.mock import Mock, patch

import ble
import loader


class ScannerResultTest(unittest.TestCase):
    def test_zero_reports_is_failure(self):
        rc, detail = ble.scan_result(0, 127, 0, 8, 4, 2, 1)
        self.assertEqual(rc, 1)
        self.assertIn("未发现", detail)
        self.assertIn("HCI=8 LE-meta=4 legacy=2 malformed=1",detail)

    def test_count_and_rssi(self):
        self.assertEqual(ble.scan_result(4, -46, 0, 10, 8, 7, 0), (0, "C3 RAM BLE 10s addresses=4 best_dBm=-46"))
        self.assertIn("≥256", ble.scan_result(256, -31, 1, 400, 399, 399, 0)[1])
        self.assertIn("unavailable", ble.scan_result(2, 127, 0, 3, 2, 2, 0)[1])
        for bad in ((0, -46, 0), (2, 100, 0), (257, -20, 0), (12, -50, 1)):
            with self.assertRaises(ValueError):
                ble.scan_result(*bad, 20, 15, 12, 0)
        for bad in ((4,5,2,0),(4,3,4,0),(4,3,3,5)):
            with self.assertRaises(ValueError):
                ble.scan_result(0,127,0,*bad)

    def test_uart_accepts_only_current_completed_scan(self):
        nonce = "a" * 16
        transport = Mock()
        transport.exchange.side_effect = [
            f"EPCPONG1 {nonce} uart-ready 0 0000\n".encode(),
            b"EPCSCAN1 4444444444444444 DONE 90 -30 0\n",
            f"EPCSCAN1 {nonce} BUSY\nEPCSCAN1 {nonce} DONE".encode(),
            b" 2 -50 0 5 4 3 0\n",
        ]
        with patch.object(loader, "load"), patch.object(ble.time, "sleep"), patch.object(ble.secrets, "token_hex", return_value=nonce):
            rc, detail = ble.run(transport, b"")
        self.assertEqual((rc, detail), (0,"C3 RAM BLE 10s addresses=2 best_dBm=-50"))
        transport.exchange.assert_called_with(f"\nSCAN {nonce}\n".encode(), 0.6)

    def test_ping_and_controller_failure_are_reported_separately(self):
        transport=Mock()
        nonce="2"*16
        transport.exchange.side_effect=[
            f"EPCPONG1 {nonce} uart-ready 0 0000\n".encode(),
            f"EPCSCAN1 {nonce} ERROR controller-init-done 257 0000\n".encode(),
        ]
        with patch.object(ble.time,"sleep"), patch.object(ble.secrets,"token_hex",return_value=nonce):
            rc, detail=ble.probe(transport)
        self.assertEqual(rc,1)
        self.assertIn("PING 已确认",detail)
        self.assertIn("controller-init-done 257",detail)

    def test_uart_overrun_preserves_same_generation_and_resends_nonce(self):
        transport=Mock()
        transport.generation=("1","42")
        transport._generation.return_value=transport.generation
        nonce="3"*16
        loss=OSError("FIFO overrun")
        loss.error_bits=2
        loss.received=b"IiEV"
        transport.exchange.side_effect=[
            f"EPCPONG1 {nonce} uart-ready 0 0000\n".encode(),loss,
            f"EPCSCAN1 {nonce} DONE 0 127 0 1 0 0 0\n".encode(),
        ]
        trace=Mock()
        with patch.object(ble.time,"sleep"),patch.object(ble.secrets,"token_hex",return_value=nonce):
            rc, detail=ble.probe(transport,trace=trace)
        self.assertEqual(rc,1)
        self.assertIn("HCI=1",detail)
        trace.assert_any_call(b"[UART overrun]",b"IiEV")
        transport.reconnect_after_execute.assert_not_called()


    def test_rom_restart_after_pong_before_scan_enable(self):
        transport = Mock()
        nonce = "8" * 16
        transport.exchange.side_effect = [
            f"EPCPONG1 {nonce} uart-ready 0 0000\n".encode(),
            b"IiESP-ROM:esp32c3-api1-20210207\r\nBuild:Feb  7 2021\r\nrst:0x",
            b"13 (GLITCH_RTC_RST),boot:0x7\r\nwaiting for download\r\n",
        ]
        with patch.object(ble.time,"sleep"),patch.object(ble.secrets,"token_hex",return_value=nonce):
            rc, detail = ble.probe(transport)
        self.assertEqual(rc, 1)
        self.assertIn("扫描使能尚未确认", detail)
        self.assertIn("0x13 (GLITCH_RTC_RST)", detail)

    def test_probe_and_combo_forward_progress_callbacks(self):
        nonce = "5" * 16
        transport = Mock()
        transport.exchange.side_effect = [
            f"EPCPONG1 {nonce} uart-ready 0 0000\n".encode(),
            f"EPCSCAN1 {nonce} BUSY\n".encode(),
            f"EPCSCAN1 {nonce} DONE 1 -45 0 2 2 1 0\n".encode(),
        ]
        scan_events = []
        with patch.object(ble.time, "sleep"), patch.object(ble.secrets, "token_hex", return_value=nonce):
            rc, _ = ble.probe(transport, progress=lambda cur, tot: scan_events.append((cur, tot)))
        self.assertEqual(rc, 0)
        self.assertEqual(scan_events[0], (0.0, 10.0))
        self.assertEqual(scan_events[-1], (10.0, 10.0))

        load_events = []
        combo_scan = []
        combo_clock = []
        with patch.object(loader, "load", side_effect=lambda *a, progress=None: progress(10, 10)) as mock_load, \
                patch.object(ble, "probe", side_effect=lambda *a, progress=None: (progress(10.0, 10.0), (0, "ok"))[1]), \
                patch("timebase.run", side_effect=lambda *a, allow_reconnect=False, progress=None: (progress(4, 4), (0, "ok", {}))[1]):
            ble_res, clk_res = ble.run_combo(
                Mock(), b"img",
                load_progress=lambda cur, tot: load_events.append((cur, tot)),
                scan_progress=lambda cur, tot: combo_scan.append((cur, tot)),
                clock_progress=lambda cur, tot: combo_clock.append((cur, tot)),
            )
        mock_load.assert_called_once()
        self.assertEqual(ble_res[0], 0)
        self.assertEqual(clk_res[0], 0)
        self.assertEqual((load_events, combo_scan, combo_clock), ([(10, 10)], [(10.0, 10.0)], [(4, 4)]))


if __name__ == "__main__":
    unittest.main()
