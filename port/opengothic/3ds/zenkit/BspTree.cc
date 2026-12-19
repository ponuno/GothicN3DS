// Copyright © 2021-2024 GothicKit Contributors.
// SPDX-License-Identifier: MIT
#include "zenkit/world/BspTree.hh"
#include "zenkit/Stream.hh"

#include "Internal.hh"
#include "og_diag.h"
#include "og_collision.h"

#include <algorithm>
#include <utility>

namespace zenkit {
	static constexpr auto version_g1 = 0x2090000;
	[[maybe_unused]] static constexpr auto version_g2 = 0x4090000;

	enum class BspChunkType : std::uint16_t {
		HEADER = 0xC000,
		POLYGONS = 0xC010,
		TREE = 0xC040,
		OUTDOORS = 0xC050,
		LIGHT = 0xC045,
		END = 0xC0FF
	};

	static void _parse_bsp_nodes(Read* in,
	                             std::vector<BspNode>& nodes,
	                             std::vector<std::uint64_t>& indices,
	                             std::uint32_t version,
	                             std::int32_t parent_index,
	                             bool leaf = false) {
		std::uint64_t self_index = nodes.size();

		auto& node = nodes.emplace_back();
		node.parent_index = parent_index;
		node.bbox.load(in);
		node.polygon_index = in->read_uint();
		node.polygon_count = in->read_uint();

		if (leaf) {
			indices.push_back(self_index);
		} else {
			auto flags = in->read_ubyte();

			node.plane = {};
			node.plane.w = in->read_float();
			node.plane.x = in->read_float();
			node.plane.y = in->read_float();
			node.plane.z = in->read_float();

			if (version == version_g1) {
				node.lod = in->read_ubyte(); // "lod-flag"
			}

			if ((flags & 0x01) != 0) {
				node.front_index = static_cast<std::int32_t>(nodes.size());
				_parse_bsp_nodes(in,
				                 nodes,
				                 indices,
				                 version,
				                 static_cast<std::int32_t>(self_index),
				                 (flags & 0x04) != 0);
			}

			if ((flags & 0x02) != 0) {
				node.back_index = static_cast<std::int32_t>(nodes.size());
				_parse_bsp_nodes(in,
				                 nodes,
				                 indices,
				                 version,
				                 static_cast<std::int32_t>(self_index),
				                 (flags & 0x08) != 0);
			}
		}
	}

	void BspTree::load(Read* r, std::uint32_t version) {
		bool     hasPolygons = false;
		std::uint32_t polyCount = 0;
		size_t   polyOffset = 0;
#ifdef __3DS__
		this->leaf_polygon_mask.clear();
#endif
		proto::read_chunked<BspChunkType>(
		    r, "BspTree", [this, version, &hasPolygons, &polyCount, &polyOffset](Read* c, BspChunkType type) {
			ZKLOGI("BspTree", "Parsing chunk %x", static_cast<std::uint16_t>(type));
			PortEngine::ogDiag("bsp chunk %04x pos=%u", unsigned(type), unsigned(c->tell()));

			switch (type) {
			case BspChunkType::HEADER:
				// TODO(lmichaelis): Figure out what this is.
				(void) c->read_ushort();
				this->mode = static_cast<BspTreeType>(c->read_uint());
				break;
			case BspChunkType::POLYGONS: {
#ifdef __3DS__
				// Keep only the offset: a table for the Archolos mainland is
				// ~7.9 MB. The TREE chunk below re-reads it to build the mask.
				auto count = c->read_uint();
				c->seek(static_cast<ssize_t>(count) * 4, Whence::CUR);
				if (!PortEngine::skipWorldMeshForCollision()) {
					polyCount = count;
					polyOffset = c->tell() - static_cast<size_t>(count) * 4;
					hasPolygons = true;
				}
				break;
#else
				this->polygon_indices.resize(c->read_uint());

				for (uint32_t& index : this->polygon_indices) {
					index = c->read_uint();
				}
				break;
#endif
			}
			case BspChunkType::TREE: {
				uint32_t node_count = c->read_uint();
				uint32_t leaf_count = c->read_uint();

				this->nodes.reserve(node_count);
				this->leaf_node_indices.reserve(leaf_count);

				_parse_bsp_nodes(c, this->nodes, this->leaf_node_indices, version, -1, node_count == 1);
				PortEngine::ogDiag("bsp tree parsed nodes=%u leaves=%u", node_count, unsigned(this->leaf_node_indices.size()));

#ifdef __3DS__
				this->leaf_polygons.clear();
				this->leaf_polygons.shrink_to_fit();
				if (hasPolygons && !PortEngine::skipWorldMeshForCollision() && !this->leaf_node_indices.empty()) {
					std::vector<std::pair<uint32_t, uint32_t>> ranges;
					ranges.reserve(this->leaf_node_indices.size());
					for (auto idx : this->leaf_node_indices) {
						const auto& node = this->nodes[idx];
						if (node.polygon_count == 0) continue;
						ranges.emplace_back(node.polygon_index, node.polygon_index + node.polygon_count);
					}
					std::sort(ranges.begin(), ranges.end());
					std::vector<std::pair<uint32_t, uint32_t>> merged;
					merged.reserve(ranges.size());
					for (const auto& r : ranges) {
						if (!merged.empty() && r.first <= merged.back().second)
							merged.back().second = std::max(merged.back().second, r.second);
						else
							merged.push_back(r);
					}

					const size_t treePos = c->tell();
					c->seek(static_cast<ssize_t>(polyOffset), Whence::BEG);
					this->leaf_polygon_mask.clear();
					this->leaf_polygon_mask.reserve((polyCount + 7) / 8);
					size_t range = 0;
					for (uint32_t i = 0; i < polyCount; ++i) {
						const auto index = c->read_uint();
						while (range < merged.size() && merged[range].second <= i) ++range;
						if (range >= merged.size() || merged[range].first > i) continue;
						const size_t byte = index >> 3;
						if (byte >= this->leaf_polygon_mask.size()) this->leaf_polygon_mask.resize(byte + 1, 0);
						this->leaf_polygon_mask[byte] |= std::uint8_t(1u << (index & 7));
					}
					c->seek(static_cast<ssize_t>(treePos), Whence::BEG);
					PortEngine::ogDiag("bsp mask built bytes=%u ranges=%u", unsigned(this->leaf_polygon_mask.size()), unsigned(merged.size()));
				}
#else
				for (auto idx : this->leaf_node_indices) {
					auto& node = this->nodes[idx];

					for (uint32_t i = 0; i < node.polygon_count; ++i) {
						this->leaf_polygons.push_back(this->polygon_indices[node.polygon_index + i]);
					}
				}
				std::sort(this->leaf_polygons.begin(), this->leaf_polygons.end());
#endif
				break;
			}
			case BspChunkType::LIGHT: {
				this->light_points.resize(this->leaf_node_indices.size());
				for (auto& light_point : this->light_points) {
					light_point = c->read_vec3();
				}
				break;
			}
			case BspChunkType::OUTDOORS: {
				auto sector_count = c->read_uint();
				this->sectors.reserve(sector_count);

				for (std::uint32_t i = 0; i < sector_count; ++i) {
					auto& sector = this->sectors.emplace_back();

					sector.name = c->read_line(false);

					auto node_count = c->read_uint();
					auto polygon_count = c->read_uint();

					sector.node_indices.resize(node_count);
					sector.portal_polygon_indices.resize(polygon_count);

					for (std::uint32_t j = 0; j < node_count; ++j) {
						sector.node_indices[j] = c->read_uint();
					}

					for (std::uint32_t j = 0; j < polygon_count; ++j) {
						sector.portal_polygon_indices[j] = c->read_uint();
					}
				}

				auto portal_count = c->read_uint();
				this->portal_polygon_indices.resize(portal_count);

				for (std::uint32_t i = 0; i < portal_count; ++i) {
					this->portal_polygon_indices[i] = c->read_uint();
				}
				break;
			}
			case BspChunkType::END:
				(void) c->read_ubyte();
				return true;
			default:
				break;
			}

			return false;
		});
	}

	void BspTree::save(Write* w, GameVersion version) const {
		proto::write_chunk(w, BspChunkType::HEADER, [this](Write* c) {
			c->write_ushort(2);
			c->write_uint(static_cast<uint32_t>(this->mode));
		});

		proto::write_chunk(w, BspChunkType::POLYGONS, [this](Write* c) {
			c->write_uint(static_cast<uint32_t>(this->polygon_indices.size()));

			for (auto i : this->polygon_indices) {
				c->write_uint(i);
			}
		});

		proto::write_chunk(w, BspChunkType::TREE, [this, version](Write* c) {
			c->write_uint(static_cast<uint32_t>(this->nodes.size()));
			c->write_uint(static_cast<uint32_t>(this->leaf_node_indices.size()));

			// TODO(lmichaelis): This procedure requires that the node list is ordered correctly, otherwise
			//                   the conditional back and front nodes will be written out-of-order.
			for (auto& node : this->nodes) {
				node.bbox.save(c);
				c->write_uint(node.polygon_index);
				c->write_uint(node.polygon_count);

				if (!node.is_leaf()) {
					std::uint8_t flags {0};

					if (node.front_index != -1) {
						flags |= 1;
						flags |= this->nodes[static_cast<uint32_t>(node.front_index)].is_leaf() ? 4 : 0;
					}

					if (node.back_index != -1) {
						flags |= 2;
						flags |= this->nodes[static_cast<uint32_t>(node.back_index)].is_leaf() ? 8 : 0;
					}

					c->write_ubyte(flags);
					c->write_float(node.plane.w);
					c->write_float(node.plane.x);
					c->write_float(node.plane.y);
					c->write_float(node.plane.z);

					if (version == GameVersion::GOTHIC_1) {
						c->write_ubyte(node.lod);
					}
				}
			}
		});

		proto::write_chunk(w, BspChunkType::LIGHT, [this](Write* c) {
			for (auto& point : this->light_points) {
				c->write_vec3(point);
			}
		});

		proto::write_chunk(w, BspChunkType::OUTDOORS, [this](Write* c) {
			c->write_uint(static_cast<uint32_t>(this->sectors.size()));

			for (auto& sector : this->sectors) {
				c->write_line(sector.name);
				c->write_uint(static_cast<uint32_t>(sector.node_indices.size()));
				c->write_uint(static_cast<uint32_t>(sector.portal_polygon_indices.size()));

				for (auto i : sector.node_indices) {
					c->write_uint(i);
				}

				for (auto i : sector.portal_polygon_indices) {
					c->write_uint(i);
				}
			}

			c->write_uint(static_cast<uint32_t>(this->portal_polygon_indices.size()));
			for (auto i : this->portal_polygon_indices) {
				c->write_uint(i);
			}
		});

		proto::write_chunk(w, BspChunkType::END, [](Write* wr) {
			wr->write_ubyte('B'); // padding
		});
	}
} // namespace zenkit
