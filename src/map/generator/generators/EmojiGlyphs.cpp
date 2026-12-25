// SPDX-License-Identifier: GPL-3.0-or-later
#include "EmojiGlyphs.h"
#include "Geometry.h"
#include "Morphology.h"
#include "TerrainGroupTable.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace MapGeneration::Emoji
{
namespace
{
bool inDisc(double u, double v, double x, double y, double r)
{
	return (u - x) * (u - x) + (v - y) * (v - y) <= r * r;
}
bool inRoundedBox(double u, double v, double x, double y, double hw, double hh, double r)
{
	const double dx = std::max(std::abs(u - x) - (hw - r), 0.0),
				 dy = std::max(std::abs(v - y) - (hh - r), 0.0);
	return std::abs(u - x) <= hw && std::abs(v - y) <= hh && dx * dx + dy * dy <= r * r;
}

// Silhouettes.
void skullBody(GlyphCanvas &c)
{
	c.fill(c.body, [](double u, double v)
		   { return inDisc(u, v, 0, -0.12, 0.86) || inRoundedBox(u, v, 0, 0.45, 0.50, 0.42, 0.15); });
}
void heartBody(GlyphCanvas &c)
{
	std::vector<std::pair<double, double>> points;
	for (int j = 0; j < 120; ++j)
	{
		const double a = 2 * kPi * j / 120;
		points.push_back({std::pow(std::sin(a), 3), -(13 * std::cos(a) - 5 * std::cos(2 * a) -
													  2 * std::cos(3 * a) - std::cos(4 * a)) /
														16});
	}
	c.polygon(c.body, points);
	// A molten heart at its middle.
	for (auto &p : points)
		p = {0.42 * p.first, 0.42 * p.second - 0.05};
	c.polygon(c.accent, points);
}
void starBody(GlyphCanvas &c)
{
	std::vector<std::pair<double, double>> points;
	for (int j = 0; j < 10; ++j)
	{
		const double a = 2 * kPi * j / 10;
		const double reach = j % 2 ? 0.46 : 1.0;
		points.push_back({reach * std::cos(a - kPi / 2), reach * std::sin(a - kPi / 2)});
	}
	c.polygon(c.body, points);
}
void flowerBody(GlyphCanvas &c)
{
	// Five petals that meet well outside the centre, so every petal stays one piece of land.
	std::vector<std::pair<double, double>> points;
	for (int j = 0; j < 180; ++j)
	{
		const double a = 2 * kPi * j / 180, reach = 0.62 + 0.38 * std::abs(std::cos(2.5 * a));
		points.push_back({reach * std::cos(a - kPi / 2), reach * std::sin(a - kPi / 2)});
	}
	c.polygon(c.body, points);
}
void cloverBody(GlyphCanvas &c)
{
	c.fill(c.body, [](double u, double v)
		   {
			   return inDisc(u, v, 0, -0.08, 0.30) || inDisc(u, v, -0.34, -0.42, 0.38) ||
					  inDisc(u, v, 0.34, -0.42, 0.38) || inDisc(u, v, -0.34, 0.26, 0.38) ||
					  inDisc(u, v, 0.34, 0.26, 0.38);
		   });
	c.stroke(c.accent, {{0, 0.42, 0.09}, {0.10, 0.72, 0.08}, {0.26, 0.94, 0.07}});
}
void teardropBody(GlyphCanvas &c)
{
	std::vector<std::pair<double, double>> points;
	for (int j = 0; j < 120; ++j)
	{
		const double a = 2 * kPi * j / 120;
		points.push_back({std::sin(a) * std::sin(a / 2), -0.98 * std::cos(a)});
	}
	c.polygon(c.body, points);
}
void cloudBody(GlyphCanvas &c)
{
	c.fill(c.body, [](double u, double v)
		   {
			   return inDisc(u, v, -0.55, 0.24, 0.34) || inDisc(u, v, -0.22, -0.02, 0.40) ||
					  inDisc(u, v, 0.25, -0.10, 0.48) || inDisc(u, v, 0.60, 0.24, 0.34) ||
					  (u >= -0.55 && u <= 0.60 && v >= 0.10 && v <= 0.58);
		   });
}
void gemBody(GlyphCanvas &c)
{
	c.polygon(c.body, {{-0.45, -0.65}, {0.45, -0.65}, {0.95, -0.18}, {0, 0.92}, {-0.95, -0.18}});
}
void appleBody(GlyphCanvas &c)
{
	c.fill(c.body, [](double u, double v)
		   {
			   return inDisc(u, v, -0.33, 0.10, 0.60) || inDisc(u, v, 0.33, 0.10, 0.60);
		   });
	c.fill(c.accent, [](double u, double v)
		   {
			   // The leaf is an ellipse tilted up and away from the stem.
			   const double cs = std::cos(-0.44), s = std::sin(-0.44), lu = u - 0.30, lv = v + 0.68;
			   const double along = (lu * cs + lv * s) / 0.25, across = (-lu * s + lv * cs) / 0.11;
			   return along * along + across * across <= 1;
		   });
	c.stroke(c.ink, {{0, -0.32, 0.06}, {0.06, -0.80, 0.05}});
}
void speechBubbleBody(GlyphCanvas &c)
{
	c.fill(c.body, [](double u, double v) { return inRoundedBox(u, v, 0, -0.15, 0.95, 0.58, 0.32); });
	c.polygon(c.body, {{-0.55, 0.30}, {-0.10, 0.30}, {-0.65, 0.95}});
}
void shieldBody(GlyphCanvas &c)
{
	// Straight sides curving to a point: a quadratic Bezier on each side.
	std::vector<std::pair<double, double>> points{{-0.82, -0.92}, {0.82, -0.92}};
	for (int j = 0; j <= 24; ++j)
	{
		const double s = j / 24.0;
		points.push_back({0.82 * (1 - s * s), -0.07 + 1.24 * s - 0.24 * s * s});
	}
	for (int j = 23; j >= 0; --j)
	{
		const double s = j / 24.0;
		points.push_back({-0.82 * (1 - s * s), -0.07 + 1.24 * s - 0.24 * s * s});
	}
	c.polygon(c.body, points);
}

// Characters added with colour (revision 14). Each draws its features with its silhouette.
void sunBody(GlyphCanvas &c)
{
	c.fill(c.body, [](double u, double v) { return inDisc(u, v, 0, 0, 0.64); });
	for (int j = 0; j < 8; ++j)
	{
		const double a = 2 * kPi * j / 8;
		c.polygon(c.body, {{0.60 * std::cos(a - 0.21), 0.60 * std::sin(a - 0.21)},
						   {std::cos(a), std::sin(a)},
						   {0.60 * std::cos(a + 0.21), 0.60 * std::sin(a + 0.21)}});
	}
	c.oval(c.ink, -0.22, -0.15, 0.06, 0.09);
	c.oval(c.ink, 0.22, -0.15, 0.06, 0.09);
	std::vector<StrokePoint> smile;
	for (int j = 0; j <= 16; ++j)
	{
		const double x = -0.30 + 0.60 * j / 16;
		smile.push_back({x, 0.30 - 1.2 * x * x, 0.04});
	}
	c.stroke(c.ink, smile);
}
void moonBody(GlyphCanvas &c)
{
	c.fill(c.body, [](double u, double v)
		   { return inDisc(u, v, 0, 0, 0.95) && !inDisc(u, v, 0.38, -0.10, 0.80); });
	c.oval(c.ink, -0.62, -0.30, 0.09, 0.09);
	c.oval(c.ink, -0.66, 0.25, 0.07, 0.07);
	c.oval(c.ink, -0.35, 0.66, 0.06, 0.06);
}
void fireBody(GlyphCanvas &c)
{
	// A teardrop whose tip leans: lava inside the flame, and a sand-yellow heart inside the lava.
	std::vector<std::pair<double, double>> flame, lava, core;
	for (int j = 0; j < 120; ++j)
	{
		const double a = 2 * kPi * j / 120, w = std::sin(a / 2);
		const double x = 0.80 * std::sin(a) * w + 0.16 * (1 - w) * (1 - w), y = -0.98 * std::cos(a);
		flame.push_back({x, y});
		lava.push_back({0.55 * x, 0.55 * y + 0.30});
		core.push_back({0.25 * x, 0.25 * y + 0.52});
	}
	c.polygon(c.body, flame);
	c.polygon(c.accent, lava);
	c.polygon(c.ink, core);
}
void pumpkinBody(GlyphCanvas &c)
{
	c.oval(c.body, -0.38, 0.08, 0.50, 0.66);
	c.oval(c.body, 0.38, 0.08, 0.50, 0.66);
	c.oval(c.body, 0, 0.08, 0.42, 0.70);
	c.stroke(c.accent, {{0, -0.58, 0.07}, {0.10, -0.88, 0.07}});
	c.polygon(c.ink, {{-0.42, -0.08}, {-0.18, -0.08}, {-0.30, -0.30}});
	c.polygon(c.ink, {{0.42, -0.08}, {0.18, -0.08}, {0.30, -0.30}});
	c.polygon(c.ink, {{-0.45, 0.25}, {-0.25, 0.33}, {-0.10, 0.25}, {0, 0.33}, {0.10, 0.25},
					  {0.25, 0.33}, {0.45, 0.25}, {0.25, 0.50}, {-0.25, 0.50}});
}
void ghostBody(GlyphCanvas &c)
{
	c.fill(c.body, [](double u, double v)
		   {
			   const bool dome = v <= -0.15 && inDisc(u, v, 0, -0.15, 0.75);
			   // Three scallops along the hem.
			   const bool sheet = std::abs(u) <= 0.75 && v >= -0.15 &&
								  v <= 0.70 + 0.16 * std::abs(std::sin(u * kPi / 0.5));
			   return dome || sheet;
		   });
	c.oval(c.ink, -0.28, -0.25, 0.10, 0.15);
	c.oval(c.ink, 0.28, -0.25, 0.10, 0.15);
	c.oval(c.ink, 0, 0.18, 0.13, 0.17);
}
void mushroomBody(GlyphCanvas &c)
{
	c.fill(c.body, [](double u, double v) { return v <= 0.05 && inDisc(u, v, 0, 0.05, 0.92); });
	c.fill(c.accent,
		   [](double u, double v) { return inRoundedBox(u, v, 0, 0.48, 0.28, 0.45, 0.15); });
	c.oval(c.ink, -0.45, -0.25, 0.13, 0.13);
	c.oval(c.ink, 0.10, -0.50, 0.15, 0.15);
	c.oval(c.ink, 0.52, -0.18, 0.11, 0.11);
}
void snowmanBody(GlyphCanvas &c)
{
	c.fill(c.body, [](double u, double v)
		   { return inDisc(u, v, 0, -0.56, 0.38) || inDisc(u, v, 0, 0.32, 0.64); });
	c.oval(c.ink, -0.13, -0.64, 0.05, 0.06);
	c.oval(c.ink, 0.13, -0.64, 0.05, 0.06);
	for (double y : {0.08, 0.32, 0.56})
		c.oval(c.ink, 0, y, 0.06, 0.06);
	c.stroke(c.accent, {{0, -0.50, 0.05}, {0.24, -0.46, 0.02}});
}
void watermelonBody(GlyphCanvas &c)
{
	// A slice: the lower half of a disc, a fertile rind round red flesh, and seeds.
	c.fill(c.body, [](double u, double v) { return v >= -0.45 && inDisc(u, v, 0, -0.45, 0.98); });
	c.fill(c.accent, [](double u, double v)
		   { return v >= -0.45 && inDisc(u, v, 0, -0.45, 0.98) && !inDisc(u, v, 0, -0.45, 0.80); });
	for (const auto &[x, y] : std::vector<std::pair<double, double>>{
			 {-0.45, -0.18}, {-0.16, 0.04}, {0.16, 0.04}, {0.45, -0.18}, {0, -0.24}})
		c.oval(c.ink, x, y, 0.045, 0.07);
}

// Features. Keep feature land within about 0.55 of the radius: crossings stop short of that, so a
// larger eye, tongue or facet island would get a causeway and a cramped colony of its own.
void smileInk(GlyphCanvas &c)
{
	c.eyes();
	c.mouth(false);
}
void sadInk(GlyphCanvas &c)
{
	c.eyes();
	c.mouth(true);
}
void winkInk(GlyphCanvas &c)
{
	c.oval(c.ink, -0.34, -0.28, 0.095, 0.14);
	c.stroke(c.ink, {{0.20, -0.23, 0.045}, {0.34, -0.31, 0.045}, {0.48, -0.23, 0.045}});
	c.mouth(false);
}
void surprisedInk(GlyphCanvas &c)
{
	c.eyes();
	c.oval(c.ink, 0, 0.37, 0.15, 0.21);
}
void heartEyesInk(GlyphCanvas &c)
{
	for (double x : {-0.36, 0.36})
	{
		c.oval(c.accent, x - 0.08, -0.29, 0.12, 0.13);
		c.oval(c.accent, x + 0.08, -0.29, 0.12, 0.13);
		c.stroke(c.accent, {{x - 0.14, -0.27, 0.08}, {x, -0.08, 0.06}, {x + 0.14, -0.27, 0.08}});
	}
	c.mouth(false);
}
void sunglassesInk(GlyphCanvas &c)
{
	c.stroke(c.ink, {{-0.76, -0.29, 0.055}, {0.76, -0.29, 0.055}});
	c.stroke(c.ink, {{-0.53, -0.25, 0.15}, {-0.30, -0.25, 0.15}});
	c.stroke(c.ink, {{0.30, -0.25, 0.15}, {0.53, -0.25, 0.15}});
	c.mouth(false);
}
void neutralInk(GlyphCanvas &c)
{
	c.eyes();
	c.stroke(c.ink, {{-0.38, 0.40, 0.05}, {0.38, 0.40, 0.05}});
}
void sleepingInk(GlyphCanvas &c)
{
	for (double x : {-0.30, 0.30})
		c.stroke(c.ink, {{x - 0.12, -0.29, 0.045}, {x, -0.22, 0.045}, {x + 0.12, -0.29, 0.045}});
	c.oval(c.ink, 0, 0.45, 0.09, 0.07);
}
void grinInk(GlyphCanvas &c)
{
	for (double x : {-0.30, 0.30})
		c.stroke(c.ink, {{x - 0.12, -0.22, 0.045}, {x, -0.33, 0.045}, {x + 0.12, -0.22, 0.045}});
	// A wide open D-shaped mouth: the lower half of an ellipse.
	c.fill(c.ink, [](double u, double v)
		   {
			   const double du = u / 0.50, dv = (v - 0.16) / 0.40;
			   return v >= 0.16 && du * du + dv * dv <= 1;
		   });
}
void kissingInk(GlyphCanvas &c)
{
	c.eyes();
	c.oval(c.ink, 0.08, 0.42, 0.08, 0.11);
}
void angryInk(GlyphCanvas &c)
{
	c.eyes();
	c.stroke(c.ink, {{-0.58, -0.62, 0.05}, {-0.16, -0.50, 0.05}});
	c.stroke(c.ink, {{0.16, -0.50, 0.05}, {0.58, -0.62, 0.05}});
	c.mouth(true);
}
void tongueOutInk(GlyphCanvas &c)
{
	c.eyes();
	c.mouth(false, 0.16);
	c.oval(c.accent, 0.12, 0.44, 0.11, 0.10);
}
void skullInk(GlyphCanvas &c)
{
	c.oval(c.ink, -0.33, -0.15, 0.19, 0.21);
	c.oval(c.ink, 0.33, -0.15, 0.19, 0.21);
	c.polygon(c.ink, {{0, 0.12}, {0.09, 0.30}, {-0.09, 0.30}});
	c.stroke(c.ink, {{-0.36, 0.58, 0.035}, {0.36, 0.58, 0.035}});
	for (double x : {-0.24, -0.08, 0.08, 0.24})
		c.stroke(c.ink, {{x, 0.48, 0.035}, {x, 0.70, 0.035}});
}
void flowerInk(GlyphCanvas &c)
{
	c.oval(c.accent, 0, 0, 0.20, 0.20);
}
void gemInk(GlyphCanvas &c)
{
	// Facet lines stop short of each other and the edge, so they never cut the gem apart.
	c.stroke(c.ink, {{-0.46, -0.18, 0.04}, {0.46, -0.18, 0.04}});
	c.stroke(c.ink, {{-0.30, -0.04, 0.04}, {-0.04, 0.40, 0.04}});
	c.stroke(c.ink, {{0.30, -0.04, 0.04}, {0.04, 0.40, 0.04}});
}
void speechBubbleInk(GlyphCanvas &c)
{
	for (double x : {-0.42, 0.0, 0.42})
		c.oval(c.ink, x, -0.15, 0.12, 0.12);
}
void shieldInk(GlyphCanvas &c)
{
	c.stroke(c.ink, {{0, -0.62, 0.07}, {0, 0.50, 0.07}});
	c.stroke(c.ink, {{-0.50, -0.28, 0.07}, {0.50, -0.28, 0.07}});
}

// The faces: a band of true-yellow sand round a buildable ochre middle that holds the eyes and
// mouth (maintainer, 2026-12-24: "sand rim, ochre core", 22% of the radius). Sand is the only
// emoji yellow in the catalogue and is unbuildable; weathered sandstone is the nearest buildable
// look. Pumice is the walkable black.
constexpr double kFaceRim = 0.22;
// On an island the face is dry grass, the nearest grass to yellow, inside a yellow beach.
constexpr Palette kFace{WEATHERED_SANDSTONE, PUMICE, WEATHERED_SANDSTONE, SAND, kFaceRim, DRY_GRASS};
constexpr Glyph kGlyphs[] = {
	{"smile", "Smiley", nullptr, smileInk, kFace},
	{"sad", "Sad face", nullptr, sadInk, kFace},
	{"wink", "Winking face", nullptr, winkInk, kFace},
	{"surprised", "Surprised face", nullptr, surprisedInk, kFace},
	{"heart-eyes", "Heart eyes", nullptr, heartEyesInk, {WEATHERED_SANDSTONE, PUMICE, MOLTEN_LAVA_POOL, SAND, kFaceRim, DRY_GRASS}},
	{"sunglasses", "Sunglasses", nullptr, sunglassesInk, kFace},
	{"heart", "Heart", heartBody, nullptr, {LATERITE, PUMICE, MOLTEN_LAVA_POOL, LATERITE, 0}},
	{"star", "Star", starBody, nullptr, {WEATHERED_SANDSTONE, PUMICE, WEATHERED_SANDSTONE, SAND, 0.12, DRY_GRASS}},
	{"neutral", "Neutral face", nullptr, neutralInk, kFace},
	{"sleeping", "Sleeping face", nullptr, sleepingInk, kFace},
	{"grin", "Grinning face", nullptr, grinInk, kFace},
	{"kissing", "Kissing face", nullptr, kissingInk, kFace},
	{"angry", "Angry face", nullptr, angryInk, {LATERITE, PUMICE, LATERITE, DUNE_SAND, kFaceRim}},
	{"tongue-out", "Tongue out", nullptr, tongueOutInk, {WEATHERED_SANDSTONE, PUMICE, BRICK_PATH, SAND, kFaceRim, DRY_GRASS}},
	{"skull", "Skull", skullBody, skullInk, {MOONSTONE_LOZENGE, PUMICE, MOONSTONE_LOZENGE, MOONSTONE_LOZENGE, 0}},
	{"flower", "Flower", flowerBody, flowerInk, {CLAY, PUMICE, SAND, CLAY, 0}},
	{"clover", "Four-leaf clover", cloverBody, nullptr, {SPRING_MEADOW, PUMICE, LUSH_GRASS, SPRING_MEADOW, 0, LUSH_GRASS}},
	{"teardrop", "Teardrop", teardropBody, nullptr, {GLACIER_ICE, PUMICE, GLACIER_ICE, GLACIER_ICE, 0}},
	{"cloud", "Cloud", cloudBody, nullptr, {MOONSTONE_LOZENGE, PUMICE, MOONSTONE_LOZENGE, MOONSTONE_LOZENGE, 0}},
	{"gem", "Gem", gemBody, gemInk, {GLACIER_ICE, RIME_ASHLAR, GLACIER_ICE, GLACIER_ICE, 0}},
	{"apple", "Apple", appleBody, nullptr, {LATERITE, MUD, SPRING_MEADOW, LATERITE, 0}},
	{"speech-bubble", "Speech bubble", speechBubbleBody, speechBubbleInk, {MOONSTONE_LOZENGE, PUMICE, MOONSTONE_LOZENGE, MOONSTONE_LOZENGE, 0}},
	{"shield", "Shield", shieldBody, shieldInk, {SLATE_ASHLAR, SAND, SLATE_ASHLAR, SLATE_ASHLAR, 0}},
	// Appended in revision 14; saved games store the position, so new characters go last.
	{"sun", "Sun", sunBody, nullptr, {WEATHERED_SANDSTONE, PUMICE, WEATHERED_SANDSTONE, SAND, 0.14, DRY_GRASS}},
	{"moon", "Crescent moon", moonBody, nullptr, {MOONSTONE_LOZENGE, PUMICE, MOONSTONE_LOZENGE, MOONSTONE_LOZENGE, 0}},
	{"fire", "Fire", fireBody, nullptr, {LATERITE, SAND, MOLTEN_LAVA_POOL, LATERITE, 0, DRY_GRASS}},
	{"pumpkin", "Pumpkin", pumpkinBody, nullptr, {LATERITE, PUMICE, SPRING_MEADOW, DUNE_SAND, 0.18, DRY_GRASS}},
	{"ghost", "Ghost", ghostBody, nullptr, {MOONSTONE_LOZENGE, PUMICE, MOONSTONE_LOZENGE, MOONSTONE_LOZENGE, 0}},
	{"mushroom", "Mushroom", mushroomBody, nullptr, {LATERITE, MOONSTONE_LOZENGE, PALE_SAND, LATERITE, 0}},
	{"snowman", "Snowman", snowmanBody, nullptr, {MOONSTONE_LOZENGE, PUMICE, LATERITE, MOONSTONE_LOZENGE, 0}},
	{"watermelon", "Watermelon", watermelonBody, nullptr, {LATERITE, PUMICE, SPRING_MEADOW, LATERITE, 0}},
};
} // namespace

GlyphCanvas::GlyphCanvas(const Torus &torus, double r)
	: t(torus), cx(torus.w / 2.0), cy(torus.h / 2.0), radius(r), body(torus.size(), 0),
	  ink(torus.size(), 0), accent(torus.size(), 0)
{
}
void GlyphCanvas::fill(std::vector<unsigned char> &mask,
					   const std::function<bool(double, double)> &inside)
{
	for (int i = 0; i < t.size(); ++i)
		if (inside((t.remainderX(i) - cx) / radius, (i / t.w - cy) / radius))
			mask[i] = 1;
}
void GlyphCanvas::polygon(std::vector<unsigned char> &mask,
						  const std::vector<std::pair<double, double>> &points)
{
	std::vector<SubtilePoint> outline;
	for (const auto &[x, y] : points)
		outline.push_back({std::llround((cx + x * radius) * kSubtile),
						   std::llround((cy + y * radius) * kSubtile)});
	fillPolygon(mask, t, outline);
}
void GlyphCanvas::stroke(std::vector<unsigned char> &mask, std::vector<StrokePoint> path)
{
	for (auto &p : path)
	{
		p.x = cx + p.x * radius;
		p.y = cy + p.y * radius;
		p.halfWidth *= radius;
	}
	strokePath(mask, t, path);
}
void GlyphCanvas::oval(std::vector<unsigned char> &mask, double x, double y, double rx, double ry)
{
	for (int i = 0; i < t.size(); ++i)
	{
		const double dx = ((t.remainderX(i) - cx) / radius - x) / rx,
					 dy = ((i / t.w - cy) / radius - y) / ry;
		if (dx * dx + dy * dy <= 1)
			mask[i] = 1;
	}
}
void GlyphCanvas::eyes()
{
	oval(ink, -0.34, -0.28, 0.095, 0.14);
	oval(ink, 0.34, -0.28, 0.095, 0.14);
}
void GlyphCanvas::mouth(bool frown, double lift)
{
	std::vector<StrokePoint> path;
	for (int j = 0; j <= 32; ++j)
	{
		const double x = -0.49 + 0.98 * j / 32;
		path.push_back({x, (frown ? 0.23 + 0.85 * x * x : 0.52 - 0.85 * x * x) - lift, 0.05});
	}
	stroke(ink, path);
}
void GlyphCanvas::disc()
{
	for (int i = 0; i < t.size(); ++i)
		body[i] = std::hypot(t.remainderX(i) - cx, i / t.w - cy) <= radius;
}

int glyphCount()
{
	return int(sizeof(kGlyphs) / sizeof(kGlyphs[0]));
}
const Glyph &glyph(int character)
{
	return kGlyphs[character];
}
std::vector<GlyphLayer> glyphLayers(const Torus &t, int character, double radius)
{
	GlyphCanvas c(t, radius);
	const Glyph &g = glyph(character);
	if (g.drawBody)
		g.drawBody(c);
	else
		c.disc();
	if (g.drawFeatures)
		g.drawFeatures(c);
	// The rim is the body within its width of the body's edge, by straight-line distance, so a
	// disc's band is round inside as well as out.
	std::vector<unsigned char> outside(t.size());
	for (int i = 0; i < t.size(); ++i)
		outside[i] = !c.body[i];
	const double width = g.palette.rimWidth * radius;
	const auto toEdge = width > 0 ? distanceSquaredTo(t, outside) : std::vector<std::int64_t>();
	std::vector<GlyphLayer> layers(t.size(), GlyphLayer::None);
	for (int i = 0; i < t.size(); ++i)
		layers[i] = c.ink[i]                                              ? GlyphLayer::Ink
					: c.accent[i]                                         ? GlyphLayer::Accent
					: !c.body[i]                                          ? GlyphLayer::None
					: width > 0 && double(toEdge[i]) <= width * width     ? GlyphLayer::Rim
																		  : GlyphLayer::Body;
	return layers;
}

std::vector<unsigned char> glyphBody(const Torus &t, int character, double radius)
{
	GlyphCanvas c(t, radius);
	if (glyph(character).drawBody)
		glyph(character).drawBody(c);
	else
		c.disc();
	return c.body;
}

bool paletteIsOneLookPerGroup(const Palette &p)
{
	const TerrainType looks[] = {p.body, p.ink, p.accent, p.rim};
	for (TerrainType a : looks)
		for (TerrainType b : looks)
			if (a != b && terrainGroup(a) == terrainGroup(b))
				return false;
	return true;
}
} // namespace MapGeneration::Emoji
