#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Find the kinds of landscape the generator catalog does not have yet.

Every playable generator carries catalog tags (docs/map-generators/tags.md). This tool
reads them from the client's own catalog and reports, from three angles, which
combinations of tag values are missing or thin:

1. rare values: tag values that few or no generators carry;
2. missing pairs: two values that never occur on the same generator although, going
   by how common each is alone, several generators would be expected to carry both;
3. distant profiles: complete tag sets for a new generator, each chosen to be as
   different as possible from every existing generator and from the profiles chosen
   before it.

It also lists the existing generators that are most alike, which is where the catalog
is crowded.

Usage:
    glob2 map generators --format json > artifacts/generators.json
    python3 tools/map-generators/tag_gaps.py --catalog artifacts/generators.json
    python3 tools/map-generators/tag_gaps.py --binary build/linux/client/release/src/glob2

The report says where the catalog has room; it does not say that a combination would
make a good map. See docs/map-generators/tag-gaps.md for how to read it.
"""
import argparse
import itertools
import json
import subprocess
import sys

# Categories a distant profile chooses one value from. Style and economy are left out
# of the search: a generator usually carries several of each, and they describe how a
# map plays and what it supplies, which follow from its geography more than they
# define it. They still take part in the rare-value and missing-pair reports.
PROFILE_CATEGORIES = ('terrain', 'water', 'land', 'access', 'homes', 'center', 'fruit',
                      'vegetation', 'layout')

# Combinations that cannot describe a real map, as "a profile with this tag must have
# one of these values in that category". They keep the distant-profile search from
# proposing nonsense, and keep pairs that the definitions rule out from being reported
# as gaps. Every tag named here must exist in the vocabulary: check_rules() fails
# otherwise, so a vocabulary change cannot silently disable a rule.
COHERENCE_RULES = (
    # Colonies on different landmasses need water between them and must swim.
    ('land:shared-islands', 'water', ('abundant', 'dominant')),
    ('land:shared-islands', 'access', ('swimming',)),
    ('land:separate-islands', 'water', ('abundant', 'dominant')),
    ('land:separate-islands', 'access', ('swimming',)),
    # Swimming and a watery centre both need water to exist.
    ('access:swimming', 'water', ('moderate', 'abundant', 'dominant')),
    ('center:water', 'water', ('moderate', 'abundant', 'dominant')),
    # Central fruit is a centre that can be walked to and fought over.
    ('fruit:central', 'center', ('prize', 'open-ground', 'water')),
    # A radial layout is arranged round a centre, so the centre is something.
    ('layout:radial', 'center', ('prize', 'open-ground', 'water', 'barrier', 'stronghold')),
    # A colony in the middle is a designed siege, not a natural or urban accident.
    ('center:stronghold', 'terrain', ('arena', 'stronghold')),
    # A drawn picture is the novelty theme, and only growth can block every route.
    ('layout:figurative', 'terrain', ('novelty',)),
    ('access:clearing', 'vegetation', ('lush',)),
)

# Values a distant profile never proposes: a novelty map is a one-off joke or picture,
# not a gap to fill by formula.
EXCLUDED_PROFILE_TAGS = ('terrain:novelty', 'layout:figurative')


class Catalog:
    """The tag vocabulary and the playable generators' tags, indexed for analysis."""

    def __init__(self, document):
        try:
            vocabulary = document['tagVocabulary']
            generators = document['generators']
        except (KeyError, TypeError):
            raise ValueError('Expected the output of "glob2 map generators --format json" '
                             'with "generators" and "tagVocabulary"') from None
        # category -> its values, in vocabulary order.
        self.values = {entry['category']: tuple(entry['values']) for entry in vocabulary}
        # Required categories are the ones every playable generator must carry.
        self.required = tuple(entry['category'] for entry in vocabulary if entry['minimum'] > 0)
        # generator id -> category -> the set of values it carries there.
        self.generators = {}
        for generator in generators:
            if generator.get('editorOnly'):
                continue
            carried = {category: set() for category in self.values}
            for tag in generator['tags']:
                category, _, value = tag.partition(':')
                if value not in self.values.get(category, ()):
                    raise ValueError(f'{generator["id"]} carries {tag}, which is not in the vocabulary')
                carried[category].add(value)
            self.generators[generator['id']] = carried
        if not self.generators:
            raise ValueError('The catalog has no playable generators')
        self.ids = sorted(self.generators)

    def carriers(self, category, value):
        """How many playable generators carry category:value."""
        return sum(value in self.generators[i][category] for i in self.ids)


def split(tag):
    category, _, value = tag.partition(':')
    return category, value


def check_rules(catalog, rules=COHERENCE_RULES, excluded=EXCLUDED_PROFILE_TAGS):
    """Fail when a rule names a tag or category the vocabulary no longer has."""
    def known(category, value):
        return value in catalog.values.get(category, ())
    for tag, category, allowed in rules:
        named = [split(tag)] + [(category, value) for value in allowed]
        for c, v in named:
            if not known(c, v):
                raise ValueError(f'Coherence rule for {tag} names {c}:{v}, which is not in the vocabulary')
    for tag in excluded:
        if not known(*split(tag)):
            raise ValueError(f'Excluded profile tag {tag} is not in the vocabulary')


def pair_allowed(first, second, rules=COHERENCE_RULES):
    """Whether two tags from different categories may share a generator under the rules."""
    for a, b in ((first, second), (second, first)):
        category, value = split(b)
        for tag, constrained, allowed in rules:
            if tag == a and constrained == category and value not in allowed:
                return False
    return True


def profile_allowed(profile, rules=COHERENCE_RULES):
    """Whether a profile (category -> value, possibly partial) satisfies every rule it can test."""
    for tag, constrained, allowed in rules:
        category, value = split(tag)
        if profile.get(category) == value and constrained in profile and profile[constrained] not in allowed:
            return False
    return True


def rare_values(catalog, limit):
    """Required-category values carried by at most `limit` generators, rarest first."""
    found = []
    for category in catalog.required:
        for value in catalog.values[category]:
            count = catalog.carriers(category, value)
            if count <= limit:
                found.append({'tag': f'{category}:{value}', 'generators': count})
    return sorted(found, key=lambda row: (row['generators'], row['tag']))


def missing_pairs(catalog, minimum_expected):
    """Pairs of values never carried together, most surprising first.

    "Expected" is the number of generators that would carry both if the two categories
    were unrelated: carriers(a) * carriers(b) / generators. A pair is surprising when
    that number is high and the observed count is zero. Pairs the coherence rules
    forbid are definitional, not gaps, and are left out.
    """
    total = len(catalog.ids)
    found = []
    for first, second in itertools.combinations(catalog.required, 2):
        for a in catalog.values[first]:
            for b in catalog.values[second]:
                together = sum(a in catalog.generators[i][first] and b in catalog.generators[i][second]
                               for i in catalog.ids)
                count_a, count_b = catalog.carriers(first, a), catalog.carriers(second, b)
                expected = count_a * count_b / total
                tags = (f'{first}:{a}', f'{second}:{b}')
                if together == 0 and expected >= minimum_expected and pair_allowed(*tags):
                    found.append({'tags': list(tags), 'expected': round(expected, 2),
                                  'generators': [count_a, count_b]})
    return sorted(found, key=lambda row: (-row['expected'], row['tags']))


def jaccard_distance(first, second):
    """0 for identical sets, 1 for disjoint ones; two empty sets are identical."""
    union = first | second
    return 1 - len(first & second) / len(union) if union else 0.0


def generator_distance(catalog, first, second, categories):
    """Distance between two generators: one Jaccard distance per category, summed."""
    return sum(jaccard_distance(catalog.generators[first][c], catalog.generators[second][c])
               for c in categories)


def nearest_neighbours(catalog, categories):
    """Each generator with its closest other generator, most alike first."""
    rows = []
    for generator in catalog.ids:
        distance, other = min((generator_distance(catalog, generator, other, categories), other)
                              for other in catalog.ids if other != generator)
        rows.append({'generator': generator, 'nearest': other, 'distance': round(distance, 2)})
    return sorted(rows, key=lambda row: (row['distance'], row['generator']))


def candidate_profiles(catalog, categories):
    """Every coherent profile with its distance to each generator.

    Yields (values, distances): `values` holds one value per category, `distances` one
    number per generator in catalog.ids order. A profile's distance to a generator is
    the sum over categories of the Jaccard distance between the profile's single value
    and the set the generator carries, so matching one of a generator's two access
    values counts as half a match.

    The walk is depth first and carries the running distance sums down, so the cost of
    a leaf is one addition per generator, and a branch that already breaks a coherence
    rule is abandoned without visiting its leaves.
    """
    excluded = {split(tag) for tag in EXCLUDED_PROFILE_TAGS}
    # per_value[depth][value] -> that value's distance to each generator in this category.
    per_value = []
    for category in categories:
        table = {}
        for value in catalog.values[category]:
            if (category, value) not in excluded:
                table[value] = [jaccard_distance({value}, catalog.generators[i][category])
                                for i in catalog.ids]
        per_value.append(table)

    def walk(depth, profile, sums):
        if depth == len(categories):
            yield tuple(profile[c] for c in categories), sums
            return
        category = categories[depth]
        for value, distances in per_value[depth].items():
            profile[category] = value
            if profile_allowed(profile):
                yield from walk(depth + 1, profile, [s + d for s, d in zip(sums, distances)])
        profile.pop(category, None)

    yield from walk(0, {}, [0.0] * len(catalog.ids))


def distant_profiles(catalog, count, categories=None):
    """`count` profiles, each as far as possible from the catalog and from earlier picks.

    This is farthest-point selection. A candidate's score is its distance to the
    nearest thing already there: an existing generator, or a profile picked earlier
    (counted as the number of categories that differ). The first pick is therefore the
    profile farthest from its nearest generator; later picks avoid repeating it, so
    the list spreads over the empty parts of the catalog instead of returning
    near-copies of one answer. Ties go to the higher mean distance to all generators.
    """
    if categories is None:
        categories = tuple(c for c in PROFILE_CATEGORIES if c in catalog.values)
    candidates = []
    for values, distances in candidate_profiles(catalog, categories):
        nearest = min(range(len(distances)), key=distances.__getitem__)
        candidates.append({'values': values, 'nearest': catalog.ids[nearest],
                           'to_catalog': distances[nearest],
                           'mean': sum(distances) / len(distances)})
    for candidate in candidates:
        candidate['clearance'] = candidate['to_catalog']
    picks = []
    while candidates and len(picks) < count:
        best = max(candidates, key=lambda c: (c['clearance'], c['mean']))
        picks.append({'profile': [f'{c}:{v}' for c, v in zip(categories, best['values'])],
                      'distance_to_nearest_generator': round(best['to_catalog'], 2),
                      'nearest_generator': best['nearest'],
                      'mean_distance': round(best['mean'], 2),
                      'distance_to_earlier_picks': round(best['clearance'], 2)})
        for candidate in candidates:
            differing = sum(a != b for a, b in zip(candidate['values'], best['values']))
            candidate['clearance'] = min(candidate['clearance'], differing)
    return {'categories': list(categories), 'candidates': len(candidates), 'picks': picks}


def analyse(catalog, rare_limit=4, minimum_expected=1.5, picks=5):
    """The whole report as a JSON-ready dictionary."""
    check_rules(catalog)
    categories = tuple(c for c in PROFILE_CATEGORIES if c in catalog.values)
    return {'generators': len(catalog.ids),
            'rare_values': rare_values(catalog, rare_limit),
            'missing_pairs': missing_pairs(catalog, minimum_expected),
            'nearest_neighbours': nearest_neighbours(catalog, categories),
            'distant_profiles': distant_profiles(catalog, picks, categories)}


def render(report, pairs=20, neighbours=8):
    """The report as plain text."""
    lines = [f'{report["generators"]} playable generators', '', 'Rare values']
    lines += [f'  {row["generators"]:3d}  {row["tag"]}' for row in report['rare_values']] or ['  none']
    lines += ['', 'Pairs never seen together (expected count if the categories were unrelated)']
    lines += [f'  {row["expected"]:5.1f}  {row["tags"][0]} + {row["tags"][1]}'
              f'  ({row["generators"][0]} and {row["generators"][1]} alone)'
              for row in report['missing_pairs'][:pairs]] or ['  none']
    distant = report['distant_profiles']
    scale = len(distant['categories'])
    lines += ['', f'Most alike generators (distance to the nearest other, 0 to {scale})']
    lines += [f'  {row["distance"]:4.1f}  {row["generator"]} ~ {row["nearest"]}'
              for row in report['nearest_neighbours'][:neighbours]]
    lines += ['', f'Distant profiles (from {distant["candidates"]} coherent candidates, distance 0 to {scale})']
    for number, pick in enumerate(distant['picks'], 1):
        lines.append(f'  {number}. {pick["distance_to_nearest_generator"]:.1f} from {pick["nearest_generator"]}, '
                     f'its nearest generator; {pick["distance_to_earlier_picks"]:.1f} from anything already listed')
        lines.append('     ' + '  '.join(pick['profile']))
    return '\n'.join(lines)


def load(arguments):
    """The catalog document from --catalog, or from running --binary."""
    if arguments.catalog:
        with open(arguments.catalog, encoding='utf-8') as source:
            return json.load(source)
    result = subprocess.run([arguments.binary, 'map', 'generators', '--format', 'json'],
                            capture_output=True, text=True, check=True)
    return json.loads(result.stdout)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--catalog', help='output of "glob2 map generators --format json"')
    source.add_argument('--binary', help='client executable to ask for the catalog')
    parser.add_argument('--format', choices=('text', 'json'), default='text')
    parser.add_argument('--picks', type=int, default=5, help='distant profiles to propose (default 5)')
    parser.add_argument('--pairs', type=int, default=20, help='missing pairs to print in text (default 20)')
    parser.add_argument('--rare-limit', type=int, default=4,
                        help='list values carried by at most this many generators (default 4)')
    parser.add_argument('--min-expected', type=float, default=1.5,
                        help='smallest expected count for a missing pair to be listed (default 1.5)')
    arguments = parser.parse_args(argv)
    try:
        report = analyse(Catalog(load(arguments)), arguments.rare_limit, arguments.min_expected,
                         arguments.picks)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f'tag_gaps: {error}', file=sys.stderr)
        return 1
    print(json.dumps(report, indent=1) if arguments.format == 'json' else render(report, arguments.pairs))
    return 0


if __name__ == '__main__':
    sys.exit(main())
