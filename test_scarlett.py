"""Exercise the optional direct-route launcher without touching the hardware."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import runpy
import unittest
from unittest.mock import Mock, patch


class DirectRouteTest(unittest.TestCase):
    def setUp(self):
        script = runpy.run_path(str(Path(__file__).with_name("check-scarlett.py")))
        self.watch = script["watch_direct"]
        self.route = script["DirectRoute"]()
        self.cards = Mock(return_value=[])
        self.device = Mock(return_value=("3", "001/003"))
        self.read = Mock(return_value=("Mix C", {"Analogue 1": "0"}))
        self.change = Mock()
        fake = patch.dict(self.route.sync.__globals__, scarlett_cards=self.cards,
                          attachment=self.device, read_route=self.read, scarlett_serial=lambda card: "test1",
                          change_route=self.change, report=Mock())
        fake.start()
        self.addCleanup(fake.stop)

    def test_desktop_exit_restores_route(self):
        self.cards.return_value = ["3"]
        self.read.side_effect = [("Mix C", {"Analogue 1": "0"}), ("Analogue 1", {})]
        with patch("select.select", return_value=([True], [], [])), patch("sys.stdin") as stream:
            stream.buffer.read.return_value = b""
            self.watch()
        self.assertEqual(self.change.call_count, 2)
        self.change.assert_called_with("3", 3, "Mix C")

    def test_desktop_reports_error_then_recovery(self):
        self.cards.return_value = ["3"]
        self.read.side_effect = [RuntimeError("Cannot read USB 3 routing."),
                                 ("Mix C", {"Analogue 1": "0"}), ("Analogue 1", {})]
        output = StringIO()
        with patch("select.select", side_effect=[([], [], []), ([True], [], [])]), \
                patch("sys.stdin") as stream, redirect_stdout(output):
            stream.buffer.read.return_value = b""
            self.watch()
        self.assertEqual(output.getvalue().splitlines(),
                         ["ROUTE Cannot read USB 3 routing.", "ROUTE ready"])
        self.change.assert_called_with("3", 3, "Mix C")

    def test_wait_reconnect_restore(self):
        self.route.sync()
        self.cards.return_value = ["3", "4"]
        self.route.sync()
        self.change.assert_not_called()
        self.cards.return_value = ["3"]
        self.route.sync()
        self.route.sync()
        self.change.assert_called_once_with("3", 3, "Analogue 1")
        self.cards.return_value = []
        self.route.sync()
        self.device.return_value = ("3", "001/006")
        self.read.return_value = ("Analogue 1", {"Analogue 1": "0"})  # Mixer retained our change
        self.cards.return_value = ["3"]
        self.route.sync()
        self.assertEqual(self.change.call_count, 2)
        self.read.return_value = ("Analogue 1", {})
        self.route.restore()
        self.change.assert_called_with("3", 3, "Mix C")

    def test_retry_and_preserve_user_changes(self):
        self.cards.return_value = ["3"]
        self.change.side_effect = [RuntimeError("not yet ready"), None]
        self.route.sync()
        self.route.sync()
        self.assertEqual(self.change.call_count, 2)
        self.read.return_value = ("Mix B", {})
        self.route.restore()
        self.assertEqual(self.change.call_count, 2)

    def test_reused_card_number(self):
        self.cards.return_value = ["3"]
        self.route.sync()
        self.device.return_value = ("3", "002/001")
        self.route.restore()
        self.change.assert_called_once_with("3", 3, "Analogue 1")


if __name__ == "__main__":
    unittest.main()
