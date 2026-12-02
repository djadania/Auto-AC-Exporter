#include "stdafx.h"
#include "VaoBake.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <thread>
#include <unordered_map>

namespace
{
	//Tuned on the Z-Line against Kunos' own patches - see tools/vao/bake_vao.py
	const float VOXEL = 0.015f;		//metres
	const float REACH = 0.40f;		//how far a ray looks for an occluder
	const int RAYS = 64;
	const float STRENGTH = 0.85f;	//1 - STRENGTH x occlusion: never fully black
	const int CUT_REF = 85;			//the _AT shaders cut at a fixed third

	struct Reader
	{
		const std::vector<unsigned char>& d;
		size_t p = 0;
		bool bad = false;

		explicit Reader(const std::vector<unsigned char>& data) : d(data) {}

		bool Need(size_t n)
		{
			if (bad || p + n > d.size())
			{
				bad = true;
				return false;
			}
			return true;
		}

		int32_t I32()
		{
			if (!Need(4)) return 0;
			int32_t v;
			memcpy(&v, &d[p], 4);
			p += 4;
			return v;
		}

		float F32()
		{
			if (!Need(4)) return 0.0f;
			float v;
			memcpy(&v, &d[p], 4);
			p += 4;
			return v;
		}

		unsigned char U8()
		{
			if (!Need(1)) return 0;
			return d[p++];
		}

		void Skip(size_t n)
		{
			if (Need(n)) p += n;
		}

		std::string Str()
		{
			const int32_t n = I32();
			if (n < 0 || !Need((size_t)n)) { bad = true; return std::string(); }
			std::string s((const char*)&d[p], (size_t)n);
			p += (size_t)n;
			return s;
		}
	};

	struct Material
	{
		std::string shader;
		int blend = 0;
		int alphaTested = 0;
		std::map<std::string, std::string> slots;
	};

	struct Mesh
	{
		std::string name;
		int material = -1;
		std::vector<float> pos;		//as stored, local
		std::vector<float> nrm;
		std::vector<float> uv;
		std::vector<uint16_t> idx;
		std::vector<float> wp;		//world
		std::vector<float> wn;
		std::vector<float> occl;
		std::vector<unsigned char> ao;
	};

	//Row vectors, as the kn5 stores them: world = local x M_deepest x ... x M_root
	void MulMat(const float* a, const float* b, float* out)
	{
		float r[16];
		for (int i = 0; i < 4; i++)
			for (int j = 0; j < 4; j++)
			{
				float s = 0.0f;
				for (int k = 0; k < 4; k++) s += a[i * 4 + k] * b[k * 4 + j];
				r[i * 4 + j] = s;
			}
		memcpy(out, r, sizeof(r));
	}

	bool ReadNode(Reader& r, const float* parent, std::vector<Mesh>& meshes, int depth)
	{
		if (depth > 64) return false;

		const int32_t type = r.I32();
		std::string name = r.Str();
		const int32_t children = r.I32();
		r.Skip(1);

		float world[16];
		memcpy(world, parent, sizeof(world));

		if (type == 1)
		{
			float local[16];
			for (int i = 0; i < 16; i++) local[i] = r.F32();
			MulMat(local, parent, world);
		}
		else if (type == 2)
		{
			r.Skip(3);
			Mesh m;
			m.name = name;
			const int32_t vc = r.I32();
			if (vc < 0 || !r.Need((size_t)vc * 44)) return false;
			m.pos.resize((size_t)vc * 3);
			m.nrm.resize((size_t)vc * 3);
			m.uv.resize((size_t)vc * 2);
			for (int32_t v = 0; v < vc; v++)
			{
				for (int k = 0; k < 3; k++) m.pos[v * 3 + k] = r.F32();
				for (int k = 0; k < 3; k++) m.nrm[v * 3 + k] = r.F32();
				for (int k = 0; k < 2; k++) m.uv[v * 2 + k] = r.F32();
				r.Skip(12);		//tangent
			}
			const int32_t ic = r.I32();
			if (ic < 0 || !r.Need((size_t)ic * 2)) return false;
			m.idx.resize((size_t)ic);
			memcpy(m.idx.data(), &r.d[r.p], (size_t)ic * 2);
			r.p += (size_t)ic * 2;
			m.material = r.I32();
			r.I32();			//layer
			r.Skip(8);			//lod in / out
			r.Skip(16);			//bounding sphere
			r.Skip(1);			//renderable

			//to world
			m.wp.resize(m.pos.size());
			m.wn.resize(m.nrm.size());
			for (int32_t v = 0; v < vc; v++)
			{
				const float* p = &m.pos[v * 3];
				const float* n = &m.nrm[v * 3];
				for (int k = 0; k < 3; k++)
				{
					m.wp[v * 3 + k] = p[0] * world[0 * 4 + k] + p[1] * world[1 * 4 + k]
						+ p[2] * world[2 * 4 + k] + world[3 * 4 + k];
					m.wn[v * 3 + k] = n[0] * world[0 * 4 + k] + n[1] * world[1 * 4 + k]
						+ n[2] * world[2 * 4 + k];
				}
				float* wn = &m.wn[v * 3];
				const float len = sqrtf(wn[0] * wn[0] + wn[1] * wn[1] + wn[2] * wn[2]);
				const float inv = len > 1e-9f ? 1.0f / len : 0.0f;
				wn[0] *= inv; wn[1] *= inv; wn[2] *= inv;
			}
			if (vc > 0) meshes.push_back(std::move(m));
		}
		else if (type == 3)
		{
			//Skinned (the driver lives in its own kn5): neither patched nor an occluder
			r.Skip(3);
			const int32_t bones = r.I32();
			for (int32_t b = 0; b < bones && !r.bad; b++) { r.Str(); r.Skip(64); }
			const int32_t vc = r.I32();
			r.Skip((size_t)(vc < 0 ? 0 : vc) * 76);
			const int32_t ic = r.I32();
			r.Skip((size_t)(ic < 0 ? 0 : ic) * 2);
			r.Skip(16);
		}
		else
		{
			return false;
		}

		if (r.bad) return false;

		for (int32_t c = 0; c < children; c++)
		{
			if (!ReadNode(r, world, meshes, depth + 1)) return false;
		}
		return !r.bad;
	}

	//The alpha of a DDS as w x h bytes: 32-bit uncompressed or DXT5 - the two the exporter
	//writes. Anything else comes back empty.
	bool AlphaOf(const unsigned char* blob, size_t size, std::vector<unsigned char>& a, int& w, int& h)
	{
		if (size < 128 || memcmp(blob, "DDS ", 4) != 0) return false;
		uint32_t hh, ww, flags, bits;
		memcpy(&hh, blob + 12, 4);
		memcpy(&ww, blob + 16, 4);
		memcpy(&flags, blob + 80, 4);
		memcpy(&bits, blob + 88, 4);
		if (ww == 0 || hh == 0 || ww > 16384 || hh > 16384) return false;
		w = (int)ww; h = (int)hh;
		a.assign((size_t)w * h, 255);

		if (!(flags & 4))
		{
			if (bits != 32 || size < 128 + (size_t)w * h * 4) return false;
			for (size_t i = 0; i < (size_t)w * h; i++) a[i] = blob[128 + i * 4 + 3];
			return true;
		}

		if (memcmp(blob + 84, "DXT5", 4) != 0) return false;
		const int bw = (w + 3) / 4, bh = (h + 3) / 4;
		if (size < 128 + (size_t)bw * bh * 16) return false;

		for (int by = 0; by < bh; by++)
			for (int bx = 0; bx < bw; bx++)
			{
				const unsigned char* b = blob + 128 + ((size_t)by * bw + bx) * 16;
				const int a0 = b[0], a1 = b[1];
				int lv[8] = { a0, a1 };
				if (a0 > a1)
					for (int k = 1; k < 7; k++) lv[k + 1] = ((7 - k) * a0 + k * a1) / 7;
				else
				{
					for (int k = 1; k < 5; k++) lv[k + 1] = ((5 - k) * a0 + k * a1) / 5;
					lv[6] = 0; lv[7] = 255;
				}
				uint64_t sel = 0;
				for (int k = 0; k < 6; k++) sel |= (uint64_t)b[2 + k] << (8 * k);
				for (int t = 0; t < 16; t++)
				{
					const int x = bx * 4 + (t % 4), y = by * 4 + (t / 4);
					if (x < w && y < h) a[(size_t)y * w + x] = (unsigned char)lv[(sel >> (3 * t)) & 7];
				}
			}
		return true;
	}

	struct Mask
	{
		std::vector<unsigned char> a;
		int w = 0, h = 0;

		bool Solid(float u, float v) const
		{
			u -= floorf(u);
			v -= floorf(v);
			int x = (int)(u * w), y = (int)(v * h);
			x = x < 0 ? 0 : (x >= w ? w - 1 : x);
			y = y < 0 ? 0 : (y >= h ? h - 1 : y);
			return a[(size_t)y * w + x] >= CUT_REF;
		}
	};

	uint32_t Crc32(const unsigned char* d, size_t n)
	{
		static uint32_t table[256];
		static bool built = false;
		if (!built)
		{
			for (uint32_t i = 0; i < 256; i++)
			{
				uint32_t c = i;
				for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
				table[i] = c;
			}
			built = true;
		}
		uint32_t c = 0xFFFFFFFFu;
		for (size_t i = 0; i < n; i++) c = table[(c ^ d[i]) & 0xFF] ^ (c >> 8);
		return c ^ 0xFFFFFFFFu;
	}

	void Put16(std::vector<unsigned char>& o, uint32_t v) { o.push_back(v & 0xFF); o.push_back((v >> 8) & 0xFF); }
	void Put32(std::vector<unsigned char>& o, uint32_t v) { Put16(o, v & 0xFFFF); Put16(o, v >> 16); }

	//Cosine-weighted directions around +z, deterministic (golden spiral) - as the prototype
	void Hemisphere(std::vector<float>& dirs)
	{
		dirs.resize(RAYS * 3);
		for (int i = 0; i < RAYS; i++)
		{
			const float u = (i + 0.5f) / RAYS;
			const float r = sqrtf(u);
			const float phi = i * 2.399963229728653f;
			dirs[i * 3 + 0] = r * cosf(phi);
			dirs[i * 3 + 1] = r * sinf(phi);
			dirs[i * 3 + 2] = sqrtf((std::max)(0.0f, 1.0f - u));
		}
	}
}

void AuExpVao::BuildZip(const std::vector<std::pair<std::string, std::vector<unsigned char>>>& files,
	std::vector<unsigned char>& zip)
{
	zip.clear();
	std::vector<unsigned char> central;

	for (size_t f = 0; f < files.size(); f++)
	{
		const std::string& name = files[f].first;
		const std::vector<unsigned char>& data = files[f].second;

		//Deflate made of STORED blocks: method 8 to the reader, no compressor needed here
		std::vector<unsigned char> deflated;
		size_t at = 0;
		do
		{
			const size_t n = (std::min)((size_t)65535, data.size() - at);
			const bool last = at + n >= data.size();
			deflated.push_back(last ? 1 : 0);
			Put16(deflated, (uint32_t)n);
			Put16(deflated, (uint32_t)(~n & 0xFFFF));
			deflated.insert(deflated.end(), data.begin() + at, data.begin() + at + n);
			at += n;
		} while (at < data.size());

		const uint32_t crc = Crc32(data.data(), data.size());
		const uint32_t offset = (uint32_t)zip.size();

		Put32(zip, 0x04034b50); Put16(zip, 20); Put16(zip, 0); Put16(zip, 8);
		Put16(zip, 0); Put16(zip, 0x21);		//time, date: 1980-01-01
		Put32(zip, crc); Put32(zip, (uint32_t)deflated.size()); Put32(zip, (uint32_t)data.size());
		Put16(zip, (uint32_t)name.size()); Put16(zip, 0);
		zip.insert(zip.end(), name.begin(), name.end());
		zip.insert(zip.end(), deflated.begin(), deflated.end());

		Put32(central, 0x02014b50); Put16(central, 20); Put16(central, 20); Put16(central, 0); Put16(central, 8);
		Put16(central, 0); Put16(central, 0x21);
		Put32(central, crc); Put32(central, (uint32_t)deflated.size()); Put32(central, (uint32_t)data.size());
		Put16(central, (uint32_t)name.size()); Put16(central, 0); Put16(central, 0);
		Put16(central, 0); Put16(central, 0); Put32(central, 0); Put32(central, offset);
		central.insert(central.end(), name.begin(), name.end());
	}

	const uint32_t centralAt = (uint32_t)zip.size();
	zip.insert(zip.end(), central.begin(), central.end());
	Put32(zip, 0x06054b50); Put16(zip, 0); Put16(zip, 0);
	Put16(zip, (uint32_t)files.size()); Put16(zip, (uint32_t)files.size());
	Put32(zip, (uint32_t)central.size()); Put32(zip, centralAt); Put16(zip, 0);
}

bool AuExpVao::BakeKn5(const std::wstring& kn5Path, const std::wstring& patchPath, Result& result)
{
	const auto start = std::chrono::steady_clock::now();
	result = Result();

	std::vector<unsigned char> d;
	{
		FILE* f = nullptr;
		if (_wfopen_s(&f, kn5Path.c_str(), L"rb") != 0 || !f) { result.error = "model.kn5 could not be opened"; return false; }
		fseek(f, 0, SEEK_END);
		const long size = ftell(f);
		fseek(f, 0, SEEK_SET);
		if (size > 0) { d.resize((size_t)size); fread(d.data(), 1, d.size(), f); }
		fclose(f);
	}

	if (d.size() < 10 || memcmp(d.data(), "sc6969", 6) != 0) { result.error = "not a kn5"; return false; }

	Reader r(d);
	r.p = 6;
	const int32_t version = r.I32();
	if (version > 5) r.Skip(4);

	//textures: kept as spans into the file
	std::map<std::string, std::pair<size_t, size_t>> textures;
	const int32_t texCount = r.I32();
	for (int32_t t = 0; t < texCount && !r.bad; t++)
	{
		r.Skip(4);
		const std::string name = r.Str();
		const int32_t size = r.I32();
		if (size < 0 || !r.Need((size_t)size)) break;
		textures[name] = std::make_pair(r.p, (size_t)size);
		r.p += (size_t)size;
	}

	std::vector<Material> materials;
	const int32_t matCount = r.I32();
	for (int32_t m = 0; m < matCount && !r.bad; m++)
	{
		Material mat;
		r.Str();
		mat.shader = r.Str();
		mat.blend = r.U8();
		mat.alphaTested = r.U8();
		if (version > 4) r.Skip(4);
		const int32_t props = r.I32();
		for (int32_t p = 0; p < props && !r.bad; p++) { r.Str(); r.Skip(40); }
		const int32_t slots = r.I32();
		for (int32_t s = 0; s < slots && !r.bad; s++)
		{
			const std::string slot = r.Str();
			r.Skip(4);
			mat.slots[slot] = r.Str();
		}
		materials.push_back(mat);
	}

	std::vector<Mesh> meshes;
	const float identity[16] = { 1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1 };
	if (r.bad || !ReadNode(r, identity, meshes, 0)) { result.error = "the kn5 could not be read"; return false; }
	if (meshes.empty()) { result.error = "no meshes"; return false; }

	//THE CUT-OUTS. A hole must not cast occlusion as if it were solid panel, and see-through
	//glass occludes nothing. ksPerPixelMultiMap_AT tests the NORMAL map's alpha; the other
	//alpha-tested shaders the diffuse's. A uniform alpha cuts nothing - only a mask with holes
	//beside solid is a cut-out.
	std::vector<Mask> masks(materials.size());
	std::vector<bool> clear(materials.size(), false);
	for (size_t m = 0; m < materials.size(); m++)
	{
		if (materials[m].blend == 1) { clear[m] = true; result.glassMaterials++; continue; }
		if (!materials[m].alphaTested) continue;

		const char* slot = materials[m].shader == "ksPerPixelMultiMap_AT" ? "txNormal" : "txDiffuse";
		auto s = materials[m].slots.find(slot);
		if (s == materials[m].slots.end()) continue;
		auto t = textures.find(s->second);
		if (t == textures.end()) continue;

		Mask mask;
		if (!AlphaOf(&d[t->second.first], t->second.second, mask.a, mask.w, mask.h)) continue;
		bool solid = false, hole = false;
		for (size_t i = 0; i < mask.a.size() && !(solid && hole); i++)
		{
			if (mask.a[i] >= CUT_REF) solid = true; else hole = true;
		}
		if (solid && hole) { masks[m] = std::move(mask); result.cutMaterials++; }
	}

	//the grid
	float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
	for (const Mesh& m : meshes)
		for (size_t v = 0; v < m.wp.size(); v += 3)
			for (int k = 0; k < 3; k++) { lo[k] = (std::min)(lo[k], m.wp[v + k]); hi[k] = (std::max)(hi[k], m.wp[v + k]); }
	int dims[3];
	for (int k = 0; k < 3; k++)
	{
		lo[k] -= REACH; hi[k] += REACH;
		dims[k] = (int)ceilf((hi[k] - lo[k]) / VOXEL) + 1;
	}
	if ((double)dims[0] * dims[1] * dims[2] > 400e6) { result.error = "the car is too large to bake"; return false; }
	std::vector<unsigned char> grid((size_t)dims[0] * dims[1] * dims[2], 0);
	auto cellOf = [&](const float* p, int* c) -> bool
	{
		for (int k = 0; k < 3; k++)
		{
			c[k] = (int)floorf((p[k] - lo[k]) / VOXEL);
			if (c[k] < 0 || c[k] >= dims[k]) return false;
		}
		return true;
	};
	auto at = [&](int x, int y, int z) -> size_t { return ((size_t)x * dims[1] + y) * dims[2] + z; };

	//voxelise every solid triangle, sampled densely enough to leave no gaps
	for (const Mesh& m : meshes)
	{
		if (m.material < 0 || (size_t)m.material >= materials.size() || clear[m.material]) continue;
		const Mask* mask = masks[m.material].w > 0 ? &masks[m.material] : nullptr;
		const size_t vcount = m.wp.size() / 3;

		for (size_t t = 0; t + 2 < m.idx.size(); t += 3)
		{
			const size_t i0 = m.idx[t], i1 = m.idx[t + 1], i2 = m.idx[t + 2];
			if (i0 >= vcount || i1 >= vcount || i2 >= vcount) continue;
			const float* a = &m.wp[i0 * 3];
			const float* b = &m.wp[i1 * 3];
			const float* c = &m.wp[i2 * 3];
			auto dist = [](const float* p, const float* q)
			{
				return sqrtf((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]));
			};
			const float edge = (std::max)(dist(a, b), (std::max)(dist(a, c), dist(b, c)));
			int steps = (int)ceilf(edge / (VOXEL * 0.7f));
			steps = steps < 1 ? 1 : (steps > 200 ? 200 : steps);

			for (int i = 0; i <= steps; i++)
				for (int j = 0; i + j <= steps; j++)
				{
					const float u = (float)i / steps, v = (float)j / steps, w = 1.0f - u - v;
					if (mask)
					{
						const float* ua = &m.uv[i0 * 2];
						const float* ub = &m.uv[i1 * 2];
						const float* uc = &m.uv[i2 * 2];
						if (!mask->Solid(ua[0] * w + ub[0] * u + uc[0] * v, ua[1] * w + ub[1] * u + uc[1] * v)) continue;
					}
					const float p[3] = { a[0] * w + b[0] * u + c[0] * v, a[1] * w + b[1] * u + c[1] * v,
						a[2] * w + b[2] * u + c[2] * v };
					int cell[3];
					if (cellOf(p, cell)) grid[at(cell[0], cell[1], cell[2])] = 1;
				}
		}
	}

	//THE SAMPLES. Every vertex is one; a large triangle adds more across its face, each shared
	//out to its three corners by barycentric weight, which is how the vertex value gets spread
	//back across the face when drawn. A fixture box carries a whole panel on four corner
	//vertices, and those corners are usually buried in the body or tucked against it: shaded
	//from the corners alone the panel went near black (Longtail's doors and cabin side,
	//2026-12-02). Holes in a cut-out mask are skipped - nobody sees them.
	struct Sample
	{
		float p[3];
		float n[3];
		uint32_t v[3];
		float w[3];
		float occl;
	};
	const float SPACING = 0.08f;		//metres between face samples on a large triangle
	const float FADE_FROM = 0.25f;		//a vertex on edges longer than this is shaded less
	std::vector<std::vector<Sample>> samples(meshes.size());
	for (size_t mi = 0; mi < meshes.size(); mi++)
	{
		const Mesh& m = meshes[mi];
		std::vector<Sample>& out = samples[mi];
		const size_t vcount = m.wp.size() / 3;
		for (size_t v = 0; v < vcount; v++)
		{
			Sample s = {};
			memcpy(s.p, &m.wp[v * 3], sizeof(s.p));
			memcpy(s.n, &m.wn[v * 3], sizeof(s.n));
			s.v[0] = s.v[1] = s.v[2] = (uint32_t)v;
			s.w[0] = 1.0f;
			out.push_back(s);
		}
		const bool okMat = m.material >= 0 && (size_t)m.material < materials.size();
		const Mask* mask = okMat && masks[m.material].w > 0 ? &masks[m.material] : nullptr;
		for (size_t t = 0; t + 2 < m.idx.size(); t += 3)
		{
			const uint32_t i0 = m.idx[t], i1 = m.idx[t + 1], i2 = m.idx[t + 2];
			if (i0 >= vcount || i1 >= vcount || i2 >= vcount) continue;
			const float* a = &m.wp[i0 * 3];
			const float* b = &m.wp[i1 * 3];
			const float* c = &m.wp[i2 * 3];
			auto dist = [](const float* p, const float* q)
			{
				return sqrtf((p[0] - q[0]) * (p[0] - q[0]) + (p[1] - q[1]) * (p[1] - q[1]) + (p[2] - q[2]) * (p[2] - q[2]));
			};
			const float edge = (std::max)(dist(a, b), (std::max)(dist(a, c), dist(b, c)));
			if (edge <= SPACING) continue;
			int k = (int)ceilf(edge / SPACING);
			k = k > 24 ? 24 : k;
			const float* na = &m.wn[i0 * 3];
			const float* nb = &m.wn[i1 * 3];
			const float* nc = &m.wn[i2 * 3];
			for (int i = 0; i <= k; i++)
				for (int j = 0; i + j <= k; j++)
				{
					if ((i == 0 && j == 0) || i == k || j == k) continue;		//the corners are vertices
					const float u = (float)i / k, v = (float)j / k, w = 1.0f - u - v;
					if (mask)
					{
						const float* ua = &m.uv[i0 * 2];
						const float* ub = &m.uv[i1 * 2];
						const float* uc = &m.uv[i2 * 2];
						if (!mask->Solid(ua[0] * w + ub[0] * u + uc[0] * v, ua[1] * w + ub[1] * u + uc[1] * v)) continue;
					}
					Sample s = {};
					float len = 0.0f;
					for (int q = 0; q < 3; q++)
					{
						s.p[q] = a[q] * w + b[q] * u + c[q] * v;
						s.n[q] = na[q] * w + nb[q] * u + nc[q] * v;
						len += s.n[q] * s.n[q];
					}
					len = sqrtf(len);
					if (len < 1e-6f) continue;
					for (int q = 0; q < 3; q++) s.n[q] /= len;
					s.v[0] = i0; s.v[1] = i1; s.v[2] = i2;
					s.w[0] = w; s.w[1] = u; s.w[2] = v;
					out.push_back(s);
				}
		}
	}

	//THE RAYS. Each contributes by how close its first hit is, (1 - d/R)^2, so geometry at the
	//edge of reach fades in instead of switching on.
	std::vector<float> dirs;
	Hemisphere(dirs);
	const int steps = (int)ceilf((REACH - 0.5f * VOXEL) / VOXEL);

	auto occlusion = [&](const float* P, const float* N) -> float
	{
		float helper[3] = { 0.0f, 1.0f, 0.0f };
		if (fabsf(N[1]) >= 0.9f) { helper[0] = 1.0f; helper[1] = 0.0f; }
		float T1[3] = { helper[1] * N[2] - helper[2] * N[1], helper[2] * N[0] - helper[0] * N[2],
			helper[0] * N[1] - helper[1] * N[0] };
		const float l1 = sqrtf(T1[0] * T1[0] + T1[1] * T1[1] + T1[2] * T1[2]);
		const float inv = l1 > 1e-9f ? 1.0f / l1 : 0.0f;
		T1[0] *= inv; T1[1] *= inv; T1[2] *= inv;
		const float T2[3] = { N[1] * T1[2] - N[2] * T1[1], N[2] * T1[0] - N[0] * T1[2],
			N[0] * T1[1] - N[1] * T1[0] };
		//lifted off its own surface first
		const float O[3] = { P[0] + N[0] * 2.0f * VOXEL, P[1] + N[1] * 2.0f * VOXEL, P[2] + N[2] * 2.0f * VOXEL };

		float total = 0.0f;
		for (int k = 0; k < RAYS; k++)
		{
			const float* dd = &dirs[k * 3];
			const float D[3] = { T1[0] * dd[0] + T2[0] * dd[1] + N[0] * dd[2],
				T1[1] * dd[0] + T2[1] * dd[1] + N[1] * dd[2],
				T1[2] * dd[0] + T2[2] * dd[1] + N[2] * dd[2] };
			for (int s = 0; s < steps; s++)
			{
				const float dist = (0.5f + s) * VOXEL;
				int c[3];
				for (int q = 0; q < 3; q++)
				{
					c[q] = (int)floorf((O[q] + D[q] * dist - lo[q]) / VOXEL);
					c[q] = c[q] < 0 ? 0 : (c[q] >= dims[q] ? dims[q] - 1 : c[q]);
				}
				if (grid[at(c[0], c[1], c[2])])
				{
					const float f = 1.0f - dist / REACH;
					total += f * f;
					break;
				}
			}
		}
		return total / RAYS;
	};

	std::vector<std::pair<size_t, size_t>> work;		//(mesh, first sample) in chunks
	for (size_t mi = 0; mi < meshes.size(); mi++)
		for (size_t s = 0; s < samples[mi].size(); s += 2048) work.push_back(std::make_pair(mi, s));

	std::atomic<size_t> next(0);
	auto worker = [&]()
	{
		for (;;)
		{
			const size_t job = next++;
			if (job >= work.size()) return;
			std::vector<Sample>& list = samples[work[job].first];
			const size_t end = (std::min)(list.size(), work[job].second + 2048);
			for (size_t s = work[job].second; s < end; s++) list[s].occl = occlusion(list[s].p, list[s].n);
		}
	};

	{
		unsigned int threads = std::thread::hardware_concurrency();
		threads = threads < 1 ? 1 : (threads > 16 ? 16 : threads);
		std::vector<std::thread> pool;
		for (unsigned int t = 0; t < threads; t++) pool.emplace_back(worker);
		for (std::thread& t : pool) t.join();
	}

	//each vertex: the weighted mean of its own sample and the face samples it shares in
	for (size_t mi = 0; mi < meshes.size(); mi++)
	{
		Mesh& m = meshes[mi];
		const size_t vcount = m.wp.size() / 3;
		std::vector<double> acc(vcount, 0.0), wsum(vcount, 0.0);
		for (const Sample& s : samples[mi])
			for (int q = 0; q < 3; q++)
			{
				if (s.w[q] <= 0.0f) continue;
				acc[s.v[q]] += (double)s.w[q] * s.occl;
				wsum[s.v[q]] += s.w[q];
			}
		//COARSE PANELS SHADE LESS. A vertex on long triangles cannot place its shade: a door on
		//four corners that is dark at both ends and open in the middle comes out one even grey,
		//which reads as a darker paint patch with hard steps to the next panel (Longtail,
		//2026-12-02). So occlusion fades with the size of the largest triangle the vertex sits
		//on - the side of a square of twice its area, so a long thin strip (an arch lip, which
		//can show its shade across its width) is not coarse - from 25 cm.
		std::vector<float> longest(vcount, 0.0f);
		for (size_t t = 0; t + 2 < m.idx.size(); t += 3)
		{
			const size_t i[3] = { m.idx[t], m.idx[t + 1], m.idx[t + 2] };
			if (i[0] >= vcount || i[1] >= vcount || i[2] >= vcount) continue;
			const float* a = &m.wp[i[0] * 3];
			const float* b = &m.wp[i[1] * 3];
			const float* c = &m.wp[i[2] * 3];
			const float e1[3] = { b[0] - a[0], b[1] - a[1], b[2] - a[2] };
			const float e2[3] = { c[0] - a[0], c[1] - a[1], c[2] - a[2] };
			const float x = e1[1] * e2[2] - e1[2] * e2[1], y = e1[2] * e2[0] - e1[0] * e2[2], z = e1[0] * e2[1] - e1[1] * e2[0];
			const float size = sqrtf(sqrtf(x * x + y * y + z * z));		//sqrt(2 x area)
			for (int k = 0; k < 3; k++) longest[i[k]] = (std::max)(longest[i[k]], size);
		}
		m.occl.assign(vcount, 0.0f);
		for (size_t v = 0; v < vcount; v++)
		{
			const float fade = longest[v] > FADE_FROM ? FADE_FROM / longest[v] : 1.0f;
			m.occl[v] = wsum[v] > 0.0 ? (float)(acc[v] / wsum[v]) * fade : 0.0f;
		}
		result.samples += samples[mi].size();
	}

	//SMOOTHED ACROSS THE WHOLE CAR, three passes, with vertices welded by position over all
	//meshes - so the smoothing runs straight across mesh seams and uv splits.
	//ONLY VERTICES FACING THE SAME WAY WELD. A two-sided panel is written as the panel plus a
	//_BACK twin on the very same positions with the normals turned inward; the twin looks into
	//the body and is dark, and welding by position alone averaged that darkness onto the outside
	//skin - big flat panels (doors, fenders) came out blotched (Longtail, 2026-12-02).
	std::vector<uint32_t> weld;
	std::vector<double> val;
	{
		std::unordered_map<uint64_t, std::vector<uint32_t>> ids;
		std::vector<double> sum;
		std::vector<double> cnt;
		std::vector<float> facing;		//the first normal welded into each id
		for (const Mesh& m : meshes)
			for (size_t v = 0; v < m.occl.size(); v++)
			{
				int64_t q[3];
				for (int k = 0; k < 3; k++) q[k] = (int64_t)llround(m.wp[v * 3 + k] / 0.0005);
				const uint64_t key = ((uint64_t)(q[0] & 0x1FFFFF) << 42) | ((uint64_t)(q[1] & 0x1FFFFF) << 21)
					| (uint64_t)(q[2] & 0x1FFFFF);
				const float* N = &m.wn[v * 3];
				std::vector<uint32_t>& here = ids[key];
				uint32_t id = UINT32_MAX;
				for (uint32_t other : here)
				{
					const float* F = &facing[other * 3];
					if (N[0] * F[0] + N[1] * F[1] + N[2] * F[2] > 0.7f) { id = other; break; }
				}
				if (id == UINT32_MAX)
				{
					id = (uint32_t)sum.size();
					here.push_back(id);
					sum.push_back(0.0);
					cnt.push_back(0.0);
					facing.insert(facing.end(), N, N + 3);
				}
				weld.push_back(id);
				sum[id] += m.occl[v];
				cnt[id] += 1.0;
			}
		val.resize(sum.size());
		for (size_t i = 0; i < sum.size(); i++) val[i] = sum[i] / (std::max)(cnt[i], 1.0);
	}

	std::vector<uint32_t> ea, eb;
	{
		size_t base = 0;
		for (const Mesh& m : meshes)
		{
			const size_t vcount = m.occl.size();
			for (size_t t = 0; t + 2 < m.idx.size(); t += 3)
			{
				const size_t i[3] = { m.idx[t], m.idx[t + 1], m.idx[t + 2] };
				if (i[0] >= vcount || i[1] >= vcount || i[2] >= vcount) continue;
				for (int k = 0; k < 3; k++)
				{
					ea.push_back(weld[base + i[k]]);
					eb.push_back(weld[base + i[(k + 1) % 3]]);
				}
			}
			base += vcount;
		}
	}

	for (int pass = 0; pass < 3; pass++)
	{
		std::vector<double> acc(val);
		std::vector<double> cnt(val.size(), 1.0);
		for (size_t e = 0; e < ea.size(); e++)
		{
			acc[ea[e]] += val[eb[e]]; cnt[ea[e]] += 1.0;
			acc[eb[e]] += val[ea[e]]; cnt[eb[e]] += 1.0;
		}
		for (size_t i = 0; i < val.size(); i++) val[i] = acc[i] / cnt[i];
	}

	//to bytes. The weighted sum runs lower than a plain hit count, so it is scaled back up to
	//the strength that matched Kunos' patches.
	double total = 0.0;
	size_t count = 0;
	{
		size_t base = 0;
		for (Mesh& m : meshes)
		{
			m.ao.resize(m.occl.size());
			for (size_t v = 0; v < m.occl.size(); v++)
			{
				const double o = (std::min)(val[weld[base + v]] * 1.8, 1.0);
				double b = (1.0 - STRENGTH * o) * 255.0;
				b = b < 0.0 ? 0.0 : (b > 255.0 ? 255.0 : b);
				m.ao[v] = (unsigned char)llround(b);
				total += m.ao[v];
			}
			base += m.occl.size();
			count += m.occl.size();
		}
	}

	std::vector<unsigned char> data;
	for (const Mesh& m : meshes)
	{
		for (int kind = 1; kind <= 3; kind += 2)
		{
			Put32(data, (uint32_t)m.name.size());
			data.insert(data.end(), m.name.begin(), m.name.end());
			Put32(data, (uint32_t)kind);
			for (int k = 0; k < 3; k++)
			{
				uint32_t bits;
				memcpy(&bits, &m.pos[k], 4);
				Put32(data, bits);
			}
			Put32(data, (uint32_t)m.ao.size());
			data.insert(data.end(), m.ao.begin(), m.ao.end());
		}
	}

	const std::string config = "; Vertex ambient occlusion, baked by the Automation Assetto Corsa exporter\n";
	std::vector<std::pair<std::string, std::vector<unsigned char>>> files;
	files.push_back(std::make_pair(std::string("Patch_v4.data"), data));
	files.push_back(std::make_pair(std::string("Config.ini"), std::vector<unsigned char>(config.begin(), config.end())));
	std::vector<unsigned char> zip;
	BuildZip(files, zip);

	{
		FILE* f = nullptr;
		if (_wfopen_s(&f, patchPath.c_str(), L"wb") != 0 || !f) { result.error = "the patch could not be written"; return false; }
		const bool written = fwrite(zip.data(), 1, zip.size(), f) == zip.size();
		fclose(f);
		if (!written) { result.error = "the patch could not be written"; return false; }
	}

	result.ok = true;
	result.meshes = (int)meshes.size();
	result.vertices = (int)count;
	result.meanOpen = count ? total / count : 0.0;
	result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
	return true;
}
