#!/usr/bin/env python3
"""Regression tests for translation corruption that can break the game loader."""
import importlib.util
import json
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location('check_translations', Path(__file__).resolve().parents[1] / 'content/data/check_translations.py')
checker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(checker)


class TranslationAuditTest(unittest.TestCase):
    def test_tooltips_have_distinct_summaries_and_details(self):
        data = Path(__file__).resolve().parents[1] / 'content/data'
        english, errors = checker.read_table(data / 'texts.en.txt')
        self.assertFalse(errors)
        topics = {key.rsplit(' ', 1)[0] for key in english
                  if key.startswith('[help ') and key.endswith((' summary]', ' details]'))}
        manifest = json.loads((data / 'buildings/manifest.json').read_text())
        for name in manifest['files']:
            building = json.loads((data / 'buildings' / name).read_text())
            for variant in building['variants']:
                topics.add('[help building ' + variant['key'].split('.')[0])
        topics.update('[help unit ' + unit for unit in ('worker', 'explorer', 'warrior'))
        topics.update(key[:-len(' about]')] for key in english
                      if key.startswith('[stat ') and key.endswith(' about]'))
        for topic in sorted(topics):
            with self.subTest(topic=topic):
                summary = english[topic + ' summary]']
                details = english.get(topic + ' details]', english.get(topic + ' about]'))
                self.assertTrue(summary and details)
                self.assertNotEqual(summary, details)

    def test_current_tutorial_text_is_translated_in_every_catalog(self):
        root = Path(__file__).resolve().parents[1]
        lesson_keys = set().union(*checker.lesson_translation_keys(root).values())
        # Include the shared lesson controls and introduction recovery messages,
        # which are rendered by the UI rather than stored in lesson definitions.
        keys = lesson_keys | {
            key for key in checker.read_lines(root / 'content/data/texts.keys.txt')
            if key.startswith(('[intro ', '[tutorial ', '[lesson '))
            or key == '[scenario messages]'
        }
        self.assertTrue(keys)
        for name in checker.read_lines(root / 'content/data/texts.list.txt')[1:]:
            table, errors = checker.read_table(root / 'content' / name)
            self.assertEqual(errors, [])
            with self.subTest(catalog=name):
                self.assertEqual(sorted(key for key in keys if not table.get(key, '').strip()), [])

    def test_in_game_menu_entries_are_distinct(self):
        # The in-game menu lists quick Options and full Settings side by side;
        # translating both to the same word left two identical buttons.
        root = Path(__file__).resolve().parents[1]
        for name in checker.read_lines(root / 'content/data/texts.list.txt')[1:]:
            table, errors = checker.read_table(root / 'content' / name)
            self.assertEqual(errors, [])
            with self.subTest(catalog=name):
                labels = [table[key].casefold() for key in ('[save game]', '[AI telemetry]', '[Options]',
                          '[settings]', '[tutorial restart]', '[settings Hive Mind]')]
                self.assertEqual(len(labels), len(set(labels)))

    def test_catalogs_store_logical_letters_not_presentation_forms(self):
        # Legacy Arabic entries were pre-shaped into presentation forms. The
        # renderer shapes and orders text itself, and inspection, search and font
        # fallback need the ordinary letters, so catalogs must not contain them.
        import re
        root = Path(__file__).resolve().parents[1]
        forms = re.compile('[ﭐ-﷿ﹰ-﻾]')
        for name in checker.read_lines(root / 'content/data/texts.list.txt')[1:]:
            table, errors = checker.read_table(root / 'content' / name)
            self.assertEqual(errors, [])
            with self.subTest(catalog=name):
                self.assertEqual(sorted(key for key, value in table.items() if forms.search(value)), [])

    def test_catalogs_do_not_reintroduce_english_fallbacks(self):
        root = Path(__file__).resolve().parents[1]
        allowed = json.loads((root / 'test/translation_shared_values.json').read_text())
        english, errors = checker.read_table(root / 'content/data/texts.en.txt')
        self.assertEqual(errors, [])
        for name in checker.read_lines(root / 'content/data/texts.list.txt')[1:]:
            if name == 'data/texts.en.txt':
                continue
            translated, errors = checker.read_table(root / 'content' / name)
            self.assertEqual(errors, [])
            vocabulary = set(allowed['standard_names_and_key_legends']) | set(
                allowed['shared_vocabulary'][Path(name).name])
            for key in checker.read_lines(root / 'content/data/texts.keys.txt'):
                source = english[key]
                with self.subTest(catalog=name, key=key):
                    value = translated.get(key)
                    self.assertIsNotNone(value)
                    if source and source not in vocabulary:
                        self.assertNotEqual(value, source, 'English fallback')
                    if key.endswith('-Profile]'):
                        self.assertEqual(value.count(r'\n\n'), source.count(r'\n\n'))
                        self.assertTrue(all(part.strip() for part in value.split(r'\n\n')))
                        for section in value.split(r'\n\n'):
                            heading, separator, body = section.partition(':')
                            self.assertTrue(separator and heading.strip() and body.strip(),
                                            'Profile sections need a heading and body separated by ASCII colon')

    def test_source_scanner_covers_wrappers_arrays_and_multiline_literals(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'Production.cpp'
            path.write_text(r'''// getString("[comment]")
/* const char *unused = "[block comment]"; */
const char *example = "the example \"[quoted example]\" is prose";
const char *character = '\"';
getString(
    "[multi" /* spacing */ "line]");
fe::tr(selected ? "[first branch]" : "[second branch]");
const char *labels[] = {"[array key]", R"key([raw key])key"};
musicText(ai.value("metadata field", false) ? "Like" : "Liked");
customAIText("AI label");
libraryText("Library label");
''', encoding='utf-8')
            found = dict(checker.source_keys(path))
            self.assertEqual(set(found), {'[multiline]', '[first branch]',
                '[second branch]', '[array key]', '[raw key]', '[music Like]',
                '[music Liked]', '[AI label]', '[library Library label]'})
            self.assertEqual(found['[multiline]'], 6)

    def test_settings_scanner_covers_implicit_helpers_and_dynamic_categories(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'settings/SettingsScreen.cpp'
            path.parent.mkdir()
            path.write_text('''section("Gesture scrolling");
toggle("control.id", "Wheel enabled",
    "Wheel help", enabled, [](int) {});
choice("mode", selected ? "First label" : "Second label", "", 0, {}, {});
ScrollSlider{"slider.id", "Momentum", "Momentum help", &Settings::momentum};
const char *names[] = {"Controls", "Audio"};
return tr(names[int(category)]);
info(tr("Implicit label"));
return Glob2UI::tr("[" + text + "]");
''', encoding='utf-8')
            self.assertEqual({key for key, _ in checker.source_keys(path)}, {
                '[settings Gesture scrolling]', '[settings Wheel enabled]',
                '[settings Wheel help]', '[settings First label]',
                '[settings Second label]', '[settings Momentum]',
                '[settings Momentum help]', '[settings Controls]',
                '[settings Audio]', '[settings Implicit label]'})

    def test_direct_frontend_prose_is_checked_without_flagging_symbols_or_authored_names(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'screens/Example.cpp'
            path.parent.mkdir()
            path.write_text(r'''button("id", "Untranslated control", [] {});
paragraph(selected ? "First branch" : "Second branch");
caption("\xE2\x99\xA5 " + count);
button("format", ".opus", [] {});
label(player.name);
paragraph(tr("[localized]"));
choice("mode", {"Untranslated option", tr("[localized]")}, 0, {});
panel.actions = {{"id", "Untranslated action", [] {}}, {"ok", tr("[localized]"), [] {}}};
buttons.push_back(item("hive", "Untranslated menu item", HIVE_MIND));
buttons.push_back(item("load", loadLabel, LOAD_GAME));
// paragraph("Comment only");
''', encoding='utf-8')
            self.assertEqual({value for value, _ in checker.source_ui_literals(path)},
                {'Untranslated control', 'First branch', 'Second branch', 'Untranslated option', 'Untranslated action',
                 'Untranslated menu item'})

    def test_frontend_tr_of_prose_instead_of_a_key_is_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            plain = Path(directory) / 'ChooseMapScreen.cpp'
            plain.write_text(r'''title = tr("Size and parameters");
button("ok", tr("[ok]"), {});
other = fe::tr("Qualified prose");
self.tr("member call");
std::string label = tr(dynamicKey);
''', encoding='utf-8')
            self.assertEqual({value for value, _ in checker.unbracketed_tr_calls(plain)},
                             {'Size and parameters', 'Qualified prose'})
            wrapped = Path(directory) / 'CustomGameScreen.cpp'
            wrapped.write_text(r'''namespace {
std::string tr(const std::string &s) { return fe::tr("[" + s + "]"); }
}
title = tr("Landscape");
other = fe::tr("Still prose");
''', encoding='utf-8')
            self.assertEqual({value for value, _ in checker.unbracketed_tr_calls(wrapped)}, {'Still prose'})

    def test_computed_catalog_keys_are_checked(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            metric = root / 'MetricCatalog.cpp'
            metric.write_text('add({.id = "ground movement", .group = Group::Population});')
            self.assertEqual({key for key, _ in checker.source_keys(metric)}, {
                '[stat ground movement]', '[stat ground movement about]'})
            experiment = root / 'ExperimentalFeatures.cpp'
            experiment.write_text('{ExperimentId::New, "new-experiment", "New", "Help"},')
            self.assertEqual({key for key, _ in checker.source_keys(experiment)}, {
                '[experiment new-experiment]', '[experiment new-experiment help]'})

    def test_duplicate_values_are_reported_without_rewriting(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'texts.test.txt'
            original = '[hp]\nHP\n[hp]\nHealth\n'
            path.write_text(original, encoding='utf-8')
            entries, errors = checker.read_table(path)
            self.assertEqual(entries['[hp]'], 'Health')
            self.assertTrue(any('duplicate key' in e for e in errors))
            self.assertEqual(path.read_text(encoding='utf-8'), original)

    def test_missing_value_is_not_an_intentional_empty_value(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / 'texts.test.txt'
            path.write_text('[inn explanation 2]\n', encoding='utf-8')
            self.assertTrue(checker.read_table(path)[1])
            path.write_text('[inn explanation 2]\n\n', encoding='utf-8')
            self.assertEqual(checker.read_table(path), ({'[inn explanation 2]': ''}, []))

    def test_placeholders_preserve_identity_and_multiplicity(self):
        self.assertNotEqual(checker.placeholders('%0 %1'), checker.placeholders('%0 %0'))
        self.assertEqual(checker.placeholders('%0 %1'), checker.placeholders('%1 %0'))
        self.assertEqual(checker.placeholders('%0% uploaded'), {'%0': 1})
        self.assertTrue(checker.invalid_percent('%s'))
        self.assertFalse(checker.invalid_percent('%0%'))

    def test_audit_finds_missing_key_and_bad_placeholder_in_context(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root / 'content/data').mkdir(parents=True)
            (root / 'src').mkdir()
            (root / 'src/test.cpp').write_text('getString("[missing lookup]");', encoding='utf-8')
            (root / 'content/data/texts.list.txt').write_text('data/texts.keys.txt\ndata/texts.en.txt\ndata/texts.xx.txt\n', encoding='utf-8')
            keys = ['[language-code]', '[language]', '[language incomplete]', '[language-tr]', '[%0 to %1]', '[inn explanation 2]', '[new control]', '[school explanation]', '[school explanation 2]', '[absent]']
            (root / 'content/data/texts.keys.txt').write_text('\n'.join(keys)+'\n', encoding='utf-8')
            english = ['en', 'English', 'English - Incomplete', 'Language', '%0 to %1', '', 'New control', 'Improves construction', 'for workers', 'Present in English']
            other = ['xx', 'Example', 'Example - Incomplete', 'Language', '%0 to %0', '', '', 'Localized complete sentence', '']
            for code, values in [('en', english), ('xx', other)]:
                (root / f'content/data/texts.{code}.txt').write_text(''.join(k+'\n'+v+'\n' for k,v in zip(keys, values)), encoding='utf-8')
            (root / 'content/scripts/tutorials').mkdir(parents=True)
            (root / 'content/scripts/tutorials/catalog.json').write_text(json.dumps([
                {'definition': 'scripts/tutorials/sample.json'}]))
            (root / 'content/scripts/tutorials/sample.json').write_text(json.dumps({
                'title': '[new control]', 'steps': [{'help': '[absent]'}]}))
            (root / 'content/data/themes').mkdir()
            (root / 'content/data/themes/index.json').write_text('{"themes":["missing-theme"]}', encoding='utf-8')
            result = checker.audit(root)
            self.assertEqual(result['coverage']['tutorials']['scripts/tutorials/sample.json'], {
                'key_count': 2,
                'display_catalog_gaps': {'data/texts.en.txt': [],
                    'data/texts.xx.txt': ['[absent]', '[new control]']}})
            self.assertTrue(any('unknown translation key [theme missing-theme]' in e for e in result['errors']))
            self.assertTrue(any('unknown translation key [missing lookup]' in e for e in result['errors']))
            self.assertTrue(any('invalid placeholders' in e for e in result['errors']))
            self.assertEqual(result['languages']['data/texts.xx.txt']['untranslated'], ['[absent]', '[new control]'])
            self.assertTrue(any('missing key [absent]' in e for e in result['errors']))
            self.assertTrue(any('would show an English second line' in e for e in result['errors']))
            # An approved fallback only affects completeness, never structural errors.
            (root / 'content/data/texts.pending.txt').write_text('[new control]\n[unknown]\n', encoding='utf-8')
            pending_result = checker.audit(root)
            self.assertEqual(pending_result['languages']['data/texts.xx.txt']['pending'], ['[new control]'])
            self.assertEqual(pending_result['languages']['data/texts.en.txt']['pending'], [])
            self.assertTrue(any('unknown pending key [unknown]' in e for e in pending_result['errors']))
            self.assertTrue(any('invalid placeholders' in e for e in pending_result['errors']))
            self.assertIn('[absent]', pending_result['languages']['data/texts.xx.txt']['untranslated'])
            (root / 'content/data/texts.incomplete.txt').write_text('data/texts.xx.txt\ndata/texts.en.txt\n', encoding='utf-8')
            self.assertTrue(any('must match texts.list.txt in order' in e for e in checker.audit(root)['errors']))


if __name__ == '__main__':
    unittest.main()
