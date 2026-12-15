#pragma once
#include "view.h"

namespace recap::ring {
// Native HD coordinates. Even tile origins also align the half-resolution
// sprites with the bezel at 1080p. The same angular bins drive hit testing.
constexpr int Diameter = 256, Tile = 80;
enum class Layer { Face, Shade, Focus, Divider, Bezel };
struct Axis {
	double x, y;
	int left, top;
};
inline Axis Direction(int step) {
	const auto angle = (step + .5) * view::Tau / view::RingSteps;
	const double x = std::sin(angle), y = -std::cos(angle);
	return {x, y, 2 * int(std::round(47 * x)) - Tile / 2, 2 * int(std::round(47 * y)) - Tile / 2};
}
inline double Coverage(double distance, double pixel) {
	return std::clamp(.5 + distance / pixel, 0., 1.);
}
inline uint32_t Pixel(Layer layer, const Axis &axis, double x, double y, double pixel) {
	const double radius = std::hypot(x, y);
	if (radius < 58 || radius > 128) return 0;
	const double edge = std::min(radius - 64., 122. - radius);
	const double light = .5 - (.45 * y + .2 * x) / radius;
	auto rgba = [](double r, double g, double b, double alpha) {
		return uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | (uint32_t(255 * alpha + .5) << 24);
	};
	if (layer == Layer::Bezel) {
		const auto trim = Coverage(1.4 - std::abs(edge), pixel);
		const auto v = (101 + 93 * light) * trim;
		return rgba(9 + v, 8 + .86 * v, 7 + .63 * v, Coverage(4.4 - std::abs(edge), pixel));
	}
	// The opaque lip covers the ends of the strips. Overlap neighboring
	// tiles within each sector to avoid hairline seams after filtering.
	if (edge < 0) return 0;
	const auto v = 39 + 40 * light + .55 * std::min(edge, 19.);
	if (layer == Layer::Face) return rgba(v, v - 2, v - 5, 1);
	const double along = x * axis.x + y * axis.y, across = y * axis.x - x * axis.y;
	static const double slope = std::tan(view::Tau / (2 * view::RingSteps));
	const double half = along * slope;
	if (layer == Layer::Divider)
		return rgba(10, 8, 6, Coverage(1.8 - std::abs(across + half), pixel));
	const auto alpha = Coverage(half + 1.4 - std::abs(across), pixel);
	if (layer == Layer::Shade) return rgba(v + 21, v + 17, v + 11, alpha);
	return rgba(157 + v, 115 + v, 44 + .93 * v, alpha);
}
// D2R SpA1 v31 RGBA strip, matching the toolkit's write_sprite format.
// Only immutable geometry is registered. No player data enters the sprites.
inline std::vector<uint32_t> Sprite(Layer layer, int scale) {
	const bool whole = layer == Layer::Face || layer == Layer::Bezel;
	const int count = whole ? 1 : view::RingSteps;
	const int side = (whole ? Diameter : Tile) / scale;
	const uint32_t width = side * count, height = side;
	std::vector<uint32_t> data{0x31617053, 31u | (height << 16), width, height, 0, uint32_t(count), 0, 0, width * height * 4, 4};
	const auto header = data.size();
	data.resize(header + width * height);
	for (int step = 0; step < count; ++step) {
		const auto axis = Direction(step);
		const auto left = whole ? -Diameter / 2 : axis.left;
		const auto top = whole ? -Diameter / 2 : axis.top;
		for (int y = 0; y < side; ++y)
			for (int x = 0; x < side; ++x)
				data[header + y * width + step * side + x] =
				    Pixel(layer, axis, left + (x + .5) * scale, top + (y + .5) * scale, scale);
	}
	return data;
}
} // namespace recap::ring
