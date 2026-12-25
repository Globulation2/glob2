// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Drawing.h"
#include "Grid.h"
#include "TerrainBuiltins.h"
#include "TerrainType.h"
#include <functional>
#include <utility>
#include <vector>

// The Emoji generator's characters as a table: one row per character, each drawing its layers
// onto a canvas in units of the radius about the map centre, with y pointing down. All artwork is
// native mask geometry, independent of installed fonts and emoji artwork. Adding a character is
// one row and its two drawing functions.
namespace MapGeneration::Emoji
{
/// The masks a character draws on, one per layer, and the primitives it draws with.
struct GlyphCanvas
{
	const Torus &t;
	double cx, cy, radius;
	/// The silhouette; the dark features drawn on it (eyes, mouths, facets, stems); and the parts in
	/// a colour of their own (a tongue, heart eyes, a leaf, a flower's centre).
	std::vector<unsigned char> body, ink, accent;

	GlyphCanvas(const Torus &torus, double radius);
	/// Every corner whose position in radius units satisfies `inside`.
	void fill(std::vector<unsigned char> &mask, const std::function<bool(double, double)> &inside);
	void polygon(std::vector<unsigned char> &mask, const std::vector<std::pair<double, double>> &points);
	/// A stroke whose points and half-widths are in radius units.
	void stroke(std::vector<unsigned char> &mask, std::vector<StrokePoint> path);
	/// An ellipse.
	void oval(std::vector<unsigned char> &mask, double x, double y, double rx, double ry);
	/// The standard pair of eyes, and a smile or frown raised by `lift`.
	void eyes();
	void mouth(bool frown, double lift = 0);
	/// The plain face disc most characters share.
	void disc();
};

/// A character's colours: one terrain look per layer. A look is a rule as well as a colour (sand is
/// unbuildable, lava impassable, ice wears units down), so each is chosen for how it plays, and no
/// two layers of one character take different looks of one rule group: a player reads a look as a
/// rule, and two looks of one group would say "these play differently" when they do not.
struct Palette
{
	TerrainType body, ink, accent;
	/// A band of `rim` this share of the radius wide round the body's edge; 0 for none.
	TerrainType rim;
	double rimWidth;
	/// Island mode's body: the grass colonies live on, in the look nearest the character's colour.
	TerrainType islandGrass = GRASS;
};

struct Glyph
{
	/// Telemetry name and the untranslated choice label.
	const char *name, *label;
	/// Draws the silhouette; null for the plain face disc.
	void (*drawBody)(GlyphCanvas &);
	/// Draws the features and accents; null for a plain silhouette.
	void (*drawFeatures)(GlyphCanvas &);
	Palette palette;
};

/// A character drawn in its layers, each vertex in at most one.
enum class GlyphLayer : unsigned char
{
	None,
	Body,
	Rim,
	Ink,
	Accent
};

/// Append new characters: an explicit `character` option stores the position in this table.
int glyphCount();
const Glyph &glyph(int character);

/// The character in its layers: ink over accent over rim over body. Features and accents may
/// reach outside the silhouette (an apple's stem and leaf).
std::vector<GlyphLayer> glyphLayers(const Torus &, int character, double radius);

/// The silhouette alone: island mode tells a lake (a feature inside it) from a stem outside it.
std::vector<unsigned char> glyphBody(const Torus &, int character, double radius);

/// Whether no two layers of the palette take different looks of one rule group.
bool paletteIsOneLookPerGroup(const Palette &);
} // namespace MapGeneration::Emoji
