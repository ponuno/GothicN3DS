// Copyright © 2021-2024 GothicKit Contributors.
// SPDX-License-Identifier: MIT
#pragma once
#include "zenkit/Boxes.hh"
#include "zenkit/Date.hh"
#include "zenkit/Library.hh"
#include "zenkit/Material.hh"
#include "zenkit/Texture.hh"

#include <memory>
#include <string>
#include <vector>

namespace zenkit {
	class Read;
	class Write;

	/// \brief Represents a light map.
	struct LightMap {
		std::shared_ptr<Texture> image;
		Vec3 normals[2];
		Vec3 origin;
	};

	/// \brief Represents a vertex feature.
	struct VertexFeature {
		/// \brief The texture coordinates of the polygon.
		Vec2 texture;

		/// \brief A value indicating the light level of the polygon.
		uint32_t light;

		/// The normal vector of the polygon.
		Vec3 normal;
	};

	/// \brief Chunked storage for vertex features (3DS: avoids one huge allocation).
	struct FeatureArray {
		static constexpr size_t kBlock = 2048;
		std::vector<std::vector<VertexFeature>> blocks;
		size_t sz = 0;

		size_t size() const { return sz; }
		bool empty() const { return sz == 0; }
		void clear() { sz = 0; }
		void shrink_to_fit() { blocks.clear(); blocks.shrink_to_fit(); sz = 0; }
		void reserve(size_t n) {
			while (blocks.size() * kBlock < n) blocks.emplace_back(kBlock);
		}
		void resize(size_t n) {
			if (n > sz) reserve(n);
			sz = n;
		}
		VertexFeature& operator[](size_t i) { return blocks[i / kBlock][i % kBlock]; }
		const VertexFeature& operator[](size_t i) const { return blocks[i / kBlock][i % kBlock]; }
		void push_back(const VertexFeature& v) {
			reserve(sz + 1);
			(*this)[sz] = v;
			++sz;
		}
		struct iterator {
			FeatureArray* a = nullptr;
			size_t i = 0;
			VertexFeature& operator*() const { return (*a)[i]; }
			iterator& operator++() { ++i; return *this; }
			bool operator!=(const iterator& o) const { return i != o.i; }
		};
		struct const_iterator {
			const FeatureArray* a = nullptr;
			size_t i = 0;
			const VertexFeature& operator*() const { return (*a)[i]; }
			const_iterator& operator++() { ++i; return *this; }
			bool operator!=(const const_iterator& o) const { return i != o.i; }
		};
		iterator begin() { return {this, 0}; }
		iterator end() { return {this, sz}; }
		const_iterator begin() const { return {this, 0}; }
		const_iterator end() const { return {this, sz}; }
	};

	/// \brief Flags set for a polygon of a mesh.
	struct PolygonFlagSet {
		std::uint8_t is_portal : 2;
		std::uint8_t is_occluder : 1;
		std::uint8_t is_sector : 1;
		std::uint8_t should_relight : 1;
		std::uint8_t is_outdoor : 1;
		std::uint8_t is_ghost_occluder : 1;
		std::uint8_t is_dynamically_lit : 1;
		std::int16_t sector_index : 16;

		uint8_t is_lod : 1;
		uint8_t normal_axis : 2;

		ZKAPI bool operator==(PolygonFlagSet const& b) const;
	};

	/// \brief List of data indices for polygons of meshes.
	struct PolygonList {
		/// \brief The index of the material for each polygon in mesh::materials
		std::vector<uint32_t> material_indices {};

		/// \brief The index of the light map for each polygon in mesh::lightmaps. May be -1.
		std::vector<int32_t> lightmap_indices {};

		/// \brief The index of the vertex features of each polygon in mesh::features.
		std::vector<uint32_t> feature_indices {};

		/// \brief The indices of each vertex for a polygon. Three consecutive values form one polygon.
		std::vector<uint32_t> vertex_indices {};

		/// \brief The flags for each polygon.
		std::vector<PolygonFlagSet> flags {};
	};

	struct Polygon {
		uint32_t material;
		int32_t lightmap;
		PolygonFlagSet flags;

		size_t index_count;
		size_t index_offset;

		float plane_distance;
		Vec3 plane_normal;
	};

	/// \brief Represents a *ZenGin* basic mesh.
	///
	/// <p>Found in files with the `MSH` extension and as the world meshes in world archives, these meshes contain a
	/// set of polygons and accompanying data describing a static mesh in three dimensions.</p>
	class Mesh {
	public:
		ZKAPI void load(Read* r, bool force_wide_indices);
		ZKAPI void load(Read* r, std::vector<std::uint32_t> const& leaf_polygons, bool force_wide_indices);
#ifdef __3DS__
		ZKAPI void load(Read* r, std::vector<std::uint8_t> const& leaf_polygon_mask, bool force_wide_indices);
#endif
		ZKAPI void save(Write* w, GameVersion version) const;

	private:
		ZKINT void triangulate(std::vector<std::uint32_t> const& leaf_polygons);

	public:
		/// \brief The creation date of this mesh.
		Date date {};

		/// \brief The name of this mesh
		std::string name {};

		/// \brief The bounding box of this mesh.
		AxisAlignedBoundingBox bbox {};

		/// \brief The oriented bbox tree of this mesh.
		OrientedBoundingBox obb {};

		/// \brief A list of materials used by this mesh.
		std::vector<Material> materials {};

		/// \brief If alpha testing should be enabled.
		std::uint8_t alpha_test {true};

		/// \brief A list of vertices of this mesh.
		std::vector<Vec3> vertices {};

		/// \brief A list of vertex features of this mesh.
		FeatureArray features {};

		/// \brief All shared light-maps associated with this mesh
		std::vector<LightMap> lightmaps {};

		std::vector<Polygon> geometry {};
		std::vector<uint32_t> polygon_vertex_indices;
		std::vector<uint32_t> polygon_feature_indices;

		/// \brief A list of polygons of this mesh.
		PolygonList polygons {};
	};
} // namespace zenkit
