// Zero Hour Earth: custom girder bridges. No renderer or platform dependencies here.
#include "W3DDevice/GameClient/GXBridges.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace GXBridges
{
namespace
{
enum { NoSupport, Pier, Abutment };

template<typename T> T take(const unsigned char *&p)
{
	T value;
	std::memcpy(&value, p, sizeof(value));
	p += sizeof(value);
	return value;
}

struct Section
{
	float x, y, z, nx, ny, distance = 0;
	unsigned openings = 0;
	Vertex at(float side, float high, unsigned colour) const
	{
		return {x + side * nx, y + side * ny, z + high, colour | 0xff000000u};
	}
};

struct Builder
{
	Mesh mesh;
	std::vector<Vertex> road;
	const Placement &place;
	const Body &body;
	float u, half, depth;
	size_t limit;

	Builder(const Placement &p, size_t maxVertices) :
		place(p), body(*p.body), u(body.upm), half(body.width * .5f),
		depth(body.style == Foot ? .36f * u : body.style == SNP ? 2.4f * u :
			(std::min)(1.55f * u, .52f * u + .08f * half)), limit(maxVertices)
	{
		mesh.id = body.id;
	}

	void pavement(const Section &a, const Section &b, float left, float right)
	{
		// Same straight strip in Roads.ini as W3DRoadBuffer::preloadRoadSegment.
		// Distance along the body keeps dashes continuous across span boundaries.
		auto point = [&](const Section &s, float side, float sign) {
			Vertex v = s.at(side, 0, 0xffffff);
			v.u = s.distance / (4.f * place.scale);
			v.v = 85.f / 512.f + sign * place.fraction * .125f;
			road.push_back(v);
		};
		point(a, left, 1); point(a, right, -1);
		point(b, right, -1); point(b, left, 1);
	}

	void strip(const Section &a, const Section &b, float l, float h, float r, float k, unsigned colour)
	{
		if (mesh.vertices.size() > limit) return;
		mesh.vertices.push_back(a.at(l, h, colour));
		mesh.vertices.push_back(a.at(r, k, colour));
		mesh.vertices.push_back(b.at(r, k, colour));
		mesh.vertices.push_back(b.at(l, h, colour));
	}

	void support(Section c, const Sample &p)
	{
		const bool end = p.support == Abutment;
		const float w = half * (end ? .96f : .41f), top = -depth + .04f * u;
		const float bottom = (std::min)(p.floor - c.z, top - .8f * u);
		auto block = [&](float side, float radius, float thick, float low, float high) {
			Section a = c, b = c;
			a.x -= thick * c.ny; a.y += thick * c.nx;
			b.x += thick * c.ny; b.y -= thick * c.nx;
			float l = side - radius, r = side + radius;
			strip(a, b, l, low, l, high, 0x777d7e);
			strip(a, b, r, low, r, high, 0x969b98);
			strip(a, b, l, high, r, high, 0xadb1ab);
			for (Section s : {a, b}) {
				float x = s.nx, y = s.ny;
				Section t = s;
				s.x += l * x; s.y += l * y; t.x += r * x; t.y += r * y;
				strip(s, t, 0, low, 0, high, 0x858985);
			}
		};
		if (end) {
			block(0, w, .72f * u, bottom, top);
		} else if (body.style >= Motorway) {
			// A flared concrete hammerhead below the box girder. Keep the
			// column within the road-free corridor chosen by the server.
			const float cap = top - .38f * u;
			const float knee = (std::max)(bottom, cap - 1.15f * u);
			const float shaft = (std::min)(half * .32f, 1.35f * u);
			const float head = half * .76f;
			block(0, head, .97f * u, cap, top);
			block(0, shaft, .73f * u, bottom, knee);
			Section a = c, b = c;
			a.x -= .73f * u * c.ny; a.y += .73f * u * c.nx;
			b.x += .73f * u * c.ny; b.y -= .73f * u * c.nx;
			for (float sign : {-1.f, 1.f})
				strip(a, b, sign * shaft, knee, sign * head, cap, 0x7d8485);
			for (const Section &s : {a, b}) {
				mesh.vertices.push_back(s.at(-shaft, knee, 0x979994));
				mesh.vertices.push_back(s.at( shaft, knee, 0x979994));
				mesh.vertices.push_back(s.at( head, cap, 0xa2a39b));
				mesh.vertices.push_back(s.at(-head, cap, 0xa2a39b));
			}
		} else {
			const float cap = top - .65f * u;
			block(0, half * .8f, 1.15f * u, cap, top);
			if (half > 4 * u) {
				for (float sign : {-1.f, 1.f}) block(sign * w, .88f * u, .85f * u, bottom, cap);
			} else block(0, w, .68f * u, bottom, cap);
		}
	}

	void deck(const Section &a, const Section &b, bool detail)
	{
		const bool snp = body.style == SNP, rail = body.style == Rail;
		const bool flyover = body.style >= Motorway;
		const float lip = (std::min)(half * .14f, .52f * u);
		const float edge = half - lip;
		const float web = half * (snp ? .68f : flyover ? .66f : .86f);
		const bool textured = place.scale > 0 && place.fraction > 0 && !rail && body.style != Foot;
		const float bed = textured ? -.035f * u : 0.f;
		strip(a, b, -half, bed, half, bed, rail ? 0x655d55 : body.style == Foot ? 0x96928a : 0x50555a);
		if (textured) {
			if (snp) {
				pavement(a, b, -edge, -.51f * u);
				pavement(a, b, .51f * u, edge);
			} else pavement(a, b, -edge, edge);
		}
		strip(a, b, -web, -depth, web, -depth, 0x373f46);
		for (float sign : {-1.f, 1.f}) {
			const float h = sign * half, e = sign * edge, w = sign * web;
			strip(a, b, h, 0, h, -.26f * u, 0xa2a9ac);
			if (flyover) {
				// Cantilever, sloping web, barrier with a battered inner face and a pale edge stripe.
				strip(a, b, h, -.26f * u, w * 1.13f, -.36f * u, 0x646d70);
				strip(a, b, w * 1.13f, -.36f * u, w, -depth, 0x8c9393);
				if ((a.openings | b.openings) & (sign > 0 ? 1u : 2u)) continue;
				strip(a, b, h, 0, h, .91f * u, 0x979f9f);
				strip(a, b, h, .91f * u, h - sign * .21f * u, .91f * u, 0xc3c6c1);
				strip(a, b, h - sign * .21f * u, .91f * u, e, 0, 0x888d89);
				const float border = e - sign * (body.style == Motorway ? .78f : .32f) * u;
				if (!textured) strip(a, b, border, .024f * u, border - sign * .15f * u, .024f * u, 0xe9e9de);
				if (detail) {
					strip(a, b, h + sign * .02f * u, .64f * u, h + sign * .02f * u, .76f * u, 0x5c696f);
					strip(a, b, w, -depth, w * .88f, -depth - .08f * u, 0x596265);
				}
				continue;
			}
			if (snp) {
				strip(a, b, h, -.26f * u, w, -.40f * u, 0x525e64);
				strip(a, b, w, -.40f * u, w, -depth, 0x667882);
			} else strip(a, b, h, -.26f * u, w, -depth, 0x626e76);
			strip(a, b, h, .16f * u, e, .16f * u, 0xb0b3b0);
			strip(a, b, e, 0, e, .16f * u, 0x787c7e);
			strip(a, b, h, 0, h, .16f * u, 0x818b93);
			strip(a, b, h, .91f * u, h, 1.08f * u, 0xc3cacf);
			strip(a, b, h, 1.08f * u, h - sign * .14f * u, 1.08f * u, 0xe0e2e0);
			if (detail) strip(a, b, h, .52f * u, h, .60f * u, 0x8c979e);
			if (rail) {
				const float track = sign * .72f * u;
				strip(a, b, track, .055f * u, track + sign * .14f * u, .055f * u, 0xc5c5bd);
			} else if (!textured && body.style != Foot && half > 2.4f * u) {
				strip(a, b, e * .92f, .026f * u, e * .92f - sign * .13f * u, .026f * u, 0xd5d4c9);
			}
			if (snp) {
				// Lower pedestrian galleries outside the steel box. The existing UFO provides all stays.
				strip(a, b, w, -depth, h, -depth, 0x92999b);
				strip(a, b, h, -depth, h, -depth - .21f * u, 0xc2c9c9);
				strip(a, b, h, -depth + .85f * u, h, -depth + 1.f * u, 0xaab5bb);
				strip(a, b, sign * .51f * u, .45f * u, sign * .51f * u, 0, 0x929694);
			}
		}
		if (snp) strip(a, b, -.51f * u, .45f * u, .51f * u, .45f * u, 0xb7bbb9);
		else if (!textured && body.style == Road && half > 2.8f * u)
			strip(a, b, -.075f * u, .03f * u, .075f * u, .03f * u, 0xe1ddbd);

		if (!detail) return;
		const float len = std::hypot(b.x - a.x, b.y - a.y);
		auto between = [&](float t) -> Section {
			return {a.x + t * (b.x - a.x), a.y + t * (b.y - a.y), a.z + t * (b.z - a.z),
				a.nx + t * (b.nx - a.nx), a.ny + t * (b.ny - a.ny)};
		};
		if (!(len > .01f && len < 10000 * u)) return;
		if (flyover) {
			if (textured) return;
			// Use station along the whole deck so dashes do not restart at a curve or chunk edge.
			const int lanes = body.style == Ramp ? 1 : body.style == Motorway && half >= 6.7f * u ? 3 : 2;
			const float start = (std::min)(a.distance, b.distance), end = (std::max)(a.distance, b.distance);
			const float period = 9.f * u;
			if (end - start < .01f || end - start > 10000 * u) return;
			for (int lane = 1; lane < lanes; ++lane) {
				const float side = (2.f * lane / lanes - 1.f) * (half - 1.3f * u);
				const float base = std::floor(start / period) * period;
				for (int k = 0; k <= int((end - base) / period) && mesh.vertices.size() <= limit; ++k) {
					const float s = base + k * period;
					const float l = (std::max)(start, s), r = (std::min)(end, s + 3.f * u);
					if (r <= l) continue;
					const float inv = 1.f / (b.distance - a.distance);
					strip(between((l - a.distance) * inv), between((r - a.distance) * inv),
						side - .075f * u, .025f * u, side + .075f * u, .025f * u, 0xe6e5dc);
				}
			}
			return;
		}
		const int posts = int(len / (4 * u)) + 1;
		for (int i = 0; i < posts && mesh.vertices.size() <= limit; ++i) {
			const float t = float(i) / posts;
			const Section l = between(t), r = between((std::min)(1.f, t + .13f * u / len));
			for (float sign : {-1.f, 1.f}) {
				const float h = half * sign;
				strip(l, r, h, snp ? -depth : .16f * u, h, 1.f * u, 0x828f98);
				if (!textured && (i % 3) == 0 && half > 6 * u && (snp || body.style == Road))
					strip(l, between((std::min)(1.f, t + 3.f * u / len)), h * .49f, .026f * u,
						h * .49f + sign * .13f * u, .026f * u, 0xd4d3c8);
			}
		}
	}
};
} // namespace

bool read(const unsigned char *data, size_t size, unsigned roads, Chunk &result)
{
	static_assert(sizeof(Id) == 8 && sizeof(float) == 4 && sizeof(unsigned) == 4, "BRG1 wire types");
	if (!data || size < 12 || std::memcmp(data, "BRG1", 4)) return false;
	const auto *p = data + 4, *end = data + size;
	const unsigned links = take<unsigned>(p), count = take<unsigned>(p);
	if (links > roads || count > 20000 || links > (size - 12) / 12) return false;
	Chunk out;
	for (unsigned i = 0; i < links; ++i) {
		const unsigned road = take<unsigned>(p);
		const Id id = take<Id>(p);
		if (!id || road >= roads || (i && road <= out.links.back().road)) return false;
		out.links.push_back({road, id});
	}
	for (unsigned i = 0; i < count; ++i) {
		if (end - p < 24) return false;
		auto b = std::make_shared<Body>();
		b->id = take<Id>(p);
		b->width = take<float>(p);
		b->upm = take<float>(p);
		b->style = take<unsigned>(p);
		const unsigned n = take<unsigned>(p);
		if (!b->id || !(b->width > 0 && b->width < 10000 && b->upm > 0 && b->upm < 1000)
			|| b->style > Overpass || n < 2 || n > 100000 || size_t(end - p) < n * 20u) return false;
		b->axis.reserve(n);
		for (unsigned k = 0; k < n; ++k) {
			Sample s = {take<float>(p), take<float>(p), take<float>(p), take<float>(p), take<unsigned>(p)};
			s.openings = s.support >> 2;
			s.support &= 3;
			if (!(std::abs(s.x) < 1e6f && std::abs(s.y) < 1e6f && std::abs(s.z) < 1e6f &&
				std::abs(s.floor) < 1e6f) || s.support > Abutment || s.openings > 3) return false;
			if (k) {
				const auto &prev = b->axis.back();
				s.distance = prev.distance + std::hypot(s.x - prev.x, s.y - prev.y);
			}
			b->axis.push_back(s);
		}
		out.bodies.push_back(b);
	}
	if (p != end) return false;
	result = std::move(out);
	return true;
}

void keepProfile(const std::vector<int> &ids, const std::vector<float> &x, const std::vector<float> &y,
	const std::vector<float> &z, std::vector<char> &keep)
{
	// Iterative chord reduction for the network thread. Only test intermediate
	// elevations between already pinned bends and junctions.
	for (int a = 0, n = int(ids.size()); a + 1 < n; ) {
		int b = a + 1;
		while (b + 1 < n && !keep[b]) ++b;
		const int i = ids[a], j = ids[b];
		const float dx = x[j] - x[i], dy = y[j] - y[i];
		const float d2 = dx*dx + dy*dy;
		float error = .55f;
		int at = -1;
		for (int k = a + 1; k < b && d2 > 1; ++k) {
			const int m = ids[k];
			const float t = ((x[m] - x[i])*dx + (y[m] - y[i])*dy) / d2;
			const float dz = std::abs(z[m] - z[i] - (z[j] - z[i])*t);
			if (dz > error) { error = dz; at = k; }
		}
		if (at >= 0) keep[at] = 1;
		else a = b;
	}
}

Mesh build(const Placement &place, float x0, float y0, float z0, float x1, float y1, float z1, size_t maxVertices)
{
	if (!place.body) return {};
	const auto &body = *place.body;
	const auto &p = body.axis;
	const float dx = x1 - x0, dy = y1 - y0, d2 = dx * dx + dy * dy;
	if (!(d2 > 1) || p.size() < 2) return {};
	auto closest = [&](float x, float y) {
		int best = -1;
		float dist = 36.f;
		for (int i = 0; i < int(p.size()); ++i) {
			const float ex = p[i].x + place.ox - x, ey = p[i].y + place.oy - y;
			const float d = ex * ex + ey * ey;
			if (d < dist) { best = i; dist = d; }
		}
		return best;
	};
	const int first = closest(x0, y0), last = closest(x1, y1);
	if (first < 0 || last < 0 || first == last) return {};
	const int step = last > first ? 1 : -1;
	auto section = [&](int i) -> Section {
		const Sample &a = p[i > 0 ? i - 1 : i], &b = p[i + 1 < int(p.size()) ? i + 1 : i];
		const float tx = (b.x - a.x) * step, ty = (b.y - a.y) * step;
		const float len = std::hypot(tx, ty);
		const float x = i == first ? x0 : i == last ? x1 : p[i].x + place.ox;
		const float y = i == first ? y0 : i == last ? y1 : p[i].y + place.oy;
		// Same plane as Bridge::getBridgeHeight. The axis still follows the real bends.
		const float t = ((x - x0) * dx + (y - y0) * dy) / d2;
		const unsigned edges = step > 0 ? p[i].openings : ((p[i].openings & 1u) << 1) | (p[i].openings >> 1);
		return {x, y, z0 + (z1 - z0) * t, len > .01f ? -ty / len : -dy / std::sqrt(d2),
			len > .01f ? tx / len : dx / std::sqrt(d2), p[i].distance, edges};
	};
	// Keep bends and supports. Coalesce nearly straight runs to avoid one set of faces per 1.25 m sample.
	for (int pass = 0; pass < 3; ++pass) {
		Builder m(place, maxVertices);
		Section a = section(first);
		if (p[first].support) m.support(a, p[first]);
		for (int i = first + step; ; i += step) {
			const Section b = section(i);
			if (i != last && !p[i].support && a.openings == b.openings && p[i].openings == p[i + step].openings) {
				const float offset = std::abs((b.x - a.x) * a.nx + (b.y - a.y) * a.ny);
				const float turn = std::abs(a.nx * b.ny - a.ny * b.nx);
				if (pass == 2 || (turn < .06f && offset < (pass ? .38f : .08f) * body.upm)) continue;
			}
			m.deck(a, b, pass == 0);
			if (p[i].support && (i != last || p[i].support == Abutment)) m.support(b, p[i]);
			a = b;
			if (i == last || m.mesh.vertices.size() + m.road.size() > maxVertices) break;
		}
		if (m.mesh.vertices.size() + m.road.size() <= maxVertices) {
			m.mesh.asphalt = m.road.size();
			m.mesh.vertices.insert(m.mesh.vertices.end(), m.road.begin(), m.road.end());
			return std::move(m.mesh);
		}
	}
	return {}; // never publish a partial mesh
}
} // namespace GXBridges
