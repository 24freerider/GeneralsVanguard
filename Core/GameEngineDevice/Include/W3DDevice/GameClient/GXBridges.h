// Zero Hour Earth: the optional bridge section of a streamed chunk (worldserver/bridges.py).
#pragma once

#include <cstddef>
#include <memory>
#include <vector>

namespace GXBridges
{
	using Id = unsigned long long;
	enum Style : unsigned { Road, Foot, Rail, SNP, Motorway, Ramp, Overpass };
	struct Sample { float x, y, z, floor; unsigned support; float distance = 0; unsigned openings = 0; };
	struct Body {
		Id id;
		float width, upm;
		unsigned style;
		std::vector<Sample> axis;
	};
	struct Link { unsigned road; Id id; };
	struct Chunk {
		std::vector<Link> links;
		std::vector<std::shared_ptr<const Body>> bodies;
	};
	// Network thread. A broken or missing optional section leaves the old bridges intact.
	bool read(const unsigned char *data, size_t size, unsigned roads, Chunk &result);
	// Retain the deck's crests even along a perfectly straight XY ribbon.
	void keepProfile(const std::vector<int> &ids, const std::vector<float> &x, const std::vector<float> &y,
		const std::vector<float> &z, std::vector<char> &keep);

	// The same immutable axis can serve several straight pathfinder spans.
	struct Placement {
		std::shared_ptr<const Body> body;
		float ox = 0, oy = 0;
		unsigned surface = 0; // road flags 2: TwoLane, 4: TwoLaneDarkDotted
		float scale = 0, fraction = 0;
	};
	struct Vertex { float x, y, z; unsigned colour; float u = 0, v = 0; };
	struct Mesh {
		Id id = 0;
		std::vector<Vertex> vertices; // four per quad, shared by its two triangles
		size_t asphalt = 0; // final contiguous set of vertices using the road texture
	};
	// Built only when a slot changes, never during the draw pass.
	Mesh build(const Placement &place, float x0, float y0, float z0, float x1, float y1, float z1,
		size_t maxVertices);
}
