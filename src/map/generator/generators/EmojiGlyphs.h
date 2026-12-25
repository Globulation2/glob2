// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Drawing.h"
#include "Grid.h"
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
	/// The silhouette, and the features drawn on it (eyes, mouths, facets).
	std::vector<unsigned char> body, ink;

	GlyphCanvas(const Torus &torus, double radius);
	/// Every corner whose position in radius units satisfies `inside`.
	void fill(std::vector<unsigned char> &mask, const std::function<bool(double, double)> &inside);
	void polygon(std::vector<unsigned char> &mask, const std::vector<std::pair<double, double>> &points);
	/// A stroke whose points and half-widths are in radius units.
	void stroke(std::vector<unsigned char> &mask, std::vector<StrokePoint> path);
	/// An ellipse of ink.
	void oval(double x, double y, double rx, double ry);
	/// The standard pair of eyes, and a smile or frown raised by `lift`.
	void eyes();
	void mouth(bool frown, double lift = 0);
	/// The plain face disc most characters share.
	void disc();
};

struct Glyph
{
	/// Telemetry name and the untranslated choice label.
	const char *name, *label;
	/// Draws the silhouette; null for the plain face disc.
	void (*drawBody)(GlyphCanvas &);
	/// Draws the features; null for a plain silhouette.
	void (*drawInk)(GlyphCanvas &);
};

/// Append new characters: an explicit `character` option stores the position in this table.
int glyphCount();
const Glyph &glyph(int character);

/// The character as one mask of ink. Features are negative space in a filled shape and ink in an
/// outlined one, whose rim is `thickness` corners wide.
std::vector<unsigned char> glyphMask(const Torus &, int character, bool outline, double radius,
									 double thickness);
} // namespace MapGeneration::Emoji
