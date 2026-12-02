#pragma once

#include <string>
#include <vector>

//VERTEX AMBIENT OCCLUSION FOR CUSTOM SHADERS PATCH.
//
//Automation's cars come with no baked shading at all, so in AC every crease, vent and panel
//gap is lit as if it were open sky - the car reads flat. CSP can darken a car per vertex from
//a "vao-patch" file, which is how it shades Kunos' own cars. This bakes one from the finished
//model.kn5: each vertex looks out over its hemisphere and counts how much of the car is close
//by in each direction.
//
//Ported from tools/vao/bake_vao.py, the prototype confirmed in game on the Z-Line 2026-12-01,
//with one fix: a stamp cut-out on paint lives in the NORMAL map's alpha (ksPerPixelMultiMap_AT
//tests there), which the prototype never read, so it shaded around the holes as if the panel
//were solid.
//
//The file is a zip holding Patch_v4.data and Config.ini. Patch_v4.data is a list of records:
//    int32 name length, name bytes, int32 kind (1, then the same record again with 3),
//    float32 x3 = the mesh's FIRST VERTEX position as stored in the kn5,
//    int32 vertex count, one byte per vertex (255 = open).
//CSP matches a record to a mesh by name and that first vertex, so a patch from an older
//export of the same car simply does not apply.
namespace AuExpVao
{
	struct Result
	{
		bool ok = false;
		int meshes = 0;
		int vertices = 0;
		size_t samples = 0;			//ray origins: every vertex plus points across large triangles
		int cutMaterials = 0;		//materials whose holes are left out of the occluders
		int glassMaterials = 0;		//see-through: occlude nothing
		double meanOpen = 0.0;		//mean byte, 255 = open; Kunos' patches average 150-210
		double seconds = 0.0;
		std::string error;
	};

	//Reads kn5Path, writes the patch to patchPath. False with result.error on failure; nothing
	//is written then.
	bool BakeKn5(const std::wstring& kn5Path, const std::wstring& patchPath, Result& result);

	//The zip container on its own, for tests: deflate STORED blocks, which any inflater reads.
	void BuildZip(const std::vector<std::pair<std::string, std::vector<unsigned char>>>& files,
		std::vector<unsigned char>& zip);
}
