# Finding gaps in the catalog

`tools/map-generators/tag_gaps.py` reads every playable generator's
[tags](tags.md) and reports which kinds of landscape the catalog lacks. Use it when
choosing what to build next, and rerun it after adding a generator.

```sh
"$GLOB2_BIN" map generators --format json > artifacts/generators.json
python3 tools/map-generators/tag_gaps.py --catalog artifacts/generators.json
python3 tools/map-generators/tag_gaps.py --binary "$GLOB2_BIN" --format json
```

The catalog JSON carries each generator's `tags` and the `tagVocabulary`, so the tool
also sees values that no generator uses. It needs only the Python standard library.

## What it reports

| Section | Meaning |
| --- | --- |
| Rare values | Values of a required category carried by at most `--rare-limit` generators (default 4), including values nobody carries. |
| Pairs never seen together | Two values from different categories that no generator combines. The number is how many generators would carry both if the two categories were unrelated: carriers of one, times carriers of the other, divided by the number of generators. Pairs below `--min-expected` (default 1.5) are not listed. |
| Most alike generators | Each generator's distance to its nearest other generator, closest first. This is where the catalog is crowded. |
| Distant profiles | `--picks` complete tag sets (default 5) for a new generator, each as far as possible from every existing generator and from the profiles listed before it. |

## Distance

A profile chooses one value in each of `terrain`, `water`, `land`, `access`, `homes`,
`center`, `fruit`, `vegetation` and `layout`. Its distance to a generator adds one per
category where they differ, so it runs from 0 to 9. Where a generator carries several
values in a category, sharing one of them counts as a partial match: one of two is
half a category apart. The distance between two generators is the same sum, over the
values each carries.

`style` and `economy` are left out of the profile search because a generator usually
carries several of each and they follow from the geography; both still appear in the
rare-value and missing-pair sections. `feature` and `fairness` are optional and take
no part.

Profiles are picked farthest-first: the first is the coherent profile whose nearest
generator is farthest away, and each later one also keeps its distance from the
profiles already picked. Without that, the list would be near-copies of one answer.

## Coherence rules

Some combinations cannot describe a map: colonies on separate islands with scarce
water, central fruit with no centre, a radial layout with nothing in the middle. The
`COHERENCE_RULES` table at the top of the tool lists them, each as "a profile with
this tag must take one of these values in that category". The rules remove impossible
profiles from the search and definitional pairs from the missing-pair section. Novelty
themes and figurative layouts are never proposed.

The tool refuses to run when a rule names a tag that is not in the vocabulary. After
changing the vocabulary in `GeneratorTags.h`, update the rules and
`PROFILE_CATEGORIES` in the same change.

## Reading the result

The report shows where the catalog has room. It does not show that a combination
would play well.

- The most distant profiles tend to stack every rare value at once. Treat them as
  directions, and expect to drop a tag or two when turning one into a design.
- The missing pairs are usually the more practical prompts: each is a single idea no
  landscape has tried.
- A rare value may be rare for a reason. Check the [game rules](game-rules-for-map-design.md)
  before designing around one.
- Distances depend on the tags being right. A generator whose tags are stale skews
  every section, so fix the tags first.

`python3 test/test_tag_gaps.py` covers the analysis on a small invented catalog.
