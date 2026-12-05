#!/usr/bin/env python3
"""Unit checks for the save-boundary linter's matchers."""
import unittest
from pathlib import Path

if __package__:
    from . import check_save_boundary as boundary
else:
    import check_save_boundary as boundary


class MatcherTest(unittest.TestCase):
    def test_story_at_is_the_only_direct_index(self):
        self.assertEqual(boundary.story_index_violations("return line[static_cast<size_t>(index)];\n"), [])
        self.assertEqual(len(boundary.story_index_violations("int team = line[++lineSelector].value;\n")), 1)

    def test_member_call_needs_an_end_check(self):
        self.assertTrue(boundary.bare_member_call("assert(it != end());\n(this->*(it->second))(gui);"))
        self.assertFalse(boundary.bare_member_call("if (it == functions.end()) return false;\n(this->*(it->second))(gui);"))

    def test_ids_match_the_tree(self):
        root = Path(__file__).resolve().parents[1]
        ai = boundary.javascript_id((root / "src/common/AIImplementationId.h").read_text())
        limit = boundary.saved_ai_limit((root / "libs/gag/include/BinaryStream.h").read_text())
        self.assertEqual(ai, limit)
        self.assertEqual(boundary.problems(root), [])


if __name__ == "__main__":
    unittest.main()
