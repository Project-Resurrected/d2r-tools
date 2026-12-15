#pragma once
#include "telemetry.h"
#include <cmath>

namespace recap::glyph {
// Draw original reliefs in native HD units. The negative spaces are wide
// enough to survive the low-resolution texture and fractional UI scaling.
constexpr int Side = 72;
struct Point {
	double x, y;
};
inline double Shape(double x, double y, std::initializer_list<Point> contour) {
	bool inside = false;
	double nearest = 1e6;
	Point a = *(contour.end() - 1);
	for (const auto b : contour) {
		const double dx = b.x - a.x, dy = b.y - a.y;
		const double t = std::clamp(((x - a.x) * dx + (y - a.y) * dy) / (dx * dx + dy * dy), 0., 1.);
		const double u = x - a.x - t * dx, v = y - a.y - t * dy;
		nearest = std::min(nearest, u * u + v * v);
		if ((a.y > y) != (b.y > y) && x < a.x + dx * (y - a.y) / dy)
			inside = !inside;
		a = b;
	}
	return (inside ? 1 : -1) * std::sqrt(nearest);
}
inline double Relief(Element kind, double x, double y) {
	switch (kind) {
	case Element::Physical: {
		// Four knuckles, folded thumb, and the flared cuff of a gauntlet.
		double d = Shape(x, y, {{25, 44}, {37, 39}, {39, 29}, {50, 33}, {59, 30}, {55, 43}, {48, 51}, {24, 51}});
		for (int i = 0; i < 4; ++i) {
			const double u = x - 12 * i, v = y - (i == 1 ? 0 : i == 2 ? 2 : 6);
			d = std::max(d, Shape(u, v, {{10, 11}, {17, 9}, {20, 12}, {20, 24}, {17, 27}, {10, 25}}));
		}
		d = std::max(d, Shape(x, y, {{8, 32}, {14, 27}, {34, 32}, {34, 36}, {29, 39}, {21, 37}, {22, 48}, {14, 45}, {9, 40}}));
		return std::max(d, Shape(x, y, {{21, 54}, {50, 53}, {53, 62}, {19, 63}}));
	}
	case Element::Fire:
		return Shape(x, y,
		             {{28, 4},  {42, 14}, {48, 25}, {48, 33}, {55, 21}, {61, 37}, {59, 48}, {52, 58}, {40, 64}, {46, 52}, {44, 43},
		              {37, 35}, {36, 45}, {29, 52}, {31, 64}, {19, 57}, {12, 47}, {11, 35}, {20, 21}, {21, 33}, {29, 24}, {32, 15}});
	case Element::Cold: {
		const double r = std::hypot(x - 36, y - 36);
		const double angle = std::abs(std::remainder(std::atan2(x - 36, 36 - y), 3.141592653589793 / 3));
		const double u = r * std::sin(angle), v = r * std::cos(angle);
		return std::max(7 - r, Shape(u, v, {{-4, 4}, {3.5, 4}, {3.5, 14}, {11, 20}, {11, 26}, {3, 21}, {3, 29}, {0, 32}, {-4, 29}}));
	}
	case Element::Lightning:
		return Shape(x, y, {{35, 5}, {59, 5}, {39, 29}, {55, 27}, {15, 68}, {29, 40}, {13, 43}});
	case Element::Poison: {
		const double u = std::abs(x - 36);
		const double bone = Shape(u, y,
		                          {{-5, 8},
		                           {9, 9},
		                           {19, 14},
		                           {25, 24},
		                           {25, 34},
		                           {21, 40},
		                           {22, 46},
		                           {14, 49},
		                           {12, 60},
		                           {8, 61},
		                           {7, 53},
		                           {5, 62},
		                           {1, 62},
		                           {0, 54},
		                           {-5, 61}});
		const double eye = Shape(u, y, {{5, 32}, {19, 26}, {18, 35}, {14, 40}, {8, 40}, {5, 37}});
		return std::min({bone, -eye, std::hypot(u, y - 46) - 4});
	}
	case Element::Magic: {
		const double u = std::abs(x - 36), v = std::abs(y - 36);
		const double a = std::max(u, v), b = std::min(u, v);
		const double rays = Shape(a, b, {{0, -3}, {32, -3}, {32, 0}, {15, 6}, {21, 21}, {6, 15}, {0, 32}});
		return std::max(4 - std::hypot(u, v), std::min(rays, (a + b - 12) * .707));
	}
	default:
		return -64;
	}
}
// Light catches the upper left bevel and falls into a dark cut below each
// stroke. Bake once during panel registration, never on a UI frame.
inline std::vector<uint32_t> Sprite(Element kind, int scale) {
	constexpr double metal[][3]{{215, 190, 151}, {250, 111, 49}, {246, 204, 84}, {103, 200, 231}, {153, 194, 83}, {189, 143, 220}};
	const auto &tint = metal[size_t(kind)];
	const uint32_t side = Side / scale;
	std::vector<uint32_t> data{0x31417053, 31u | (side << 16), side, side, 0, 1, 0, 0, side * side * 4, 4};
	data.reserve(10 + side * side);
	for (uint32_t j = 0; j < side; ++j)
		for (uint32_t i = 0; i < side; ++i) {
			const double x = (i + .5) * scale, y = (j + .5) * scale;
			const double d = Relief(kind, x, y);
			const double edge = std::clamp(.5 + d / scale, 0., 1.);
			const double bevel = std::clamp(1. - d / 4., 0., 1.);
			const double slope = std::clamp((d - Relief(kind, x - 1., y - 1.6)) / 1.85, -1., 1.);
			const double grain = double((i * 37u + j * 51u + i * j * 17u) % 17) / 170.;
			const double light = .98 - .36 * y / Side + grain + bevel * slope * .74;
			auto channel = [&](double base) {
				const auto value = base * light + std::max(0., slope) * bevel * (255 - base) * .68;
				return uint32_t(std::clamp(14 + (value - 14) * edge, 0., 255.));
			};
			const auto alpha = uint32_t(255 * std::clamp(.5 + (d + 1.7) / scale, 0., 1.));
			data.push_back(channel(tint[0]) | (channel(tint[1]) << 8) | (channel(tint[2]) << 16) | (alpha << 24));
		}
	return data;
}
} // namespace recap::glyph
