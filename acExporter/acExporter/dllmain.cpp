/************************************************* *
** Copyright(c) 2019 -- Camshaft Software PTY LTD
** All Rights Reserved
************************************************** */


#include "stdafx.h"

#include "..\Include\AuCarExportDLL.h"
#include "Version.h"
#include <string>





//Geometry gate. The physics files are the whole job for now, and leaving the SDK
//example's mesh and texture dump switched on writes about 100 MB and 340 files per
//export - 305 OBJs and 28 textures - which buries the handful of files we care about.
//The code below stays wired up, so flipping this back on is all that is needed when
//the model pipeline starts.
static const bool EXPORT_GEOMETRY = false;


//AC's car list draws previews at 1024x575, and anything else gets letterboxed or
//stretched by the launcher rather than cropped.
static const unsigned int PREVIEW_IMAGE_WIDTH = 1024;
static const unsigned int PREVIEW_IMAGE_HEIGHT = 575;

//Automation treats this as the HORIZONTAL field of view in degrees - established while
//fixing csvExporter's preview, where reading it as vertical was not self-consistent
//against a measured render. Around 26 degrees is a mild telephoto, which is what car
//photography uses; a wider angle bows the body outwards at the near corner.
static const float PREVIEW_HORIZONTAL_FOV = 26.0f;

//Where the camera sits, as angles about the car. Azimuth is measured from dead ahead, so 0
//is a nose-on shot and 90 a pure profile - 55 gives the three-quarter AC's own previews use.
//Elevation is above the car's waist.
static const float PREVIEW_AZIMUTH = 55.0f;
static const float PREVIEW_ELEVATION = 13.0f;

//WHICH SIDE OF THE CAR THE CAMERA STANDS ON, and it was the wrong one until 2026-09-16.
//
//The angle was right and the side was not, so every exported car sat MIRRORED against the
//rest of the list: ours pointed its nose to the LEFT of frame and showed one flank, while
//AC's own previews point the nose RIGHT and show the other. Checked against Kunos' own
//renders rather than assumed - ks_mazda_mx5_cup is the clearest.
//
//A sign rather than a negative azimuth on purpose: the framing maths below multiplies the
//car's length by sin(azimuth) to work out how much of the frame it fills, and a negative
//sine there makes the apparent width negative and the fit distance nonsense. Only the
//camera's X offset should flip.
static const float PREVIEW_SIDE = -1.0f;

//Breathing room around the car so nothing sits hard against an edge
static const float PREVIEW_FIT_MARGIN = 1.12f;


//Gets the plugin name, to be displayed in the drop-down list of available plugins
AuCarExpErrorCode AuCarExportDLL::GetExporterName(AuCarExpArray<wchar_t>& name, wchar_t const* locale)
{
	//A product name, so it is not translated. The locale argument is ignored.
	wcscpy_s(name.GetData(), name.GetCount(), L"Assetto Corsa");

	return AuCarExpErrorCode_Success;
}

//Gets the plugin version number
//This is for display in the UI only (to help when users report bugs, etc.). Automation does nothing else with this information.
AuCarExpErrorCode AuCarExportDLL::GetExporterVersion(unsigned int* VersionNumber)
{
	//See Version.h: Automation takes a number, so 0.2.0 shows as 200.
	*VersionNumber = ACEXPORTER_VERSION_NUMBER;

	return AuCarExpErrorCode_Success;
}

AuCarExpErrorCode AuCarExportDLL::GetExportDirectory(AuCarExpArray<wchar_t>& retDir)
{
	AuExpManager::CreateInstance();

	//tell Automation which directory the plugin will be exporting files to (so this can be displayed in a message to the user):
	std::wstring ExportDirectory;
	const AuCarExpErrorCode status = AuExpManager::Instance()->GetExportDirectory(ExportDirectory);

	wcscpy_s(retDir.GetData(), retDir.GetCount(), ExportDirectory.c_str());
	

	return status;
}


//Gets the number of user-supplied strings that the plugin will be requesting
AuCarExpErrorCode AuCarExportDLL::GetRequiredStringDataCount(unsigned int* retCount)
{
	*retCount = ExporterStringData_Count;

	return AuCarExpErrorCode_Success;
}

//Gets the user-supplied string information
AuCarExpErrorCode AuCarExportDLL::GetRequiredStringData(AuCarExpArray<AuCarExpUIStringData>& stringData, wchar_t const* locale)
{
	if (stringData.GetCount() != ExporterStringData_Count)
	{
		//Automation has not given us the number of items we asked for
		//(this should never happen)
		return AuCarExpErrorCode_UnknownError;
	}

	//Automation expands [PlayerName], [PlatformName] and [TrimName] in these defaults
	//before handing them back, which is the only route the company name has into a
	//plugin - it is not anywhere in the Lua's CarInfo, and GetCarName() carries only
	//the platform and trim.
	wcscpy_s(stringData[ExporterStringData_Brand].Label, L"Brand");
	wcscpy_s(stringData[ExporterStringData_Brand].ToolTip,
		L"The manufacturer AC groups the car under, and the name on its badge.");
	wcscpy_s(stringData[ExporterStringData_Brand].Value, L"[PlayerName]");

	//AUTOMATION DOES NOT KNOW HOW FAR THE STEERING WHEEL TURNS.
	//
	//It is not in the API dump - the only steering thing there is PowerSteering.Name, the
	//assistance type. BeamNG's export carries 302.34 degrees for this car, but that is
	//Camshaft's own MODEL and not a measurement: their Lua computes it as a lerp over front
	//axle weight, and even that line is commented out in favour of a flat 450.
	//
	//So there is no right answer to recover, only a convention - and the person who built
	//the car knows what they meant by it. The default is worked out from the front tyre
	//width, which is the one real constraint Automation does expose: a wide tyre fouls the
	//arch before a narrow one does, so it cannot turn as far.
	wcscpy_s(stringData[ExporterStringData_SteerLock].Label, L"Steering Lock");
	wcscpy_s(stringData[ExporterStringData_SteerLock].ToolTip,
		L"Degrees the steering wheel turns from centre to full lock - so 450 is a road car "
		L"with two and a half turns lock to lock, and 200 is a single-seater. Leave it on "
		L"auto to work it out from the front tyre width. Automation does not model this, so "
		L"whatever is here is a convention rather than a measurement.");
	wcscpy_s(stringData[ExporterStringData_SteerLock].Value, L"auto");

	//NAMING A DONOR BEATS ANY AMOUNT OF MATCHING. Automation can describe an engine but it
	//cannot record one, so every automatic choice here is a guess at which real car sounds
	//closest. Somebody who knows their own library will beat that guess every time.
	//AUTOMATION MODELS NEITHER TANK CAPACITY NOR ITS POSITION, so this was a flat 50 litres on
	//every car - a saloon and a single-seater alike. There is nothing to measure and no API to
	//read, only the number the person who built the car has in mind, so it is asked for.
	//
	//75 as the default because that is what the fleet does: across 113 cars with both keys,
	//MAX_FUEL runs p25 45, MEDIAN 70, p75 100 litres.
	wcscpy_s(stringData[ExporterStringData_FuelTank].Label, L"Fuel Tank (L)");
	wcscpy_s(stringData[ExporterStringData_FuelTank].ToolTip,
		L"Tank capacity in litres. Automation models neither the size of the tank nor where it "
		L"sits, so this is your number rather than a measurement - 45 is a small hatchback, 70 a "
		L"saloon, 100 a GT car with a long stint in mind. The car starts on a little under half "
		L"a tank, as most Assetto Corsa cars do.");
	wcscpy_s(stringData[ExporterStringData_FuelTank].Value, L"75");

	wcscpy_s(stringData[ExporterStringData_SoundDonor].Label, L"Sound Donor Car");
	wcscpy_s(stringData[ExporterStringData_SoundDonor].ToolTip,
		L"Folder name of an installed Assetto Corsa car whose engine sound this car should "
		L"borrow - ks_toyota_ae86, ferrari_458, and so on. Leave it on auto to pick one by "
		L"cylinder count, aspiration and rev range. Whatever is named here has to rev at "
		L"least as high as this engine does, because a bank has no sound authored above its "
		L"own top note; if it does not, the automatic choice is used instead and the report "
		L"says so. Nothing is copied out of a car you do not already own.");
	wcscpy_s(stringData[ExporterStringData_SoundDonor].Value, L"auto");

	//AUTOMATION'S FIXTURES ARE TESSELLATED AT EDITOR DETAIL, whatever size they are placed
	//at, so a badge shrunk to a few centimetres arrives carrying a body panel's triangles.
	//Measured across the fleet: 1,900 to 10,500 triangles per square metre of surface,
	//against 1,459 for a stock Abarth. Two millimetres is below what any screen resolves on
	//a car and takes a third off the worst of them.
	wcscpy_s(stringData[ExporterStringData_MeshDetail].Label, L"Mesh Detail");
	wcscpy_s(stringData[ExporterStringData_MeshDetail].ToolTip,
		L"Finest surface detail to keep, in millimetres. Automation models fixtures at the "
		L"detail they were drawn at rather than the size they end up, so cars can carry a "
		L"quarter of their triangles in features under a millimetre across that no screen "
		L"can show. 2 is invisible and takes about a third off a heavily decorated car; 3 "
		L"is still safe on track and worth trying if a car is very heavy; 0 turns it off. "
		L"A car that was already sensible loses almost nothing either way - the report says "
		L"what it removed.");
	wcscpy_s(stringData[ExporterStringData_MeshDetail].Value, L"2");

	wcscpy_s(stringData[ExporterStringData_FolderName].Label, L"Folder Name");
	wcscpy_s(stringData[ExporterStringData_FolderName].ToolTip,
		L"The folder the car is written into, below Documents\\Assetto Corsa Export.");
	wcscpy_s(stringData[ExporterStringData_FolderName].Value, L"[PlayerName] [PlatformName] [TrimName]");

	return AuCarExpErrorCode_Success;
}

//Gets the number of user-supplied booleans that the plugin will be requesting
AuCarExpErrorCode AuCarExportDLL::GetRequiredBoolDataCount(unsigned int* retCount)
{
	*retCount = ExporterBoolData_Count;

	return AuCarExpErrorCode_Success;
}

//Gets the user-supplied boolean information
//
//Automation draws a checkbox for each entry GetRequiredBoolDataCount asked for, so
//returning zero from that - which this did until now - means the settings never appear at
//all, however well filled in this function is. That is why the toggles were missing.
AuCarExpErrorCode AuCarExportDLL::GetRequiredBoolData(AuCarExpArray<AuCarExpUIBoolData>& boolData, wchar_t const* locale)
{
	if (boolData.GetCount() != ExporterBoolData_Count)
	{
		//Automation has not given us the number of items we asked for
		//(this should never happen)
		return AuCarExpErrorCode_UnknownError;
	}

	wcscpy_s(boolData[ExporterBoolData_Wheels].Label, L"Detailed wheels");
	wcscpy_s(boolData[ExporterBoolData_Wheels].ToolTip,
		L"Export the rims, tyres and brakes as designed, instead of plain cylinders. "
		L"Wheels are always on screen, so this is on by default.");
	boolData[ExporterBoolData_Wheels].Value = true;

	//The three below are invisible with the bonnet shut and the car on its wheels. Worth
	//having for a design that shows them off - an exposed engine, side exit pipes, a
	//visible spaceframe - and worth leaving out otherwise, because geometry nobody can
	//see still costs frames.
	wcscpy_s(boolData[ExporterBoolData_Engine].Label, L"Engine");
	wcscpy_s(boolData[ExporterBoolData_Engine].ToolTip,
		L"Export the engine. Only worth it if the bay is open or the engine is exposed - "
		L"otherwise it is thousands of triangles nobody will ever see.");
	boolData[ExporterBoolData_Engine].Value = false;

	wcscpy_s(boolData[ExporterBoolData_Exhaust].Label, L"Exhaust system");
	wcscpy_s(boolData[ExporterBoolData_Exhaust].ToolTip,
		L"Export the full exhaust run rather than just the tips. Worth it for side exit "
		L"pipes, or anything routed where it can be seen, and it is cheap - a few "
		L"thousand triangles under the car. On by default at the user's request; the "
		L"tips are bodywork and ship either way.");
	//ON, unlike the engine and chassis beside it. Enough of it shows under the back of
	//a car - and all of it on a side-exit system - that the default of hiding what
	//cannot be seen does not really apply here.
	boolData[ExporterBoolData_Exhaust].Value = true;

	wcscpy_s(boolData[ExporterBoolData_Chassis].Label, L"Chassis");
	wcscpy_s(boolData[ExporterBoolData_Chassis].ToolTip,
		L"Export the chassis structure. Worth it for an exposed spaceframe, or a car with "
		L"no bodywork over it.");
	boolData[ExporterBoolData_Chassis].Value = false;

	wcscpy_s(boolData[ExporterBoolData_TwoSided].Label, L"Two-sided surfaces");
	wcscpy_s(boolData[ExporterBoolData_TwoSided].ToolTip,
		L"Draw panels Automation marks two-sided from both sides, so the body shell still "
		L"reads as a surface when it serves as the inside of a pillar. Costs a second copy "
		L"of those triangles - turn it off if the car is heavy. Glass is never doubled.");
	boolData[ExporterBoolData_TwoSided].Value = true;

	wcscpy_s(boolData[ExporterBoolData_FloorPan].Label, L"Generate a floor");
	wcscpy_s(boolData[ExporterBoolData_FloorPan].ToolTip,
		L"Close the underside of the car with a flat floor. Automation's body is an open "
		L"shell, so without one a low camera looks up into the cabin and the interior shows "
		L"as pale patches under the car. Turn it off if the body already has a modelled "
		L"underside of its own.");
	boolData[ExporterBoolData_FloorPan].Value = true;

	wcscpy_s(boolData[ExporterBoolData_Brakes].Label, L"Brakes");
	wcscpy_s(boolData[ExporterBoolData_Brakes].ToolTip,
		L"Export the hub, disc and caliper behind each wheel. The disc gets AC's own "
		L"ksBrakeDisc shader, so it heats up and glows under braking, and CSP's brake disc "
		L"effects apply to it as well.");
	boolData[ExporterBoolData_Brakes].Value = true;

	wcscpy_s(boolData[ExporterBoolData_Suspension].Label, L"Suspension");
	wcscpy_s(boolData[ExporterBoolData_Suspension].ToolTip,
		L"Export the suspension arms. They hang off the SUSP nodes, so they follow the hub "
		L"up and down without spinning with the wheel. Visible through open wheels and in "
		L"replays.");
	boolData[ExporterBoolData_Suspension].Value = true;

	wcscpy_s(boolData[ExporterBoolData_BenchmarkTyre].Label, L"Benchmark tyre");
	wcscpy_s(boolData[ExporterBoolData_BenchmarkTyre].ToolTip,
		L"Add a second tyre compound, \"Standard Semi Slick\", identical on every car - the "
		L"same grip on a hot hatch as on a GT car, in this car's own tyre size. Useful for "
		L"comparing two cars without their tyres being part of the comparison. Off by "
		L"default because AI cars pick a compound at random from what the car offers, so "
		L"leaving it on puts part of the field on it in a race.");
	boolData[ExporterBoolData_BenchmarkTyre].Value = false;

	//AUTOMATION MODELS NO OCCUPANT, so there is nothing to export and the driver is a pose
	//borrowed wholesale from an installed car. A borrowed pose fits the car it came from,
	//not this one, so hands land through the wheel and legs through the bulkhead more often
	//than they land right - which is why this is the one mesh option defaulting to OFF.
	//An empty seat beats a driver sitting wrong.
	wcscpy_s(boolData[ExporterBoolData_Driver].Label, L"Driver");
	wcscpy_s(boolData[ExporterBoolData_Driver].ToolTip,
		L"Put a driver in the car. Automation does not model one, so the pose is copied from "
		L"a car you already have and is unlikely to fit without adjusting - which is why it "
		L"is off by default. With it off no driver3d.ini is written and the seat is simply "
		L"empty. Turn it on if you mean to correct the pose; the acTweaker driver app does "
		L"that inside the game.");
	boolData[ExporterBoolData_Driver].Value = false;

	wcscpy_s(boolData[ExporterBoolData_VertexAO].Label, L"Ambient occlusion (CSP)");
	wcscpy_s(boolData[ExporterBoolData_VertexAO].ToolTip,
		L"Bake soft shading into the car's creases, vents and panel gaps, so it does not look "
		L"evenly lit everywhere. Needs Custom Shaders Patch, which shows it; without CSP it does "
		L"nothing. Takes a second or two and is written beside the model as model.vao-patch.");
	boolData[ExporterBoolData_VertexAO].Value = true;

	wcscpy_s(boolData[ExporterBoolData_MetalInPaintShop].Label, L"Metal in the paint shop");
	wcscpy_s(boolData[ExporterBoolData_MetalInPaintShop].ToolTip,
		L"Offer the car's bare metal - rims, chrome, anodised trim - in Content Manager's "
		L"paint shop alongside the paint. Those entries carry the reflection, gloss and "
		L"specular controls, which are what make metal read as metal rather than as grey "
		L"paint, so it is the way to tune a wheel without re-exporting. Turn it off if the "
		L"metal already looks right and the extra entries are just clutter - this car offers "
		L"eight of them. Nothing about the model changes either way.");
	//OFF, at the user's request. A car can offer eight metal entries, which buries the
	//two or three paint ones a player actually came to the paint shop for. Turning it on
	//is a tuning step, not a default - and it changes nothing about the model, so a car
	//exported without it is not missing anything, only offering fewer sliders.
	boolData[ExporterBoolData_MetalInPaintShop].Value = false;

	return AuCarExpErrorCode_Success;
}


//ASKED BEFORE THE EXPORT STARTS (SDK interface 32): a heading and a message, and Automation
//shows them as an OK/Cancel dialog. Empty strings mean no dialog.
//
//Used the way the BeamNG exporter uses it - a warning that the car is already there and will be
//overwritten. Re-exporting over the top is the normal way to update a car, so this only says
//what is lost: changes made to the folder since, and Content Manager's LODs, which are made
//from the old model and go on showing it at a distance until regenerated.
//
//Runs before BeginExport, so it must not depend on Init. The manager is only borrowed for the
//export root; FolderNameFor is the same rule BeginExport uses, so it checks the same folder.
AuCarExpErrorCode AuCarExportDLL::GetDialogData(AuCarExpUIDialogData* retDialogData, wchar_t const* locale, const AuCarExpCarData* carData)
{
	if (retDialogData == nullptr || carData == nullptr)
	{
		return AuCarExpErrorCode_Success;
	}

	AuExpManager::CreateInstance();

	std::wstring folder;

	if (AuExpManager::Instance()->GetExportDirectory(folder) != AuCarExpErrorCode_Success)
	{
		return AuCarExpErrorCode_Success;
	}

	const std::wstring name = AuExpManager::FolderNameFor(carData);
	folder += L"\\";
	folder += name;

	const DWORD att = GetFileAttributesW(folder.c_str());

	if (att == INVALID_FILE_ATTRIBUTES || !(att & FILE_ATTRIBUTE_DIRECTORY))
	{
		return AuCarExpErrorCode_Success;
	}

	//Content Manager names its LODs <something>_lod_<letter>.kn5 beside the main model
	WIN32_FIND_DATAW found;
	const HANDLE lods = FindFirstFileW((folder + L"\\*_lod_*.kn5").c_str(), &found);
	const bool hasLods = lods != INVALID_HANDLE_VALUE;

	if (hasLods)
	{
		FindClose(lods);
	}

	std::wstring message = L"\"" + name + L"\" has been exported before. Exporting again "
		L"overwrites it, and anything changed in that car folder since - in acTweaker or by "
		L"hand - goes back to how this export writes it.";

	if (hasLods)
	{
		message += L"\n\nIt also has LODs made by Content Manager. They are built from the old "
			L"model and will keep showing it at a distance until you regenerate them.";
	}

	wcsncpy_s(retDialogData->Heading, AuCarExpUIDialogData::HEADING_STRING_LENGTH + 1,
		L"Overwrite this car?", _TRUNCATE);
	wcsncpy_s(retDialogData->Message, AuCarExpUIDialogData::MESSAGE_STRING_LENGTH + 1,
		message.c_str(), _TRUNCATE);

	return AuCarExpErrorCode_Success;
}

AuCarExpErrorCode AuCarExportDLL::BeginExport(const AuCarExpCarData* carData, AuCarExpArray<wchar_t>& retDir, unsigned int* retFlags)
{
	AuExpManager::CreateInstance();
	AuCarExpErrorCode error = AuExpManager::Instance()->Init(carData);

	//tell Automation which directory the plugin will be exporting files to (so this can be displayed in a message to the user):
	std::wstring ExportDirectory;
	AuExpManager::Instance()->GetExportDirectory(ExportDirectory);

	wcscpy_s(retDir.GetData(), retDir.GetCount(), ExportDirectory.c_str());
	

	//Ask Automation to hand the geometry over in the simplest form it can.
	//
	//DoNotAtlasTextures keeps every material on its own texture. Left atlased, three
	//separate text materials shared one 2048x2048 sheet, and each mesh then needs the
	//atlas UV rectangle from AuCarExpMaterial's AtlasData to find its own corner of it.
	//Without that the lettering samples whatever else is on the sheet, which is why the
	//door decals came out as garbled, repeated text.
	//
	//PreScaleUVs makes Automation bake each material's UV scale and offset into the mesh
	//UVs and clear them, so a vertex arrives ready to sample. That removes the second
	//place the same correction could be applied - or missed.
	*retFlags = AuCarExpExporterFlags_DoNotAtlasTextures | AuCarExpExporterFlags_PreScaleUVs;

	return error;
}

//Called after all data has been supplied to the export plugin, and all texture information has been finalised
AuCarExpErrorCode AuCarExportDLL::EndExport()
{
	//texture information is all good now, we can save the image files:
	AuExpManager::Instance()->SaveImages();

	AuExpManager::Instance()->SavePlaceholderModel();

	return AuCarExpErrorCode_Success;
}

//Called after EndExport(), to give the plugin the chance to finish any threaded operations that may still be running
AuCarExpErrorCode AuCarExportDLL::IsExportInProgress(bool* retInProgress)
{
	*retInProgress = false;//set to true if there are still threads running

	return AuCarExpErrorCode_Success;
}

//Called after the export has finished, and IsExportInProgress() has reported nothing in progress.
//There will be no further function calls for this export.
//All outstanding plugin-allocated memory should be cleaned up here
AuCarExpErrorCode AuCarExportDLL::FreeAllData()
{
	//de-allocate everything:
	AuExpManager::DestroyInstance();

	return AuCarExpErrorCode_Success;
}


//Export the car body mesh
AuCarExpErrorCode AuCarExportDLL::AddBodyMesh(AuCarExpMesh* mesh)
{
	//The shell of the car, without fixtures - one callback, one mesh, and the part that
	//most obviously is the car. First real geometry the exporter takes.
	AuExpManager::Instance()->CaptureMesh(mesh, "BODY");

	if (EXPORT_GEOMETRY) AuExpManager::Instance()->SaveMesh(mesh, L"car_body");

	return AuCarExpErrorCode_Success;
}

//Export a (single) fixture
AuCarExpErrorCode AuCarExportDLL::AddFixtureMeshes(const AuCarExpArray<AuCarExpMesh*>& meshes, bool isBreakable, const wchar_t* name, const bool isTowBar, const AuCarExpVector& towPosition)
{
	//Fixtures are everything bolted onto the shell - wings, mirrors, lights, cages, vents.
	//They arrive one group per fixture, already grouped by the part they belong to, and
	//unlike the body they are modelled about their own origin and placed by a matrix.
	//
	//isTowBar and the tow position are ignored: AC has no equivalent. isBreakable is
	//ignored too - AC's damage model works off named DAMAGE_ meshes, not arbitrary parts.
	for (unsigned int i = 0; i < meshes.GetCount(); i++)
	{
		AuExpManager::Instance()->CaptureFixture(meshes[i], name);

		if (EXPORT_GEOMETRY) AuExpManager::Instance()->SaveMesh(meshes[i], L"fixture");
	}

	return AuCarExpErrorCode_Success;
}

//InitSteamData USED TO BE EXPORTED HERE, an entry point the SDK never declared, copied because
//the BeamNG exporter had it. Automation called it from inside BeginExport, before the plugin's
//own BeginExport. Gone from the BeamNG exporter with SDK interface 32 (2026-12-17), so gone here.


//AN ENTRY POINT THE SDK DOES NOT DECLARE.
//
//Automation calls whatever a plugin exports, and the BeamNG exporter exports one more than
//the header describes: `dumpbin /EXPORTS AutomationCarExBNGx64.dll` lists AddEngineSamples,
//which no AUCAREXPORTDLL_FUNCTION in AuCarExportDLL.h ever declares. The payload class IS
//documented - AuCarExpSoundSample, in AuCarExport.h, carrying float PCM, a sample count and
//a rate - so the type is known and only the call was missing.
//
//This is how the car's OWN engine reaches an exporter. BeamNG's export of the test car ships
//31 RPM steps with a load variant each, 44.1 kHz mono float, straight out of Automation's
//engine simulator. Nothing here is synthesised.
//
//THE SIGNATURE IS INFERRED, from the disassembly of BeamNG's copy at RVA 0x2E10:
//
//    mov edi, edx      ; arg2, 32 bit  -> a count
//    mov rsi, rcx      ; arg1, pointer -> the samples
//
//Two arguments, a pointer and a count - not the AuCarExpArray& the documented calls take,
//which would arrive as a single pointer. Everything downstream of here treats that as a
//guess and checks before believing it; see CaptureEngineSamples.
extern "C"
{
	namespace AuCarExportDLL
	{
		__declspec(dllexport) AuCarExpErrorCode __cdecl AddEngineSamples(
			const void* samples, unsigned int count);
	}
}

AuCarExpErrorCode AuCarExportDLL::AddEngineSamples(const void* samples, unsigned int count)
{
	//GUARDED, because an entry point the SDK does not declare comes with no promise about
	//WHEN it is called. InitSteamData (removed, see above) proved that the hard way: Automation called it
	//before BeginExport, while Instance() was still null, and writing through it crashed the
	//game. Nothing says this one is different. It was the only other undeclared export still
	//dereferencing the manager unchecked.
	//
	//In practice it has never been called at all - every export report to date says
	//"engine samples offered by Automation: 0 (not called)".
	AuExpManager* const manager = AuExpManager::Instance();

	if (manager != nullptr)
	{
		manager->CaptureEngineSamples(samples, count);
	}

	//Success whatever happened. A sound dump is not worth failing an export over, and an
	//error code from an entry point the SDK does not document is not a thing to guess at.
	return AuCarExpErrorCode_Success;
}

//Export an engine mesh
AuCarExpErrorCode  AuCarExportDLL::AddEngineMesh(const AuCarExpMesh* mesh, const wchar_t* name)
{
	if (EXPORT_GEOMETRY) AuExpManager::Instance()->SaveMesh(mesh, L"engine");

	if (AuExpManager::Instance()->ExportEngine())
	{
		AuExpManager::Instance()->CaptureExtraMesh(mesh, "ENGINE");
	}

	return AuCarExpErrorCode_Success;
}

//Export an engine mesh whose mesh data is shared with another mesh
AuCarExpErrorCode  AuCarExportDLL::AddEngineMeshInstance(const AuCarExpMeshInstance* meshInstance)
{
	//An instance reuses another mesh's geometry at a second place - the other bank of a V,
	//a second turbo. The instance carries its own transform, while AuCarExpMesh::GetTransform
	//returns the base mesh's, so this is the one case the shared capture path cannot handle
	//as-is and the transform has to be handed over separately.
	if (meshInstance && meshInstance->BaseMesh && AuExpManager::Instance()->ExportEngine())
	{
		AuExpManager::Instance()->CaptureExtraMeshInstance(meshInstance->BaseMesh,
			"ENGINE", meshInstance->Transform);
	}

	return AuCarExpErrorCode_Success;
}

//Export an exhaust line
//meshes will include piping, catalytic converter, mufflers and exhaust tip fixture (if present)
//endsInOutlet: will be true if the line ends at an exhaust tip, false if it converges with another exhaust line
AuCarExpErrorCode  AuCarExportDLL::AddExhaust(const AuCarExpArray<AuCarExpMesh*>& meshes, const AuCarExpArray<AuCarExpVector>& points, bool endsInOutlet)
{
	//The PATH, always - it is free, and it is the only thing that finds the tailpipe on a car
	//whose exhaust is not a separate EFT_EXHAUST fixture. The meshes below are still gated by
	//the checkbox, because that is about geometry rather than about where the pipe ends.
	AuExpManager::Instance()->CaptureExhaustPath(points, endsInOutlet);


	for (unsigned int i = 0; i < meshes.GetCount(); i++)
	{
		if (EXPORT_GEOMETRY) AuExpManager::Instance()->SaveMesh(meshes[i], L"exhaust");

		if (AuExpManager::Instance()->ExportExhaust())
		{
			AuExpManager::Instance()->CaptureExtraMesh(meshes[i], "EXHAUST");
		}
		else
		{
			//The checkbox is about the SYSTEM - pipes, cat and silencer, all of it under the
			//car and invisible. The TIP is bodywork, and dropping it with the rest is why a
			//Group C car came out with no exhaust at all while plainly having twin pipes.
			AuExpManager::Instance()->CaptureExhaustTip(meshes[i], points);
		}
	}

	return AuCarExpErrorCode_Success;
}

//Set the driver and bonnet camera positions
AuCarExpErrorCode  AuCarExportDLL::AddCameraPositions(const AuCarExpCameraData& driverCam, const AuCarExpCameraData& bonnetCam)
{
	//The driver camera is the driver's EYE, handed over as data. It is the only piece of
	//cockpit placement that does not have to be inferred from geometry - and geometry
	//cannot do it, because a seat is an ordinary fixture that any mesh can serve as.
	AuExpManager::Instance()->SetCameras(driverCam.Position, driverCam.FoV,
		bonnetCam.Position, bonnetCam.FoV);

	return AuCarExpErrorCode_Success;
}

//Export a pair of wheels (either front or back), including the suspension meshes
AuCarExpErrorCode  AuCarExportDLL::AddWheelPair(const AuCarExpWheelData& wheelData, const bool isFront)
{
	//The tyre is the one mesh whose position relative to the ground is known without
	//being told: its lowest point IS the contact patch. That makes it the only reliable
	//way to find where Automation's model space puts the ground, which is what decides
	//how high the body sits. Everything else here was guesswork.
	AuExpManager::Instance()->MeasureTyre(wheelData.TyreMesh, wheelData.TyreDiameter, isFront);

	if (AuExpManager::Instance()->ExportWheels())
	{
		AuExpManager::Instance()->CaptureWheels(wheelData, isFront);
	}

	if (EXPORT_GEOMETRY) AuExpManager::Instance()->SaveMesh(wheelData.SuspensionMesh, isFront ? L"suspension_front" : L"suspension_");
	if (EXPORT_GEOMETRY) AuExpManager::Instance()->SaveMesh(wheelData.RimMesh, isFront ? L"rim_front" : L"rim_rear");
	if (EXPORT_GEOMETRY) AuExpManager::Instance()->SaveMesh(wheelData.TyreMesh, isFront ? L"tyre_front" : L"tyre_rear");

	for (int i = 0; i < 3; i++)
	{
		if (EXPORT_GEOMETRY) AuExpManager::Instance()->SaveMesh(wheelData.BrakeMeshes[i], isFront ? L"brake_front" : L"brake_rear");
	}

	return AuCarExpErrorCode_Success;
}

//Export the chassis meshes
AuCarExpErrorCode  AuCarExportDLL::AddChassis(const AuCarExpArray<AuCarExpMesh*>& meshes)
{
	for (unsigned int i = 0; i < meshes.GetCount(); i++)
	{
		if (EXPORT_GEOMETRY) AuExpManager::Instance()->SaveMesh(meshes[i], L"chassis");

		if (AuExpManager::Instance()->ExportChassis())
		{
			AuExpManager::Instance()->CaptureExtraMesh(meshes[i], "CHASSIS");
		}
	}

	return AuCarExpErrorCode_Success;
}

//Export the stamp map
//See Readme.txt for more information
AuCarExpErrorCode AuCarExportDLL::SetStampTexture(AuCarExpTexture* stampTexture)
{
	//This one texture carries every fixture cut-out on the car - four layers, one per
	//colour channel, each material picking its layer with GetStampMapIndex. It arrives
	//before any mesh does, so it is simply kept until the model is written.
	AuExpManager::Instance()->SetStampTexture(stampTexture);

	if (EXPORT_GEOMETRY) AuExpManager::Instance()->AddImage(stampTexture);

	return AuCarExpErrorCode_Success;
}




//Get render information required to generate a preview image
AuCarExpErrorCode AuCarExportDLL::GetPreviewImageData(unsigned int* retTextureWidth, unsigned int* retTextureHeight, float* retFOV)
{
	if (!retTextureWidth || !retTextureHeight || !retFOV)
	{
		return AuCarExpErrorCode_UnknownError;
	}

	*retTextureWidth = PREVIEW_IMAGE_WIDTH;
	*retTextureHeight = PREVIEW_IMAGE_HEIGHT;
	*retFOV = PREVIEW_HORIZONTAL_FOV;

	return AuCarExpErrorCode_Success;
}

//Get camera transform information required to generate a preview image
AuCarExpErrorCode AuCarExportDLL::GetPreviewTransformData(const AuCarExpVector* carMin, const AuCarExpVector* carMax, AuCarExpVector* retPosition, AuCarExpVector* retLookAt)
{
	if (!carMin || !carMax || !retPosition || !retLookAt)
	{
		return AuCarExpErrorCode_UnknownError;
	}

	//Y is up, Z runs the length of the car with +Z at the front, X runs across it
	const float carWidth = carMax->x - carMin->x;
	const float carHeight = carMax->y - carMin->y;
	const float carLength = carMax->z - carMin->z;

	const float degreesToRadians = 3.14159265f / 180.0f;

	const float azimuth = PREVIEW_AZIMUTH * degreesToRadians;
	const float elevation = PREVIEW_ELEVATION * degreesToRadians;

	const float sinAzimuth = sinf(azimuth);
	const float cosAzimuth = cosf(azimuth);
	const float sinElevation = sinf(elevation);
	const float cosElevation = cosf(elevation);

	//How wide and how tall the car looks from this angle. Across the frame we see the
	//length foreshortened by the azimuth plus a slice of the width; up the frame we see
	//the height plus a slice of whatever depth the elevation tips towards us.
	const float apparentWidth = carLength * sinAzimuth + carWidth * cosAzimuth;
	const float apparentDepth = carLength * cosAzimuth + carWidth * sinAzimuth;
	const float apparentHeight = carHeight * cosElevation + apparentDepth * sinElevation;

	const float tanHalfHorizontal = tanf(PREVIEW_HORIZONTAL_FOV * 0.5f * degreesToRadians);
	const float tanHalfVertical = tanHalfHorizontal *
		((float)PREVIEW_IMAGE_HEIGHT / (float)PREVIEW_IMAGE_WIDTH);

	//Stand back far enough for whichever axis is tighter, so the framing holds for a
	//hatchback and a limousine alike rather than being tuned to one body
	float distance = 0.0f;

	if (tanHalfHorizontal > 0.0f && tanHalfVertical > 0.0f)
	{
		const float distanceForWidth = (apparentWidth * 0.5f) / tanHalfHorizontal;
		const float distanceForHeight = (apparentHeight * 0.5f) / tanHalfVertical;

		distance = (distanceForHeight > distanceForWidth ? distanceForHeight : distanceForWidth);
		distance *= PREVIEW_FIT_MARGIN;
	}

	//Written this way so a NaN also fails the test and takes the fallback
	if (!(distance > 0.0f))
	{
		distance = (carLength > 0.0f) ? (carLength * 3.0f) : 10.0f;
	}

	//This callback is the only place the car's overall size reaches the plugin, so it is
	//captured here for the placeholder model written at the end of the export
	AuExpManager::Instance()->SetCarBounds(*carMin, *carMax);

	retLookAt->x = (carMin->x + carMax->x) * 0.5f;
	retLookAt->y = (carMin->y + carMax->y) * 0.5f;
	retLookAt->z = (carMin->z + carMax->z) * 0.5f;

	//Sit the car slightly low in the frame, the way a showroom shot does
	retLookAt->y -= 0.06f * carHeight;

	*retPosition = *retLookAt;

	//PREVIEW_SIDE is what puts the nose to the right of frame, the way AC's own previews do
	retPosition->x += distance * cosElevation * sinAzimuth * PREVIEW_SIDE;
	retPosition->y += distance * sinElevation;
	retPosition->z += distance * cosElevation * cosAzimuth;

	return AuCarExpErrorCode_Success;
}

//Export the generated preview image for the car
AuCarExpErrorCode AuCarExportDLL::AddPreviewImage(AuCarExpTexture* image)
{
	//Not AddImage - that path names the file after the render target and writes a PNG
	//beside the data folder. AC wants it at ui\preview.jpg.
	AuExpManager::Instance()->SetPreviewImage(image);

	return AuCarExpErrorCode_Success;
}




AuCarExpErrorCode AuCarExportDLL::AddLuaFloatData(const AuCarExpArray<AuCarExpLuaFloatData>& Data)
{
	return AuCarExpErrorCode_Success;
}

//Values the Lua works out and the C++ needs. Only one so far: the engine's capacity, which
//picks which car's sound bank gets borrowed - see AuExpManager::CopyDonorSound.
AuCarExpErrorCode AuCarExportDLL::AddLuaStringData(const AuCarExpArray<AuCarExpLuaStringData>& Data)
{
	for (unsigned int i = 0; i < Data.GetCount(); i++)
	{
		const AuCarExpLuaStringData& item = Data[i];

		if (item.Buffer == nullptr || item.BufferSize <= 0)
		{
			continue;
		}

		if (wcscmp(item.ValueName, L"AC_EngineLitres") == 0)
		{
			AuExpManager::Instance()->SetEngineLitres((float)_wtof(item.Buffer));
		}
		else if (wcscmp(item.ValueName, L"AC_EngineRPMLimit") == 0)
		{
			AuExpManager::Instance()->SetEngineRpmLimit((float)_wtof(item.Buffer));
		}
		//Text, not a number - the report wants the breakdown as well as the figure, since
		//"0.88 assumed" and "0.9700 gearbox x 0.9200 diff" mean very different things
		else if (wcscmp(item.ValueName, L"AC_DrivetrainEfficiency") == 0)
		{
			AuExpManager::Instance()->SetDrivetrainEfficiency(item.Buffer);
		}
		else if (wcscmp(item.ValueName, L"AC_EngineTurbo") == 0)
		{
			AuExpManager::Instance()->SetEngineTurbo(item.Buffer[0] == L'1');
		}
		else if (wcscmp(item.ValueName, L"AC_EngineCylinders") == 0)
		{
			AuExpManager::Instance()->SetEngineCylinders(_wtoi(item.Buffer));
		}
		else if (wcscmp(item.ValueName, L"AC_EngineCylindersFrom") == 0)
		{
			AuExpManager::Instance()->SetCylindersFrom(item.Buffer);
		}
	}

	return AuCarExpErrorCode_Success;
}

AuCarExpErrorCode AuCarExportDLL::AddLuaFiles(const AuCarExpArray<AuCarLuaDataFile>& Data)
{
	const int fileCount = (int)Data.GetCount();

	for (int i = 0; i < fileCount; i++)
	{
		AuExpManager::Instance()->SaveLuaFile(Data[i].FileName, Data[i].Buffer, Data[i].BufferSize);
	}

	return AuCarExpErrorCode_Success;
}



AuCarExpErrorCode AuCarExportDLL::GetLuaFileCount(unsigned int* fileCount)
{
	//IOHelper::WriteLog("AuCarExportDLL::GetLuaFileCount");
	*fileCount = 1;

	return AuCarExpErrorCode_Success;
}



//THE SCRIPT AS AUTOMATION GETS IT: the embedded acExporter.lua with @@EXPORTER_VERSION@@
//replaced by Version.h's string, so every file the script writes can say which build made it.
//Both functions below go through this, so the length Automation allocates for is the length
//of the text it is then handed - the token and the version are not the same length.
//
//DECODED AS UTF-8, not widened a byte at a time. The old copy assigned each `char` to a
//`wchar_t`, and a signed char past 127 sign-extends: a degree sign or a dash in the script
//would have reached Automation as U+FFC2 U+FFB0. The script is pure ASCII today and
//tools/test_version.py keeps it that way, since what Automation does with anything past ASCII
//is not something that can be checked from here - but if one slips in it now arrives as itself.
static bool LuaSource(std::wstring& wide)
{
	std::string text;

	HMODULE module = GetModuleHandle(PROJECT_FILENAME);
	HRSRC hRes = FindResource(module, MAKEINTRESOURCE(IDR_LUA_FILE), TEXT("BINARY"));

	if (!hRes)
	{
		return false;
	}

	const unsigned int size = SizeofResource(module, hRes);
	HGLOBAL hResourceLoaded = LoadResource(module, hRes);
	const char* data = (const char*)LockResource(hResourceLoaded);

	if (!data)
	{
		return false;
	}

	text.assign(data, size);
	UnlockResource(hResourceLoaded);

	const std::string token = "@@EXPORTER_VERSION@@";
	const std::string version = ACEXPORTER_VERSION_STRING;

	for (size_t at = text.find(token); at != std::string::npos; at = text.find(token, at + version.size()))
	{
		text.replace(at, token.size(), version);
	}

	wide.clear();

	if (text.empty())
	{
		return true;
	}

	const int chars = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);

	if (chars <= 0)
	{
		return false;
	}

	wide.resize((size_t)chars);
	MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), &wide[0], chars);

	return true;
}

AuCarExpErrorCode AuCarExportDLL::GetLuaFileLength(unsigned int* retLength, unsigned int FileNum)
{
	*retLength = 0;

	std::wstring text;

	if (FileNum != 0 || !LuaSource(text))
	{
		return AuCarExpErrorCode_UnknownError;
	}

	*retLength = (unsigned int)text.size() + 1;//size in chars (what we need) is the byte size. We add one for a null terminator

	return AuCarExpErrorCode_Success;
}

AuCarExpErrorCode AuCarExportDLL::GetLuaFile(AuCarExpArray<wchar_t>& stringBuffer, unsigned int FileNum)
{
	if (!stringBuffer.GetData())
	{
		return AuCarExpErrorCode_UnknownError;
	}

	std::wstring text;

	if (FileNum != 0 || !LuaSource(text))
	{
		return AuCarExpErrorCode_UnknownError;
	}

	const unsigned int size = (unsigned int)text.size();

	//TOO SMALL IS AN ERROR. It used to return Success with nothing copied, leaving Automation
	//to run whatever was in its buffer.
	if ((size + 1) > stringBuffer.GetCount())
	{
		return AuCarExpErrorCode_UnknownError;
	}

	for (unsigned int i = 0; i < size; i++)
	{
		stringBuffer[i] = text[i];
	}

	stringBuffer[size] = L'\0';

	return AuCarExpErrorCode_Success;
}
