#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Catalog gap analysis: rare values, missing pairs and distant profiles."""
import importlib.util
import io
import json
from contextlib import redirect_stderr, redirect_stdout
from pathlib import Path
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('tag_gaps', ROOT / 'tools/map-generators/tag_gaps.py')
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

# The real vocabulary's profile categories, so the shipped coherence rules apply.
VOCABULARY = [
    {'category': 'terrain', 'minimum': 1, 'maximum': 1,
     'values': ['natural', 'urban', 'arena', 'stronghold', 'novelty']},
    {'category': 'style', 'minimum': 1, 'maximum': 8, 'values': ['wide-open', 'siege']},
    {'category': 'water', 'minimum': 1, 'maximum': 1,
     'values': ['scarce', 'moderate', 'abundant', 'dominant']},
    {'category': 'land', 'minimum': 1, 'maximum': 1,
     'values': ['connected', 'shared-islands', 'separate-islands']},
    {'category': 'access', 'minimum': 1, 'maximum': 4,
     'values': ['open', 'chokepoints', 'swimming', 'clearing']},
    {'category': 'homes', 'minimum': 1, 'maximum': 1, 'values': ['open', 'defined', 'walled']},
    {'category': 'center', 'minimum': 1, 'maximum': 1,
     'values': ['none', 'prize', 'open-ground', 'water', 'barrier', 'stronghold']},
    {'category': 'fruit', 'minimum': 1, 'maximum': 2,
     'values': ['none', 'home', 'scattered', 'contested', 'central']},
    {'category': 'vegetation', 'minimum': 1, 'maximum': 1,
     'values': ['barren', 'sparse', 'moderate', 'lush']},
    {'category': 'layout', 'minimum': 1, 'maximum': 1,
     'values': ['organic', 'radial', 'grid', 'banded', 'recursive', 'figurative']},
    {'category': 'feature', 'minimum': 0, 'maximum': 32, 'values': ['lakes', 'forest']},
]

MEADOW = ['terrain:natural', 'style:wide-open', 'water:moderate', 'land:connected', 'access:open',
          'homes:open', 'center:none', 'fruit:scattered', 'vegetation:moderate', 'layout:organic',
          'feature:lakes']
# Meadow with a second access value: half a category away from it.
MARSH = MEADOW[:4] + ['access:open', 'access:chokepoints'] + MEADOW[5:]
KEEP = ['terrain:stronghold', 'style:siege', 'water:scarce', 'land:connected', 'access:chokepoints',
        'homes:walled', 'center:prize', 'fruit:central', 'vegetation:sparse', 'layout:radial']


def document(**generators):
    rows = [{'id': name, 'editorOnly': False, 'tags': tags} for name, tags in generators.items()]
    rows.append({'id': 'blank', 'editorOnly': True, 'tags': ['special:editor-only']})
    return {'schema_version': 1, 'generators': rows, 'tagVocabulary': VOCABULARY}


class TagGapsTest(unittest.TestCase):
    def setUp(self):
        self.catalog = tool.Catalog(document(meadow=MEADOW, marsh=MARSH, keep=KEEP))

    def test_catalog_reads_playable_generators_and_rejects_unknown_tags(self):
        self.assertEqual(self.catalog.ids, ['keep', 'marsh', 'meadow'])
        self.assertEqual(self.catalog.generators['marsh']['access'], {'open', 'chokepoints'})
        self.assertNotIn('feature', self.catalog.required)
        self.assertEqual(self.catalog.carriers('access', 'chokepoints'), 2)
        with self.assertRaisesRegex(ValueError, 'water:soggy'):
            tool.Catalog(document(bog=MEADOW + ['water:soggy']))
        with self.assertRaisesRegex(ValueError, 'tagVocabulary'):
            tool.Catalog({'generators': []})
        with self.assertRaisesRegex(ValueError, 'no playable'):
            tool.Catalog(document())

    def test_shipped_rules_name_only_real_vocabulary(self):
        tool.check_rules(self.catalog)
        with self.assertRaisesRegex(ValueError, 'water:soggy'):
            tool.check_rules(self.catalog, rules=(('land:connected', 'water', ('soggy',)),))
        with self.assertRaisesRegex(ValueError, 'terrain:lunar'):
            tool.check_rules(self.catalog, excluded=('terrain:lunar',))

    def test_rare_values_include_those_nobody_carries(self):
        rare = {row['tag']: row['generators'] for row in tool.rare_values(self.catalog, 1)}
        self.assertEqual(rare['center:barrier'], 0)
        self.assertEqual(rare['homes:walled'], 1)
        self.assertNotIn('homes:open', rare)      # carried by two
        self.assertNotIn('feature:forest', rare)  # optional categories are not gaps

    def test_missing_pairs_rank_by_expectation_and_skip_what_rules_forbid(self):
        pairs = tool.missing_pairs(self.catalog, 0.5)
        tags = [tuple(row['tags']) for row in pairs]
        # Two of three are natural and two carry chokepoints, yet siege never meets open homes.
        self.assertIn(('style:siege', 'homes:open'), tags)
        self.assertEqual(pairs, sorted(pairs, key=lambda row: (-row['expected'], row['tags'])))
        siege_open = next(row for row in pairs if row['tags'] == ['style:siege', 'homes:open'])
        self.assertEqual(siege_open['expected'], round(1 * 2 / 3, 2))
        # Seen together, so not missing.
        self.assertNotIn(('terrain:natural', 'homes:open'), tags)
        # Never seen, but a radial layout always has a centre: definitional, not a gap.
        self.assertNotIn(('center:none', 'layout:radial'), tags)
        self.assertFalse(tool.pair_allowed('center:none', 'layout:radial'))
        self.assertFalse(tool.pair_allowed('water:scarce', 'access:swimming'))
        self.assertTrue(tool.pair_allowed('water:dominant', 'access:swimming'))

    def test_distances_count_a_shared_value_among_several_as_a_partial_match(self):
        self.assertEqual(tool.jaccard_distance({'open'}, {'open'}), 0)
        self.assertEqual(tool.jaccard_distance({'open'}, {'open', 'chokepoints'}), 0.5)
        self.assertEqual(tool.jaccard_distance({'open'}, {'swimming'}), 1)
        self.assertEqual(tool.jaccard_distance(set(), set()), 0)
        categories = tool.PROFILE_CATEGORIES
        self.assertEqual(tool.generator_distance(self.catalog, 'meadow', 'marsh', categories), 0.5)
        self.assertEqual(tool.generator_distance(self.catalog, 'meadow', 'keep', categories), 8)
        nearest = tool.nearest_neighbours(self.catalog, categories)
        self.assertEqual([row['generator'] for row in nearest], ['marsh', 'meadow', 'keep'])
        self.assertEqual(nearest[0], {'generator': 'marsh', 'nearest': 'meadow', 'distance': 0.5})

    def test_candidates_are_coherent_and_exclude_novelty(self):
        categories = tool.PROFILE_CATEGORIES
        seen = 0
        for values, distances in tool.candidate_profiles(self.catalog, categories):
            profile = dict(zip(categories, values))
            seen += 1
            self.assertEqual(len(distances), 3)
            self.assertTrue(tool.profile_allowed(profile))
            self.assertNotEqual(profile['terrain'], 'novelty')
            self.assertNotEqual(profile['layout'], 'figurative')
            if profile['land'] != 'connected':
                self.assertEqual(profile['access'], 'swimming')
                self.assertIn(profile['water'], ('abundant', 'dominant'))
            if values == tuple(t.split(':')[1] for t in MEADOW if t.split(':')[0] in categories):
                # The meadow's own profile: 0 from meadow, 0.5 from marsh, 8 from keep.
                self.assertEqual(distances, [8, 0.5, 0])
        self.assertGreater(seen, 1000)

    def test_distant_profiles_avoid_the_catalog_and_each_other(self):
        result = tool.distant_profiles(self.catalog, 4)
        picks = result['picks']
        self.assertEqual(len(picks), 4)
        self.assertEqual(result['categories'], list(tool.PROFILE_CATEGORIES))
        # Nothing coherent can differ from all three in every category, but the first pick
        # is at least as far as any later one and far beyond the catalog's own spacing.
        clearances = [pick['distance_to_earlier_picks'] for pick in picks]
        self.assertEqual(clearances, sorted(clearances, reverse=True))
        self.assertGreaterEqual(picks[0]['distance_to_nearest_generator'], 8)
        self.assertEqual(len({tuple(pick['profile']) for pick in picks}), 4)
        for pick in picks:
            self.assertEqual(len(pick['profile']), len(tool.PROFILE_CATEGORIES))
            self.assertIn(pick['nearest_generator'], self.catalog.ids)
            self.assertLessEqual(pick['distance_to_earlier_picks'], pick['distance_to_nearest_generator'])
        # Picks spread out: the second differs from the first in several categories.
        differing = sum(a != b for a, b in zip(picks[0]['profile'], picks[1]['profile']))
        self.assertGreaterEqual(differing, picks[1]['distance_to_earlier_picks'])
        self.assertGreaterEqual(differing, 4)

    def test_command_line_reports_text_and_json_and_explains_bad_input(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'generators.json'
            path.write_text(json.dumps(document(meadow=MEADOW, marsh=MARSH, keep=KEEP)))
            out = io.StringIO()
            with redirect_stdout(out):
                self.assertEqual(tool.main(['--catalog', str(path), '--picks', '2']), 0)
            text = out.getvalue()
            self.assertIn('3 playable generators', text)
            self.assertIn('  0  center:barrier', text)
            self.assertIn('marsh ~ meadow', text)
            self.assertIn('  2. ', text)
            out = io.StringIO()
            with redirect_stdout(out):
                self.assertEqual(tool.main(['--catalog', str(path), '--format', 'json', '--picks', '1']), 0)
            report = json.loads(out.getvalue())
            self.assertEqual(report['generators'], 3)
            self.assertEqual(len(report['distant_profiles']['picks']), 1)
            path.write_text('{"generators": []}')
            err = io.StringIO()
            with redirect_stderr(err):
                self.assertEqual(tool.main(['--catalog', str(path)]), 1)
            self.assertIn('tagVocabulary', err.getvalue())


if __name__ == '__main__':
    unittest.main()
