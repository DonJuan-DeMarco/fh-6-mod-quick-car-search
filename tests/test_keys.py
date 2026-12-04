import queue
import unittest
from unittest import mock

from quicksearch import keys, win32
from quicksearch.keys import KeyRouter, key_to_event

CAPS, A, W, ENTER, UP = 0x14, 0x41, 0x57, 0x0D, 0x26


class RouterTests(unittest.TestCase):
    def setUp(self):
        self.focused = True
        self.held = set()
        self.ev = queue.Queue()
        self.r = KeyRouter(CAPS, self.ev, lambda: self.focused)
        p = mock.patch.object(win32, "key_is_down", lambda vk: vk in self.held)
        p.start()
        self.addCleanup(p.stop)

    def drain(self):
        out = []
        while not self.ev.empty():
            out.append(self.ev.get())
        return out

    def press(self, vk):
        return self.r.decide(vk, True), self.r.decide(vk, False)

    def test_letters_go_to_game_until_toggled(self):
        self.assertEqual(self.press(W), (False, False))
        self.assertEqual(self.drain(), [])

    def test_toggle_swallows_caps_and_captures_letters(self):
        self.assertEqual(self.press(CAPS), (True, True))
        self.assertTrue(self.r.search_mode)
        self.assertEqual(self.press(A), (True, True))
        self.assertEqual(self.press(UP), (True, True))
        self.assertEqual(self.drain(), [("mode", "1:key"), ("char", "a"), ("move", "-1")])
        self.press(CAPS)
        self.assertFalse(self.r.search_mode)
        self.assertEqual(self.press(W), (False, False))

    def test_toggle_ignored_outside_game(self):
        self.focused = False
        self.assertEqual(self.press(CAPS), (False, False))
        self.assertFalse(self.r.search_mode)

    def test_alt_tab_gives_keys_back(self):
        self.press(CAPS)
        self.focused = False
        self.assertEqual(self.press(A), (False, False))
        self.assertFalse(self.r.search_mode)

    def test_ctrl_combos_pass_through(self):
        self.press(CAPS)
        self.held = {win32.VK_CONTROL}
        self.assertEqual(self.press(A), (False, False))

    def test_unrelated_keys_pass_through_in_search(self):
        self.press(CAPS)
        self.assertEqual(self.press(0x70), (False, False))   # F1

    def test_quit_combo(self):
        self.held = {win32.VK_CONTROL, win32.VK_SHIFT}
        self.assertEqual(self.press(0x51), (True, True))
        self.assertIn(("quit", ""), self.drain())

    def test_key_map(self):
        self.assertEqual(key_to_event(0x31), ("char", "1"))
        self.assertEqual(key_to_event(0x63), ("char", "3"))
        self.assertEqual(key_to_event(ENTER), ("enter", ""))
        self.assertIsNone(key_to_event(0x70))
        self.assertEqual(keys.TOGGLE_KEYS["capslock"], CAPS)


if __name__ == "__main__":
    unittest.main()
