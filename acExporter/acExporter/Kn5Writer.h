#pragma once

#include "acExporter.h"

#include <string>
#include <vector>

// Writes Assetto Corsa's .kn5 model format.
//
// The layout was recovered from the community readers (RaduMC's C# converter and
// MarvinSt's Python port) and then verified byte-for-byte against real files: parsing
// a stock collider.kn5 and a working car .kn5 consumes both to exactly zero bytes
// remaining, so the field order below is confirmed rather than assumed.
//
// What this writes is a PLACEHOLDER, not the car's real geometry - a box the size of the
// car, plus the eight empty wheel and suspension dummies AC expects. That is enough to
// make a car load and drive, which is the whole point: none of the physics can be
// validated until something is drivable. A working hand-built car in the user's own
// content folder turned out to be exactly this - one 26-vertex box and eight empty
// dummies - so this is a known-good shape, not a guess.
class AuExpKn5
{
public:

	struct Bounds
	{
		float minX = 0.0f, minY = 0.0f, minZ = 0.0f;
		float maxX = 0.0f, maxY = 0.0f, maxZ = 0.0f;

		bool IsValid() const { return maxX > minX && maxY > minY && maxZ > minZ; }
	};

	//The measurements the model needs that a bounding box cannot supply. The Lua fills
	//these in and hands them across; anything left at zero falls back to the box.
	//How many turning parts a car can name: six gauges, then six spinners of each kind.
	//
	//Six rather than two because a MIRRORED spinner is two nodes - the Rolypoly names two
	//mirrored `rpmspin` fixtures and so needs four on its own, which is the whole of a
	//four-slot table with nothing to spare.
	//The table itself is further down; this is up here because Geometry sizes its arrays
	//from it, and an array that does not follow the table is how a car ends up with a
	//prop the writer has nowhere to put.
	static const int PropSlotCount = 27;

	struct Geometry
	{
		Geometry()
		{
			for (int p = 0; p < PropSlotCount; p++)
			{
				propAxis[p] = 3;
				propPivotX[p] = propPivotY[p] = propPivotZ[p] = 0.0f;
				propMeshX[p] = propMeshY[p] = propMeshZ[p] = 0.0f;
				propPivotKnown[p] = false;
				propSwing[p] = 0.0f;
				propHandbrakeTurn[p] = 0.0f;
				propHandbrakeSlide[p] = 0.0f;
				propRest[p] = 0.0f;
				propRot[p][0] = propRot[p][1] = propRot[p][2] = 0.0f;
				propAxisUsed[p][0] = propAxisUsed[p][1] = propAxisUsed[p][2] = 0.0f;
				propAxisTilted[p] = 0;
				propPivotFromMesh[p] = -1;
				propPivotMiss[p] = 0.0f;
				propPanel[p][0] = propPanel[p][1] = propPanel[p][2] = 0.0f;
				propPanelNormal[p][0] = propPanelNormal[p][1] = propPanelNormal[p][2] = 0.0f;
			}
		}

		//THE FIXTURE'S OWN ROTATION, in degrees, fields 5/6/7 of Automation's fixture list: about
		//the lateral axis (the rake), about its own face normal, and about the vertical. An
		//INTERIOR fixture arrives with an identity matrix, so this is the only orientation a
		//gauge on an angled pillar has - see the writer.
		float propRot[PropSlotCount][3];

		//What the writer actually turned each prop about, and whether the fixture's rotation
		//tilted it - written back for the geometry report.
		mutable float propAxisUsed[PropSlotCount][3];
		mutable int propAxisTilted[PropSlotCount];

		//A HINGED PANEL'S THREE EXTENTS, long edge first, for the report: this is the
		//measurement the hinge was chosen from, so a door that opens oddly can be argued
		//with rather than guessed at.
		mutable float propPanel[PropSlotCount][3];

		//THE WAY THAT PANEL FACES, pointed inwards - the direction a plug door slides along while
		//it swings. Car space, so the script can add it to the node's own position.
		mutable float propPanelNormal[PropSlotCount][3];

		//WHICH PIVOT WON AND BY HOW MUCH, also for the report: 1 the mesh placement, 0 the
		//fixture list, -1 no geometry to ask. `Miss` is how far the winner sits from the middle
		//of the part, which is a centimetre or two on anything healthy - see FixturePivotToBody.
		mutable int propPivotFromMesh[PropSlotCount];
		mutable float propPivotMiss[PropSlotCount];
		mutable int steerPivotFromMesh = -1;
		mutable float steerPivotMiss = 0.0f;

		float wheelRadiusFront = 0.0f, wheelRadiusRear = 0.0f;
		float tyreWidthFront = 0.0f, tyreWidthRear = 0.0f;
		float trackFront = 0.0f, trackRear = 0.0f;

		//Where the wheels actually sit sideways, measured off the brake hubs rather than
		//taken from the track figures. Zero means fall back to half the track.
		float wheelPlaneFront = 0.0f, wheelPlaneRear = 0.0f;

		//WHERE AUTOMATION SAYS THE WHEEL SITS: half its base track plus that axle's wheel
		//offset, in metres, which is what the editor's own offset slider moves. It is not
		//accurate enough to place a wheel with - it reads 3.6 to 11.5 cm narrow across the
		//fleet - but it owes nothing to any mesh, which makes it the honest check on a
		//measured wheel plane. Zero when either field was missing.
		float planeExpectFront = 0.0f, planeExpectRear = 0.0f;

		//How far the BODY moves along Z so the axle midpoint lands on the origin, which is
		//where AC expects it. Zero on a car whose origin is already centred, which is most
		//of them. EVERYTHING that turns body-space geometry into an AC position has to add
		//this - see the note where it is computed.
		float bodyShiftZ = 0.0f;
		float axleFront = 0.0f, axleRear = 0.0f;
		float cgHeight = 0.0f;
		float rideHeight = 0.0f;
		float wheelbase = 0.0f;
		float carHeight = 0.0f;

		//Where the ground sits in Automation's model space, measured off a tyre's lowest
		//vertex. Only trustworthy when groundKnown is set; see AuExpManager::MeasureTyre.
		float groundY = 0.0f;
		bool groundKnown = false;

		//Automation's driver camera - the driver's EYE - in metres, already lifted onto the
		//ground datum. AC places the driver by putting their hands on the STEER_HR node, so
		//this is what that node is derived from.
		float driverEyeX = 0.0f, driverEyeY = 0.0f, driverEyeZ = 0.0f;
		bool driverEyeKnown = false;

		//WHICH WAY THE STEERING WHEEL TURNS, from the `~prop:` marker's rotation axis. -1 when
		//that axis is negative, meaning the car's wheel turns the opposite way - which some
		//cars really do, in Automation and in BeamNG, and are meant to.
		int steerSign = 1;

		//Which of the steering fixture's own axes the wheel turns about: 1=X, 2=Y, 3=Z.
		int steerAxis = 3;

		//Same, per named prop, in PropSlots order.
		int propAxis[PropSlotCount];

		//HOW FAR THE PART SWINGS, in degrees, signed. Only an animated prop needs it - a
		//spinner turns without end and a gauge needle gets its range from the instrument file -
		//so it is zero everywhere except the wing, and a zero here means "write no animation"
		//rather than "write one that does not move".
		float propSwing[PropSlotCount];

		//HOW FAR A PARKING-BRAKE PART TURNS at a fully pulled lever, in degrees. Separate from
		//propSwing on purpose: a non-zero swing makes the writer produce a .ksanim, and these
		//are turned by a script instead.
		float propHandbrakeTurn[PropSlotCount];

		//AND HOW FAR IT SLIDES while it turns, in metres at a fully pulled lever - fields 6 to 8
		//of the marker, which is how a plug door draws itself in.
		float propHandbrakeSlide[PropSlotCount];

		//WHERE ALONG THAT SWING THE PART SITS WHEN NOTHING IS ASKING IT TO MOVE, as a fraction
		//of the animation. AC plays a wing animation from the wing's ANGLE across MIN..MAX, and
		//the resting angle is not MIN - on this car the range is -10..+20 and rest is 0, a third
		//of the way along. Frame zero is therefore NOT the resting pose, and building the
		//animation as though it were is what left the wing sitting 20 degrees out of place.
		float propRest[PropSlotCount];

		//WHERE EACH TURNING PART PIVOTS, from Automation's own fixture placement rather than
		//from the mesh matrix, which carries the middle of the template instead. Centimetres
		//and Automation's axis order, (lateral, forward, up), exactly as the fixture states it -
		//the writer converts. `Known` is false for a car whose script did not send one.
		float propPivotX[PropSlotCount];
		float propPivotY[PropSlotCount];
		float propPivotZ[PropSlotCount];
		bool propPivotKnown[PropSlotCount];

		//SET WHEN THE PIVOT IS THE MATCHED MESH'S OWN PLACEMENT, already in our metres and our
		//axis order, needing no conversion and no body offsets. The fixture list's own figure is
		//the fallback, and it is in Automation's centimetres and axis order.
		//
		//The two differ by a constant per car - the two lists keep their heights against
		//different datums, 15.6 cm apart on one car and 73.2 cm on another - and using the
		//fixture figure plus the body offset only looked right on the car where those two
		//numbers happened to agree to within 5 mm. On the other it put every pivot 0.73 m out.
		bool pivotIsMeshPlacement = false;

		//The matched mesh's own placement, in metres and our axis order, kept ALONGSIDE the
		//fixture list's figure rather than instead of it - the two are right on different cars
		//and the gap below is what says which.
		float propMeshX[PropSlotCount];
		float propMeshY[PropSlotCount];
		float propMeshZ[PropSlotCount];

		float steerMeshX = 0.0f;
		float steerMeshY = 0.0f;
		float steerMeshZ = 0.0f;

		//How far apart the two lists hold their heights, in metres, measured across every
		//matched pair on this car.
		float datumGap = 0.0f;

		float steerPivotX = 0.0f;
		float steerPivotY = 0.0f;
		float steerPivotZ = 0.0f;
		bool steerPivotKnown = false;

		//The steering column's rake in degrees, from the fixture's own rotation. Zero for a car
		//whose script did not send one, which leaves the axis flat as it was before.
		float steerRake = 0.0f;

		bool IsValid() const { return wheelRadiusFront > 0.05f && trackFront > 0.5f && axleFront > 0.1f; }
	};

	//Writes a placeholder car model: a body box, plus a wheel at each corner so AC can
	//measure a graphics wheel radius, plus the eight dummies it expects.
	static bool WritePlaceholderCar(const wchar_t* fullFilename, const Bounds& bounds,
		const Geometry& geometry, unsigned char r, unsigned char g, unsigned char b);

	//Declared here and defined further down, so the collider can take one.
	struct Model;

	//The car's collision shell. Not the same thing as colliders.ini, which is a couple of
	//simple boxes for the underside - this is the body AC collides with.
	//
	//Built from the BODY parts of `model` as a low-poly hull. `bounds` is only the fallback
	//box for a car whose body mesh never arrived, and `trianglesOut` reports what was
	//written so the geometry report can show it against the fleet.
	static bool WriteCollider(const wchar_t* fullFilename, const Bounds& bounds,
		const Geometry& geometry, const Model& model, int& trianglesOut);


	//----------------------------------------------------------------------------------
	// Real geometry
	//----------------------------------------------------------------------------------

	//One vertex in kn5's own layout, so the writer does no conversion of its own
	struct Vertex
	{
		float px = 0, py = 0, pz = 0;
		float nx = 0, ny = 1, nz = 0;
		float u = 0, v = 0;
		float tx = 1, ty = 0, tz = 0;

		//kn5 stores ONE uv per vertex, but Automation has two and they index different
		//things - the diffuse and opacity maps use the first, the stamp map the second.
		//Both are carried this far so the writer can pick, because which one a material
		//needs depends on whether its diffuse alpha turns out to hold anything, and
		//texture pixels are not valid until long after the mesh was captured.
		float u1 = 0, v1 = 0;
	};

	//One drawable chunk: the vertices it uses and nothing else. Automation hands over a
	//shared vertex buffer with several index buffers into it, but kn5 indices are 16 bit,
	//so each chunk carries a remapped copy of just its own vertices and can never overrun.
	struct MeshPart
	{
		std::string name;
		int material = 0;
		std::vector<Vertex> vertices;
		std::vector<unsigned short> indices;

		//Copied off the material, because the flag that makes AC sort and blend a mesh
		//lives on the NODE while the blend mode lives on the material - both are needed
		bool transparent = false;

		//The first uv set is authoritative whatever the material's mask asks for. Set on mirror
		//glass, whose uvs are re-laid onto AC's rear-view strip - the stamp's set would undo it.
		bool uvLocked = false;

		//WHERE AUTOMATION PUT THIS FIXTURE, in body space - the translation out of its own
		//transform, before the vertices were baked into that space.
		//
		//Kept because a rotating prop turns about the fixture's OWN ORIGIN, which is what
		//Automation and BeamNG both rotate about, and that point is NOT recoverable from the
		//vertices afterwards. The bounding-box centre was tried and is wrong whenever the mesh
		//is not symmetric about its mount - a steering wheel with a column, for instance.
		float originX = 0.0f, originY = 0.0f, originZ = 0.0f;
		bool originKnown = false;

		//AND WHICH WAY THE FIXTURE FACED, as its three axes in body space.
		//
		//A `~prop:` marker names its rotation axis in the FIXTURE's own space - "turn about my
		//Y" - and the vertices are baked into body space long before anything reads that. So the
		//basis has to be carried alongside the origin or the axis cannot be recovered at all.
		//
		//Rows are the fixture's X, Y and Z as unit vectors in body space.
		float axis[3][3] =
		{
			{ 1.0f, 0.0f, 0.0f },
			{ 0.0f, 1.0f, 0.0f },
			{ 0.0f, 0.0f, 1.0f },
		};
	};


	//THE PROPS A `~prop:` MARKER CAN NAME, in ONE place.
	//
	//`key` is what the geometry channel calls it and `object` is the node AC is told to turn -
	//`analog_instruments.ini` names the gauges, `extra_animations.ini` the spinners. Both the
	//manager (which renames the matched fixture) and the writer (which gives it a node) read
	//this table, because two copies of a list like this drift apart and the failure is a model
	//whose node count no longer matches what it wrote. That exact trap is documented a few
	//hundred lines into the writer already.
	struct PropSlot
	{
		const char* key;
		const char* object;
	};

	//Count first so it can size the array and anyone else's. Defined in Kn5Writer.cpp: a
	//static array member cannot carry its initialiser here.
	static const PropSlot PropSlots[PropSlotCount];

	struct Material
	{
		std::string name;
		unsigned char r = 200, g = 200, b = 200;

		//Automation labels its own glass AuCarExpMaterialType_ClearGlass, so this is read
		//off the SDK rather than guessed from the material's name
		bool transparent = false;

		//What the glass opacity came out as, for the report. Zero for anything not glass.
		mutable unsigned char glassAlpha = 0;

		//WHICH DETAIL MAP CARRIES THIS MATERIAL'S COLOUR, empty for anything that is not
		//paint. The paint shop rewrites the texture its entry names, so the entry has to name
		//this one - see BuildPaintDetail - and the writer is what decides the name, including
		//which group gets to be plain `car_paint.dds`.
		mutable char detailTexture[32] = { 0 };

		//A CARBON (or aramid) PAINT rather than a paint colour: Automation's fibre paint shader,
		//which arrives as a material named AramidFibre. Its weave rides in the detail map, and it
		//is kept out of the paint shop, whose entry would replace the weave with a flat colour.
		mutable bool fibre = false;

		//Which mat_N.dds this material ended up pointing at. Materials with the same flat
		//tint share one, which is what lets the paint shop offer a car's palette rather than
		//one entry per material. -1 until the model has been written.
		mutable int textureIndex = -1;

		//A brake rotor, which gets AC's own ksBrakeDisc shader. Set on a CLONE of whatever
		//material the disc arrived with, never on the shared one - the same cast iron is
		//used elsewhere on the car and it should not start glowing too.
		bool brakeDisc = false;

		//Goes on ksTyres, AC's own tyre shader. Set on a CLONE, so anything else sharing
		//the tyre's material is left where it was.
		bool tyre = false;

		//The carbon weave, from the clear coat bottom normal map. A TILED detail normal, so
		//it goes in txNormalDetail and never in txNormal - see the note in the writer.
		const AuCarExpTexture* weaveTexture = nullptr;

		//The diffuse is a SINGLE CHANNEL secondary standing in for a missing primary. Such a
		//map is a multiplier on the tint, not a grain to be normalised against it.
		bool diffuseIsMask = false;

		//Cutouts. Automation does not punch holes in the body geometry - it alpha-tests
		//them away against an opacity map, which is how a vent or a light aperture appears
		//to go through the panel. AC does the same thing with the ksPerPixelAT shader, so
		//the hole survives if the map comes across.
		bool alphaTest = false;
		float alphaRef = 0.5f;

		//Held as a pointer, not copied: Automation fills texture pixels on worker threads
		//and they are only guaranteed complete once EndExport has been called.
		const AuCarExpTexture* opacityTexture = nullptr;
		AuCarExpPixelChannel opacityChannel = AuCarExpPixelChannel_A;
		float opacityMultiplier = 1.0f;

		//The stamp map is the OTHER cutout mechanism, and the one that actually makes a
		//grill see-through. It is a single car-wide texture whose R, G, B and A channels
		//each hold one layer, and this material's layer is stampChannel. Two things about
		//it are the opposite of the opacity map: the values are TRANSPARENCY, so 255 means
		//fully see-through, and it is addressed by the mesh's SECOND UV set.
		bool stamped = false;
		int stampChannel = -1;

		//This material's own layer was empty in its patch, so the cumulative (blue) one
		//was used instead - reported, because it means Automation put the cut somewhere
		//other than where the material said to look.
		//The tiled pattern was rendered into the stamp's uv1 space so one texture could
		//carry both it and the cut - the case a single uv set cannot otherwise express.
		mutable bool stampBaked = false;

		//Set when Automation says its stamp layer should win over any other alpha source.
		//Without honouring this the stamp overrode every decal's own opacity map and all
		//the lettering vanished.
		bool stampPriority = false;

		//Resolved at WRITE time, once texture pixels are valid: is the STAMP the mask this
		//material uses? It decides both which mask the texture is built from and which UV
		//set its vertices ship, so it is settled in one place and read from there.
		mutable bool useStamp = false;

		//Its normal map was baked into stamp space alongside the diffuse - see the note there
		mutable bool normalBaked = false;

		//HOW MUCH FLAKE THIS PAINT CARRIES, 0 to 2 on Automation's own scale, matched to the
		//paint by tint - see PaintFlakes in the script and ApplyPaintFlakes in the manager.
		//It rides in the diffuse's alpha, which is the amount; the pattern is shared.
		mutable float flake = 0.0f;

		//HOW SHINY AUTOMATION SAYS THIS PAINT IS, and how rough - its `Base Shininess` and
		//`editable_Roughness`, matched by tint the same way the flake is. Negative means the
		//paint said nothing, which is what every non-paint material carries.
		//
		//They are Automation's own numbers on a scale nobody here knows, so they are used
		//RELATIVELY - see the exponent in the paint's property block - and printed raw in the
		//geometry report so the scale can be read off a real car.
		mutable float shine = -1.0f;
		mutable float rough = -1.0f;

		//AND AUTOMATION'S OWN CLEAR COAT ROUGHNESS, straight off the material rather than matched
		//to a paint by colour - `GetClearCoatRoughness()`, which the SDK has always offered and
		//nothing here read until 2026-09-22. Zero means the material did not say.
		mutable float clearCoat = 0.0f;

		//What those two did to this material's highlight, for the geometry report
		mutable char glossNote[64] = "";

		//Automation says this surface is meant to be seen from both sides - the body shell
		//used as the inside of an A, B or C pillar, a fabric, a thin panel.
		//
		//kn5 has nowhere to say that: a material is name, shader, blend mode, alphaTested,
		//depthMode, properties and slots, and none of those control culling. Kunos never
		//needs it because their models have real thickness - a pillar has a separate inner
		//surface - while Automation's body is a single shell. So the only route is the one
		//a modeller would take by hand: ship the triangles a second time, wound the other
		//way. Checked first that Kunos does not already do this - across two cars not one
		//mesh has duplicated reversed triangles.
		bool twoSided = false;

		//How far Automation blends the diffuse MAP toward the flat tint: 0 keeps the map as
		//it is, 1 throws it away entirely and uses the colour.
		//
		//Ignoring this is what turned anodised metal and aluminium into noise. Their maps
		//are a fine grain meant to sit at a few percent over the tint, not to BE the
		//surface, so using them raw renders the grain at full strength.
		float diffuseLerp = 0.0f;

		//Automation's normal map, where it has one. 47 of 111 materials on a real car carry
		//one, and it is the only other map worth having: roughness turned up on 7 and
		//metallic on 2, while 57 materials have no maps at all and are correct as flat
		//colour. It goes out untouched - AC reads the same compressed formats Automation
		//stores, so the blocks are wrapped in a DDS header rather than decoded and re-encoded.
		const AuCarExpTexture* normalTexture = nullptr;

		//AUTOMATION'S OWN SURFACE, per material: the scalar beside the roughness, metallic,
		//specular and normal slots. Proven 2026-10-28 against BeamNG's export of the same car -
		//its roughnessFactor, metallicFactor and normalMapStrength ARE these numbers. -1 means
		//not handed over. A textured roughness slot makes autoRough a multiplier of a map
		//nothing here reads, so it is flagged rather than trusted.
		float autoRough = -1.0f;
		float autoMetal = -1.0f;
		float autoSpec = -1.0f;
		bool roughTextured = false;
		float normalStrength = 1.0f;

		//THE MAPS BEHIND THOSE SCALARS, and which channel each lives in (the SDK's
		//AuCarExpPixelChannel: 0 A, 1 R, 2 G, 3 B). Their pixels are only complete at EndExport,
		//so the writer reads them, as it does every texture. Found 2026-10-28 on 14 materials
		//(roughness), 7 (metallic) and 4 (ambient occlusion) across the exported fleet.
		const AuCarExpTexture* roughTexture = nullptr;
		int roughChannel = 0;
		const AuCarExpTexture* metalTexture = nullptr;
		int metalChannel = 0;
		const AuCarExpTexture* aoTexture = nullptr;
		int aoChannel = 0;
		float aoMultiplier = 1.0f;

		//The material's own colour map. Where a diffuse alpha carries real detail - a
		//grille's honeycomb, a mesh vent - it is the cutout, and it beats the stamp,
		//because the stamp only ever holds the outline where the fixture meets the body.
		const AuCarExpTexture* diffuseTexture = nullptr;

		//Why this material ended up with a real texture or a flat swatch. Two thirds of the
		//materials on a real car come out flat, and "no texture at all" and "a texture we
		//could not read" need completely different work, so the report has to separate them.
		//Room for the resulting average as well as the input one. strcat_s does not
		//truncate on overflow, it kills the process, so this is sized with slack.
		mutable char diffuseNote[96] = "no map";

		//Which shading set this material was given, for the report
		//TWENTY-FOUR, AND THE TWELVE IT REPLACES CRASHED THE EXPORT.
		//
		//This held exactly "brightmetal" - eleven characters and the terminator, with not one
		//byte spare. Adding a shade class called "brushedmetal", one letter longer, killed
		//Automation: strcpy_s does not truncate on overflow, it invokes the invalid-parameter
		//handler, which terminates the process. A whole export died for a single character.
		//
		//The copy below is now bounded rather than fatal, so the next long name degrades
		//instead of taking the export with it, and twenty-four leaves real room first.
		mutable char shadeClass[24] = "default";

		//Which of the OTHER maps Automation offers this material. Three quarters of the
		//materials on a real car have no diffuse map at all and are correct as flat
		//colour; what they are missing is the carbon weave, the tyre tread, the machining
		//grain, and all of that lives in these. Recorded so it is known whether they exist
		//before any work is done to carry them across.
		//Sized for ALL of them. Eleven slots with their dimensions runs to about 143
		//characters, and strcat_s does not truncate on overflow - it kills the process,
		//which would take Automation down mid-export.
		char otherMaps[256] = "";

		//Filled in by the writer so the report can say where each cutout actually came
		//from, instead of it having to be inferred from how the car looks
		//16, not 8. "stampVsMap" is eleven bytes with its terminator and strcpy_s does not
		//truncate on overflow - it aborts the process, which is exactly how this crashed
		//Automation mid-export. Long enough for any label that belongs here.
		mutable char maskSource[16] = "none";
		mutable unsigned int maskCutPixels = 0;
		mutable unsigned int maskTotalPixels = 0;

		//How much each of the four stamp layers cuts inside THIS material's own patch.
		//The layer index is documented only as "one of the R, G, B or A channels", so if
		//the mapping is off the right answer shows up as another column being the non-zero
		//one, consistently, across every stamped material.
		mutable unsigned int stampProbe[4] = { 0, 0, 0, 0 };

		//When a stamp mask is cropped to this material's own patch, the rectangle it was
		//cropped to - so its vertices' second uv set can be remapped onto the smaller
		//texture. Full 0..1 means no crop.
		mutable float cropU0 = 0.0f, cropV0 = 0.0f, cropU1 = 1.0f, cropV1 = 1.0f;

		//Both of Automation's other tints, for the report only. A material flagged IsPaint
		//does not necessarily mean its tint IS the colour: the mirror came through as
		//00FFFF, which is placeholder cyan rather than the black it is meant to be, so
		//where the real colour lives has to be measured rather than assumed.
		//Automation's own tint word, kept so two materials that differ only in colour are
		//not treated as the same material
		unsigned int rawTint = 0;
		unsigned int secondaryTint = 0;
		unsigned int emissiveTint = 0;

		//How strongly it glows, as Automation scales it (SDK interface 32). 1 is plain.
		float emissiveMultiplier = 1.0f;

		//Straight off the SDK, for the report - paint materials may not want their tint
		//used as a colour at all
		bool isPaint = false;
		bool isBodyPaint = false;

		//WHAT KIND OF LAMP THIS IS, straight from Automation. AuCarExpLightType, stored as an
		//int so this header stays free of the SDK. -1 means the SDK said None, or the material
		//was never asked.
		//
		//This is the ONLY dependable source. Lamp fixtures share generic materials and
		//builders reuse housings freely - a tail light housing is often used for a headlight -
		//so neither the mesh name nor the fixture type nor the position can be trusted.
		int lightType = -1;

		//WHAT AUTOMATION SAYS THE LAMP EMITS, which is a different field from the
		//tint and was never read. Kept as the raw packed colour; 0 means it was
		//never asked for.
		unsigned int lightColour = 0;
	};

	//A whole car model. Empty parts means fall back to the placeholder box.
	struct Model
	{
		std::vector<Material> materials;
		std::vector<MeshPart> parts;

		//The real rims, tyres and brakes, one list per corner in LF, RF, LR, RR order.
		//
		//Kept apart from `parts` because these hang off the WHEEL_xx dummies rather than
		//sitting in the body's space: AC drives those nodes itself, so a wheel has to
		//arrive in its OWN space, centred on the hub. Automation already hands them over
		//that way - the front tyre measures Y -0.3075..0.3075 about its own origin - so
		//they are captured with no transform applied at all.
		//
		//Empty means Automation sent no wheel geometry - see wheelsRequested for what that
		//is taken to mean.
		std::vector<MeshPart> wheels[4];

		//Did the user ASK for the car's own wheels? It decides what an empty `wheels` means.
		//
		//With the Detailed Wheels box UNTICKED the meshes are never captured, and plain
		//cylinders are exactly what was asked for. With it TICKED and nothing arriving, the
		//car genuinely has no wheels - a hovercar, or one whose wheels are modelled as body
		//fixtures - and cylinders are the wrong answer twice over: they are not its wheels,
		//and on a hovercar they float beside it looking like a bug. Nothing is drawn then;
		//the WHEEL_xx node still exists, so the physics and the graphics stay bound.
		bool wheelsRequested = true;

		//Suspension, one list per corner in the same order. These hang off the SUSP_xx
		//dummies rather than the WHEEL_xx ones: AC turns the wheel nodes and leaves these
		//alone, which is what stops a wishbone spinning with the tyre.
		std::vector<MeshPart> susp[4];

		//AND THE PART OF IT THAT SWINGS WITH THE WHEEL - see SplitSuspensionForTravel.
		//
		//Automation's suspension is one rigid assembly per corner, so nothing here can hang on
		//SUSP_xx: that node is dragged about by the wheel and the assembly's inboard mounts
		//would go with it. What CAN move is the assembly turning about those mounts, which is
		//what a suspension does, and that is a node of its own with a script on it.
		//
		//These are in the SUSPARM_xx node's space - measured from `suspArmPivot`, which is
		//where that node sits in the body's - and everything else stays on BODY.
		std::vector<MeshPart> suspArm[4];

		//Where that node sits, the axis it turns about, and how far the outboard edge is from
		//the axis, in metres. The script needs the reach to turn a wheel's travel into an angle.
		float suspArmPivot[4][3] = { { 0.0f } };
		float suspArmAxis[4][3] = { { 0.0f } };
		float suspArmReach[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

		//AND THE COILOVER, TAKEN OUT OF THAT - see SplitCoilover. Swinging rigidly with the arm,
		//a spring and damper just moved about instead of compressing (reported 2026-09-26).
		//Three nodes a corner, all children of BODY, each with its local Y along the coilover
		//pointing up (coilX/Y/Z are those axes in the body's space, rows as Basis writes them):
		//
		//    COILTOP_xx   the top half         pinned at the top mount, turns to aim at the bottom
		//    COILBOT_xx   the bottom half      rides the arm, turns to aim at the top
		//    SPRING_xx    the spring           hangs from its top end and is SCALED along Y
		//
		//These parts are still in the BODY's space here; the writer rebases each set into its
		//node's frame. A corner with no coilover leaves all three empty.
		std::vector<MeshPart> coilTop[4];
		std::vector<MeshPart> coilBottom[4];
		std::vector<MeshPart> coilSpring[4];

		float coilTopAt[4][3] = { { 0.0f } };
		float coilBottomAt[4][3] = { { 0.0f } };
		float coilSpringAt[4][3] = { { 0.0f } };
		float coilX[4][3] = { { 0.0f } };
		float coilY[4][3] = { { 0.0f } };
		float coilZ[4][3] = { { 0.0f } };

		//The spring's own length along the axis, which is what the script scales
		float coilSpringLength[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

		//One per car, handed over by SetStampTexture before any mesh arrives. Held as a
		//pointer because its pixels are not final until EndExport.
		const AuCarExpTexture* stampTexture = nullptr;

		bool IsValid() const { return !parts.empty(); }
	};

	//Writes real geometry, with the wheel and suspension dummies alongside it exactly as
	//the placeholder does - AC needs those whatever the body looks like.
	static bool WriteCarModel(const wchar_t* fullFilename, const Model& model,
		const Geometry& geometry, const Bounds& bounds);

	//DOES THIS MATERIAL NAME DESCRIBE A DIRECTIONAL FINISH?
	//
	//Exposed rather than kept private because two files need the same answer for opposite
	//reasons: ShadeClassOf gives these their own shade row, and the uv re-projection has to
	//STOP squaring their tiling. A second copy of the keyword list in the other file would
	//have drifted the first time one of them gained a keyword, which is a mistake this
	//exporter has already made more than once.
	static bool IsBrushedFinish(const std::string& materialName);

	//Is this shade class one of the metal family? Takes the CLASS, where IsBrushedFinish
	//above takes the material NAME. Exposed for the same reason: this list existed in four
	//places, and the fourth - the paint-shop grouping in ExportManager - was silently missed
	//when a fourth metal class was added, so brushed metal quietly dropped out of the paint
	//shop. Two of the three copies had already been wrong at least once before that.
	static bool IsMetalClass(const char* shadeClass);

	//How much of this surface the body's stamp, on the material's own layer, would cut away
	//(0..1), sampled at its vertices through their second uv set. -1 when it cannot be read.
	static float StampCutFraction(const AuCarExpTexture* stamp, int stampChannel,
		const MeshPart& part);
};
