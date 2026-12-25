// SPDX-License-Identifier: GPL-3.0-or-later
#include "EmojiGlyphs.h"
#include "Geometry.h"
#include "Morphology.h"
#include <algorithm>
#include <cmath>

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
	c.stroke(c.body, {{0, 0.42, 0.09}, {0.10, 0.72, 0.08}, {0.26, 0.94, 0.07}});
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
			   // The leaf is an ellipse tilted up and away from the stem.
			   const double cs = std::cos(-0.44), s = std::sin(-0.44), lu = u - 0.30, lv = v + 0.68;
			   const double along = (lu * cs + lv * s) / 0.25, across = (-lu * s + lv * cs) / 0.11;
			   return inDisc(u, v, -0.33, 0.10, 0.60) || inDisc(u, v, 0.33, 0.10, 0.60) ||
					  along * along + across * across <= 1;
		   });
	c.stroke(c.body, {{0, -0.32, 0.06}, {0.06, -0.80, 0.05}});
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
	c.oval(-0.34, -0.28, 0.095, 0.14);
	c.stroke(c.ink, {{0.20, -0.23, 0.045}, {0.34, -0.31, 0.045}, {0.48, -0.23, 0.045}});
	c.mouth(false);
}
void surprisedInk(GlyphCanvas &c)
{
	c.eyes();
	c.oval(0, 0.37, 0.15, 0.21);
}
void heartEyesInk(GlyphCanvas &c)
{
	for (double x : {-0.36, 0.36})
	{
		c.oval(x - 0.08, -0.29, 0.12, 0.13);
		c.oval(x + 0.08, -0.29, 0.12, 0.13);
		c.stroke(c.ink, {{x - 0.14, -0.27, 0.08}, {x, -0.08, 0.06}, {x + 0.14, -0.27, 0.08}});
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
	c.oval(0, 0.45, 0.09, 0.07);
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
	c.oval(0.08, 0.42, 0.08, 0.11);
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
	c.oval(0.12, 0.42, 0.09, 0.08);
}
void skullInk(GlyphCanvas &c)
{
	c.oval(-0.33, -0.15, 0.19, 0.21);
	c.oval(0.33, -0.15, 0.19, 0.21);
	c.polygon(c.ink, {{0, 0.12}, {0.09, 0.30}, {-0.09, 0.30}});
	c.stroke(c.ink, {{-0.36, 0.58, 0.035}, {0.36, 0.58, 0.035}});
	for (double x : {-0.24, -0.08, 0.08, 0.24})
		c.stroke(c.ink, {{x, 0.48, 0.035}, {x, 0.70, 0.035}});
}
void flowerInk(GlyphCanvas &c)
{
	c.oval(0, 0, 0.20, 0.20);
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
		c.oval(x, -0.15, 0.12, 0.12);
}
void shieldInk(GlyphCanvas &c)
{
	c.stroke(c.ink, {{0, -0.62, 0.07}, {0, 0.50, 0.07}});
	c.stroke(c.ink, {{-0.50, -0.28, 0.07}, {0.50, -0.28, 0.07}});
}

constexpr Glyph kGlyphs[] = {
	{"smile", "Smiley", nullptr, smileInk},
	{"sad", "Sad face", nullptr, sadInk},
	{"wink", "Winking face", nullptr, winkInk},
	{"surprised", "Surprised face", nullptr, surprisedInk},
	{"heart-eyes", "Heart eyes", nullptr, heartEyesInk},
	{"sunglasses", "Sunglasses", nullptr, sunglassesInk},
	{"heart", "Heart", heartBody, nullptr},
	{"star", "Star", starBody, nullptr},
	{"neutral", "Neutral face", nullptr, neutralInk},
	{"sleeping", "Sleeping face", nullptr, sleepingInk},
	{"grin", "Grinning face", nullptr, grinInk},
	{"kissing", "Kissing face", nullptr, kissingInk},
	{"angry", "Angry face", nullptr, angryInk},
	{"tongue-out", "Tongue out", nullptr, tongueOutInk},
	{"skull", "Skull", skullBody, skullInk},
	{"flower", "Flower", flowerBody, flowerInk},
	{"clover", "Four-leaf clover", cloverBody, nullptr},
	{"teardrop", "Teardrop", teardropBody, nullptr},
	{"cloud", "Cloud", cloudBody, nullptr},
	{"gem", "Gem", gemBody, gemInk},
	{"apple", "Apple", appleBody, nullptr},
	{"speech-bubble", "Speech bubble", speechBubbleBody, speechBubbleInk},
	{"shield", "Shield", shieldBody, shieldInk},
};
} // namespace

GlyphCanvas::GlyphCanvas(const Torus &torus, double r)
	: t(torus), cx(torus.w / 2.0), cy(torus.h / 2.0), radius(r), body(torus.size(), 0),
	  ink(torus.size(), 0)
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
void GlyphCanvas::oval(double x, double y, double rx, double ry)
{
	for (int i = 0; i < t.size(); ++i)
	{
		const double dx = ((t.remainderX(i) - cx) / radius - x) / rx,
					 dy = ((i / t.w - cy) / radius - y) / ry;
		if (dx * dx + dy * dy <= 1)
			ink[i] = 1;
	}
}
void GlyphCanvas::eyes()
{
	oval(-0.34, -0.28, 0.095, 0.14);
	oval(0.34, -0.28, 0.095, 0.14);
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
std::vector<unsigned char> glyphMask(const Torus &t, int character, bool outline, double radius,
									 double thickness)
{
	GlyphCanvas c(t, radius);
	const Glyph &g = glyph(character);
	if (g.drawBody)
		g.drawBody(c);
	else
		c.disc();
	if (outline)
	{
		const auto inside = erode(t, c.body, int(std::ceil(thickness)));
		for (int i = 0; i < t.size(); ++i)
			c.body[i] = c.body[i] && !inside[i];
	}
	if (g.drawInk)
		g.drawInk(c);
	// Features are negative space in a filled shape, and ink in an outlined one.
	for (int i = 0; i < t.size(); ++i)
		c.body[i] = outline ? (c.body[i] || c.ink[i]) : (c.body[i] && !c.ink[i]);
	return c.body;
}
} // namespace MapGeneration::Emoji
