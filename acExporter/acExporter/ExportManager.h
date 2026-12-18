/************************************************* *
** Copyright(c) 2021 -- Camshaft Software PTY LTD
** All Rights Reserved
************************************************** */

#pragma once

#include <set>

#include "acExporter.h"
#include "Kn5Writer.h"
#include "VaoBake.h"

//The settings the plugin asks Automation for, in the order they appear in its UI.
//Automation expands [PlayerName], [PlatformName] and [TrimName] in the defaults.
enum ExporterStringData
{
	ExporterStringData_Brand = 0,
	ExporterStringData_FolderName,
	ExporterStringData_SteerLock,
	ExporterStringData_SoundDonor,
	ExporterStringData_MeshDetail,
	ExporterStringData_FuelTank,

	ExporterStringData_Count
};


//The checkboxes, in the order they appear in Automation's UI.
//
//These gate the meshes that are not part of the car's outline: an engine, an exhaust
//system and a chassis are usually invisible with the bonnet shut, and shipping geometry
//that only costs frames is not worth it. Anything that cannot be seen while driving
//defaults to OFF.
enum ExporterBoolData
{
	ExporterBoolData_Wheels = 0,
	ExporterBoolData_Engine,
	ExporterBoolData_Exhaust,
	ExporterBoolData_Chassis,
	ExporterBoolData_TwoSided,
	ExporterBoolData_FloorPan,
	ExporterBoolData_Brakes,
	ExporterBoolData_Suspension,
	ExporterBoolData_MetalInPaintShop,
	ExporterBoolData_BenchmarkTyre,
	ExporterBoolData_Driver,
	ExporterBoolData_VertexAO,

	ExporterBoolData_Count
};

class AuExpManager
{
public:

	static AuExpManager* Instance() { return s_Instance; }
	static void CreateInstance() { if (!s_Instance) s_Instance = new AuExpManager(); }
	static void DestroyInstance() { delete s_Instance; s_Instance = nullptr; }


	AuCarExpErrorCode Init(const AuCarExpCarData* carData);

	//The tyres' share of the body's rake, in metres of rear-over-front - see the note on it
	float TyreRakeHeight() const;

	//The folder this car exports into, cleaned for Windows - shared by Init and GetDialogData
	static std::wstring FolderNameFor(const AuCarExpCarData* carData);

	//Automation's "high resolution" export flag (SDK interface 32), for the report
	bool m_HighResolution = false;

	//Getting pixel data is a threaded operation within Automation, which means that we should not assume pixel data within these textures is complete until EndExport() is called
	//So what we do is save the reference and save to file at the end of the export
	void AddImage(const AuCarExpTexture* texture);
	void SaveImages();

	//The preview is held rather than written, for the same reason as the images above -
	//its pixels are not finished until the export ends. SaveImages() writes it.
	void SetPreviewImage(const AuCarExpTexture* texture) { m_PreviewImage = texture; }

	//The car's bounding box only ever reaches the plugin through the preview camera
	//callback, so it is caught there and kept for the placeholder model
	void SetCarBounds(const AuCarExpVector& min, const AuCarExpVector& max);

	//Every fixture cut-out on the car lives in this one texture, a layer per channel
	void SetStampTexture(const AuCarExpTexture* texture) { m_Model.stampTexture = texture; }

	//Writes a box-shaped stand-in model plus its collider. AC will not run a car with no
	//model at all, so without this none of the physics can be driven and checked.
	void SavePlaceholderModel();

	void SaveMesh(const AuCarExpMesh* mesh, const wchar_t* name);

	//Copies one of Automation's meshes into the model that will be written at the end of
	//the export. Copies rather than keeps pointers, because how long the SDK's buffers
	//stay alive is not documented.
	void CaptureMesh(const AuCarExpMesh* mesh, const char* namePrefix);

	//One mesh of one fixture - a wing, a mirror, a light. Unlike the body these are
	//modelled about their own origin and placed by the mesh's own matrix.
	//matrixOverride is for a mesh INSTANCE, whose placement is not the one its base mesh
	//carries. Everything else passes nullptr and the mesh's own transform is used.
	void CaptureFixture(const AuCarExpMesh* mesh, const wchar_t* name,
		const float* matrixOverride = nullptr);

	//Captures one of the meshes that sits behind a checkbox, in the mesh's own space and
	//then placed by its own transform - the same route fixtures take.
	void CaptureExtraMesh(const AuCarExpMesh* mesh, const char* label);
	void CaptureExtraMeshInstance(const AuCarExpMesh* mesh, const char* label, const float* matrix);

	//The real rim, tyre and brakes for one axle, captured into both corners of it.
	void CaptureWheels(const AuCarExpWheelData& wheelData, bool isFront);

	//The exhaust LINE's points, which find the tailpipe on a car with no
	//EFT_EXHAUST fixture. Called from AddExhaust, so it has to be reachable.
	//endsInOutlet is Automation's own answer (SDK interface 32) to whether the line's last
	//point is a tailpipe or the junction where it joins another line.
	void CaptureExhaustPath(const AuCarExpArray<AuCarExpVector>& points, bool endsInOutlet);


	//Called once every path is in, because the test is whether ANOTHER path continues
	//past this one - which cannot be known while they are still arriving.
	void DropExhaustPathsEndingInsideTheSystem();

	//A car can have more exhaust TIPS than exhaust LINES, and then one tip has no pipe.
	void MirrorMissingExhaustTip();

	//What that did, for the report.
	int m_ExhaustTipsMirrored = 0;
	int m_ExhaustTipsBare = 0;
	int m_ExhaustPipesMirrored = 0;


	//The visible tailpipe, kept even when the exhaust SYSTEM is switched off
	void CaptureExhaustTip(const AuCarExpMesh* mesh,
		const AuCarExpArray<AuCarExpVector>& points);

	int m_ExhaustTipMeshes = 0;

	//Why no tip was kept, when none was. A silent nothing reads the same as a car with no
	//exhaust at all, and those two need opposite fixes.
	int m_ExhaustMeshesOffered = 0;
	float m_ExhaustNearestGap = -1.0f;
	bool m_ExhaustPathKnown = false;

	//Set from the Lua over the geometry channel. The description that says so is not visible
	//to this side at all.
	bool m_IsElectric = false;

	//EVERY file the script handed over this export, by name. Not the same as m_PendingFiles,
	//which holds only the ones held back for token resolution - see FlushPendingFiles.
	std::set<std::wstring> m_LuaFilesProduced;

	//EVERY file actually written into the car folder this export, by either half - so
	//FlushPendingFiles can remove optional files a previous export left behind.
	std::set<std::wstring> m_FilesWritten;
	void NoteWritten(const std::wstring& relative);
	bool WasWritten(const std::wstring& relative) const;

	//What the DLL is handed for fixtures BEFORE MergeParts pools them by material. Recorded
	//because the number in a fixture mesh name is not an index into anything the script can
	//see, and how many arrive is the last way to find out what it counts.
	int m_FixturePartsSeen = 0;
	int m_FixtureIndexLow = -1;
	int m_FixtureIndexHigh = -1;
	int m_FixtureIndexDistinct = 0;

	//Whether one mesh per fixture plus one more per mirrored fixture accounts for exactly
	//the meshes that arrived. Only then is the mirror flag acted on - see
	//BuildFixtureAlignment.
	bool m_AlignmentExact = false;
	int m_AlignmentMirrored = 0;

	//Whether the fixture list was matched to the meshes on POSITION rather than by walking the
	//type sequence, and how far apart the matched pairs were on average, in centimetres. The
	//residual is the template-to-mount offset and is expected to be small but not zero.
	bool m_AlignmentByPosition = false;
	float m_AlignmentResidual = 0.0f;

	//The rest of the list-to-mesh transform, for a car whose fixture list comes over tilted
	//against its meshes (a raked car - see BuildFixtureAlignment): the pitch in radians, about
	//the origin, and the fore-and-aft offset in centimetres that goes with it. Zero on a level car.
	float m_AlignmentPitch = 0.0f;
	float m_AlignmentAlong = 0.0f;

	//What that pitch moves a fixture-list point by, in metres: dy up, dz forward
	void AlignmentPitchShift(const AuCarExpVector& listPoint, float& dy, float& dz) const;

	//Metres added to both cameras' height when their fixture-list frame is not the vertices' -
	//see the note where it is set, after MergeParts
	float m_CameraDatumFix = 0.0f;

	//WHY IT COULD NOT, when it could not. Twice now the position match has quietly failed a
	//guard and fallen back to counting, producing output identical to the bug it was meant to
	//fix - once because the mesh list had already been freed, once because the index it was
	//keyed on was always -1. A fallback that does not say what stopped it costs an export
	//round-trip to diagnose, so both halves of the guard are reported as numbers.
	int m_AlignmentPlaces = 0;
	int m_AlignmentSecondPass = 0;   //pairs the looser second pass added - see BuildFixtureAlignment
	bool m_AlignmentListHasPositions = false;

	//What the match chose for one named fixture, and how close the next best was. A margin of
	//nearly nothing means the answer was a coin toss and should not read as confident.
	struct AlignPick
	{
		int mesh = -1;
		float distance = 0.0f;
		float score = 0.0f;
		float runnerUp = 0.0f;

		//The three nearest candidates by index and distance. A wrong pick and a right one that
		//had no competition look identical from the winner alone; these say whether the mesh
		//that SHOULD have won was even in the running, and at what distance.
		int nearMesh[3] = { -1, -1, -1 };
		float nearDistance[3] = { 0.0f, 0.0f, 0.0f };
	};

	std::map<int, AlignPick> m_AlignmentPicks;

	//One mesh's own placement and how far it reaches, for that match. Filled by PlaceFixtures
	//before it empties its own list, because the alignment runs long after that.
	struct MeshPlace
	{
		float x = 0.0f, y = 0.0f, z = 0.0f;
		float reach = 0.0f;
	};

	std::map<int, MeshPlace> m_MeshPlaces;

	//One line of the script's fixture list, parsed: `KIND [M] x y z`.
	struct AlignEntry
	{
		std::string kind;
		bool mirrored = false;
		bool hasPos = false;
		float x = 0.0f, y = 0.0f, z = 0.0f;
	};

	//What kind of fixture arrived at each mesh index, for aligning the two lists.
	std::map<int, std::string> m_FixtureKinds;

	//The script's fixture list, types only, in order. Aligned against m_FixtureKinds to turn a
	//`~prop:` marker's list POSITION into the mesh index it actually refers to.
	std::vector<std::string> m_FixtureTypeList;

	//Position (1-based, as a `~prop:` marker states it) -> the mesh index it refers to. Built
	//once by aligning the two lists above; see BuildFixtureAlignment.
	std::map<int, int> m_FixtureAlignment;

	void BuildFixtureAlignment();

	//Which fixture mesh the car's `~prop:...,steering,...~` marker names, as an INSTANCE index
	//matching the number in a fixture mesh name. -1 when the car declares no steering wheel.
	//Worked out on the Lua side, which is the only side that can read the description.
	int m_SteerMeshIndex = -1;
	std::string m_SteerMeshFound;

	//THE OTHER PROPS THE CAR NAMES - gauge needles and spinning parts.
	//
	//Same arrangement as the steering wheel and for the same reason: AC turns a NAMED OBJECT,
	//and an object merged into the bodywork turns the bodywork with it. Each is held out of
	//MergeParts and given the name analog_instruments.ini or extra_animations.ini points at.
	//
	//The names and channel keys live in AuExpKn5::PropSlots, shared with the writer.
	int m_PropMesh[AuExpKn5::PropSlotCount];
	std::string m_PropFound[AuExpKn5::PropSlotCount];

	//Which of the fixture's own axes each prop turns about: 1=X, 2=Y, 3=Z.
	int m_PropAxis[AuExpKn5::PropSlotCount];

	//Slots that want the OTHER side of a mirrored fixture. One list entry, two parts on the
	//car, and both of them turn - so the second slot names the same fixture and is resolved to
	//the mesh sitting where that one does with its X reflected.
	bool m_PropMirror[AuExpKn5::PropSlotCount];

	//Fixtures the car marked as mirrors by painting a panel `AC_MIRROR`. Held as list positions
	//from the script and resolved to mesh indices once the alignment exists - see
	//MirrorFixturePositions in the script and WriteMirrorsIni here.
	std::set<int> m_MirrorPositions;
	std::set<int> m_FreePositions;     //fixtures placed freely in 3D, as list positions
	std::set<int> m_MirrorFixtures;

	int MirrorOfMesh(int mesh) const;

	//One entry per mesh AddExhaust offered, so the report can say WHICH were kept rather
	//than only how many
	struct ExhaustCandidate
	{
		float minX = 0, maxX = 0, minY = 0, maxY = 0, minZ = 0, maxZ = 0;
		float gapHead = 0.0f, gapTail = 0.0f;
		unsigned int verts = 0;
		bool kept = false;
	};

	std::vector<ExhaustCandidate> m_ExhaustCandidates;
	float m_ExhaustPathHead[3] = { 0.0f, 0.0f, 0.0f };
	float m_ExhaustPathTail[3] = { 0.0f, 0.0f, 0.0f };

	//Automation's own driver and bonnet camera positions. The driver camera sits at the
	//driver's eye, which is the one piece of cockpit placement that arrives as DATA rather
	//than having to be guessed from geometry.
	void SetCameras(const AuCarExpVector& driver, float driverFov,
		const AuCarExpVector& bonnet, float bonnetFov);

	bool ExportWheels() const { return m_ExportWheels; }
	bool ExportEngine() const { return m_ExportEngine; }
	bool ExportExhaust() const { return m_ExportExhaust; }
	bool ExportBenchmarkTyre() const { return m_ExportBenchmarkTyre; }
	bool ExportChassis() const { return m_ExportChassis; }

	//Measures a tyre to find where the ground is in Automation's model space. Its lowest
	//point is the contact patch by definition, so this is a measurement rather than an
	//assumption - which is what the body's vertical placement kept getting wrong.
	void MeasureTyre(const AuCarExpMesh* mesh, float tyreDiameter, bool isFront);

	void SaveLuaFile(const wchar_t* name, const char* buffer, int bufferSize);

	//Written here rather than from the Lua, because the floor height it needs only reaches
	//the plugin through the preview camera bounding box
	void WriteCollidersIni();

	//The ground shadow's declared size. Set by WriteShadowTextures, which must therefore
	//run first - the ini and the texture describe the same quad.
	void WriteAmbientShadowsIni();

	//The car's attitude: how far the rear sits above the front, and the pass that applies it
	float RakeHeight() const;
	void RakeBody();
	void WriteLightsIni();

	//CSP lighting - beams that reach the road, indicators, reversing lights
	void WriteExtConfig();

	//Borrows driver_base_pos.knh from a car in the user's own AC install
	bool CopyDriverPose();

	//Applies one corner mesh's own matrix. Called per mesh, never per group - the hub, the
	//disc and the caliper each carry a different one.
	void TransformCornerMesh(std::vector<AuExpKn5::MeshPart>& parts, const float* matrix);

	//Moves the brake and suspension meshes from the body's space into their hub's, once the
	//track and axle positions are known. Tyres and rims are excluded by name.
	void RebaseCorners();

	//THE SUSPENSION THAT SWINGS WITH THE WHEEL, split off the assembly - see the method
	void SplitSuspensionForTravel();
	void WriteSuspensionScript();
	unsigned int m_SuspArmParts = 0;
	unsigned int m_SuspArmCorners = 0;
	float m_SuspArmReachMin = 0.0f;

	//AND THE COILOVER OUT OF THAT, so it can compress - see the method. Takes the corner's
	//swinging parts, still in the body's space, and the pivot they will turn about.
	void SplitCoilover(int corner, std::vector<AuExpKn5::MeshPart>& swings, const float pivot[3]);
	unsigned int m_CoilCorners = 0;
	unsigned int m_CoilSprings = 0;
	float m_CoilLengthMin = 0.0f;
	float m_CoilLengthMax = 0.0f;

	//The suspension arms, onto the SUSP_xx dummies rather than the spinning WHEEL_xx ones
	void CaptureSuspension(const AuCarExpWheelData& wheelData, bool isFront,
		int leftCorner, int rightCorner);

	//Automation's body is a shell with no underside, so a low camera looks straight up into
	//the cabin. This closes it off with a flat floor.
	void BuildFloorPan();

	//Told by the Lua, which is the only side that can see them
	void SetEngineLitres(float litres) { m_EngineLitres = litres; }
	void SetEngineRpmLimit(float rpm) { m_EngineRpmLimit = rpm; }
	void SetDrivetrainEfficiency(const wchar_t* text) { m_DrivetrainEfficiency = text; }
	void SetEngineTurbo(bool turbo) { m_EngineTurbo = turbo; }
	void SetEngineCylinders(int n) { m_EngineCylinders = n; }
	void SetCylindersFrom(const wchar_t* text) { m_CylindersFrom = text; }

	//How high a donor revs, from its ui_car.json torque curve - a bank has no sound above it
	float DonorMaxRpm(const std::wstring& uiCarJson);

	//Every Assetto Corsa install Steam knows about, newest first
	void FindAcRoots(std::vector<std::wstring>& roots);

	//Borrows a sound bank from a car the user already owns, and writes the GUID map that
	//points it at this car. Nothing Kunos ever ships with the exporter.
	bool CopyDonorSound();
	void SplitStampByFixtureType();
	std::wstring m_StampOffBodyNote;
	int m_FreeFixtureMeshes = 0;
	int m_StampErased = 0;
	bool IsOldRenamedBank(const std::wstring& guidsPath, const std::wstring& carName,
		const std::vector<std::wstring>& roots);
	bool WriteSilentSound();
	static bool LoadBinaryResource(int id, const void** data,
		unsigned int* size);

	//Automation's own engine audio, arriving through an entry point the SDK does not
	//declare. Writes what it is given to sfx-samples as WAV and believes nothing it has
	//not checked - see the implementation.
	void CaptureEngineSamples(const void* samples, unsigned int count);

	//Collapse detail too fine to be seen, while each part is still one fixture.
	//See the note on the implementation - the constraint is the whole trick.
	void SimplifyParts();

	//One mesh per material instead of one per fixture, so CM's LOD generator has something
	//it can actually reduce - see the note on the implementation
	void MergeParts();

	//Square holes come out square. See the note on the definition.
	void SquareUpPerforationUVs();

	//Is this material's diffuse a two-valued perforation mask rather than a picture?
	bool DiffuseIsPerforationMask(const AuCarExpTexture* texture) const;

	//Is this material's diffuse a PICTURE that must keep its own uvs? See the definition.
	bool DiffuseIsArtwork(const AuExpKn5::Material& material) const;

	//How many holes one repeat of the pattern contains, counted from the texture, so one
	//target pitch gives the same physical hole size whatever pattern a fixture uses.
	int HolesPerRepeat(const AuCarExpTexture* texture) const;

	//Set when the body bounds had to be taken from the assembled geometry because Automation
	//sent no BODY mesh. Reported, because it is not a normal export.
	bool m_ModelMeasuredFromParts = false;

	//How far a corner's brake had to be pulled in to stop it protruding past the wheel's
	//centre plane, and how many corners needed it
	float m_BrakeClampMax = 0.0f;
	int m_BrakesClamped = 0;

	int m_PerforationMeshesFixed = 0;
	float m_PerforationWorstStretch = 0.0f;

	//Tiling grains whose uvs were unusable and had to be re-projected - the wood and the lens,
	//not the grilles. Named in the report with the repeat they ended up with, because that is
	//the number worth arguing with.
	int m_GrainMeshesFixed = 0;
	std::wstring m_GrainNote;

	//Content Manager's paint shop - one entry per paint colour the car actually uses
	void WritePaintShop();

	//Tells Content Manager's LOD generator what this car is made of, so it does not have to
	//guess at the car paint or spend detail on a wishbone
	void WriteLodConfig();

	//The soft shadow AC lays on the road under a parked car. Nothing to do with the sun -
	//it is the ambient one, always there, and without it the ground under the car stays
	//lit as though the car were not blocking the sky.
	void WriteShadowTextures();

	//Files held back until the meshes arrived, then written with their @@GEO:...@@
	//placeholders filled in
	void FlushPendingFiles();

	//Stamp a folder as modified now. Overwriting files in place does not do it, so a
	//re-exported car kept the date of its first export and sorted as if it were old.
	void TouchDirectory(const wchar_t* path);

	//Whether the bank already in sfx is the silent one we wrote. A hand-placed bank is
	//protected from being overwritten; our own must not be, or one silent export sticks.
	bool IsOurSilentBank(const std::wstring& path);

	//Puts the captured fixtures onto the car. Deferred to the end of the export because
	//how their matrices are laid out has to be worked out by fitting them to the body,
	//and the body has to be complete before that can be measured.
	void PlaceFixtures();

	AuCarExpErrorCode GetExportDirectory(std::wstring& ExportDirectory) const;

	std::wstring m_ExportDirectory;
private:

	AuExpManager();
	~AuExpManager() {}

	//The manufacturer never reaches the Lua - CarInfo has no company field - but it is
	//the leading part of the name the game hands the DLL. The Lua writes a placeholder
	//naming its model, and this resolves it against the full name.
	std::string ResolveBrandTokens(const char* buffer, int bufferSize) const;

	void ReadGeometry(const std::string& text);

	void WriteExportFile(const wchar_t* name, const char* buffer, int bufferSize);

	std::string ResolveGeometryTokens(const std::string& text) const;

	//The plain @@GEO:...@@ substitution, split out so the dividing form can run first
	static std::string ResolvePlainTokens(const std::string& text,
		const std::map<std::string, std::string>& values);

	float FloorHeight() const;

	//Half the track of one axle, 0 for front and 1 for rear. The MEASURED wheel plane when
	//there is one, because Automation's reported track is narrower than the car on every
	//axle measured; its figure only as a fallback.
	float HalfTrack(int axle) const;

	//Median per-triangle UV stretch for a material, for BOTH uv sets, plus how many uv units
	//uv0 spends per metre. A pattern that comes out deformed is deformed by one of these.
	void MeasureUVStretch(int material, float& aniso0, float& aniso1, float& perMetre0) const;

	static AuExpManager* s_Instance;

	std::wstring m_CarName;

	std::wstring m_Brand;

	//The checkboxes, read once in Init. Defaults match GetRequiredBoolData, so a run that
	//somehow arrives without them behaves like the unticked case rather than dumping every
	//hidden mesh into the model.
	//[axle][side]: axle 0 is front, side 0 is left. What Automation said, and what was
	//actually applied - they differ when both of its flags agreed.
	bool m_WheelMirrorFlags[2][2] = { { false, false }, { false, false } };
	bool m_WheelMirrorUsed[2][2] = { { false, false }, { false, false } };

	AuCarExpVector m_DriverCam;
	AuCarExpVector m_BonnetCam;

	//How many parts the parking brake turns, for the report and for ext_config.ini.
	int m_HandbrakeParts = 0;

	//How many F6 cameras were written, for the report.
	int m_CameraCount = 0;

	//Whether that camera was placed from the driver's eye because the body carried none.
	mutable bool m_BonnetCamFromEye = false;
	float m_DriverFov = 60.0f;
	float m_BonnetFov = 60.0f;
	bool m_HaveCameras = false;

	//[0] brake meshes, [1] head light meshes - for the report
	//brake meshes, head meshes, csp head lamps, indicators, reversing
	unsigned int m_LightCounts[5] = { 0, 0, 0, 0, 0 };

	//Which car the driver pose came from, for the report
	std::wstring m_DriverPoseSource;
	//1 this car's installed pose kept, 2 a base-game car, 3 any other car, 0 none
	int m_DriverPoseHow = 0;

	bool m_ExportWheels = true;
	bool m_ExportEngine = false;
	bool m_ExportExhaust = false;

	//OFF by default, and the reason is the AI rather than the tyre. CSP picks an AI car's
	//compound at random from what the car offers, so a benchmark tyre shipped with every
	//car put half a twelve-car field on it. A compound the car does not carry cannot be
	//picked, which is the only version of this that does not depend on AC's selection
	//logic - something already misread once here.
	bool m_ExportBenchmarkTyre = false;
	bool m_ExportChassis = false;
	bool m_ExportTwoSided = true;
	bool m_ExportFloorPan = true;
	bool m_ExportBrakes = true;
	bool m_ExportSuspension = true;

	//Off unless asked. Automation models no occupant, so the driver is a borrowed pose that
	//has to be corrected by hand more often than not - see the note on CopyDriverPose.
	bool m_ExportDriver = false;
	bool m_MetalInPaintShop = true;

	//Vertex ambient occlusion for CSP, baked from the finished model.kn5 - see VaoBake.h
	bool m_BakeVertexAO = true;
	bool m_VaoRan = false;
	AuExpVao::Result m_Vao;

	const AuCarExpTexture* m_PreviewImage = nullptr;

	AuExpKn5::Bounds m_CarBounds;

	//Handed over by the Lua through a private file, because the model writer otherwise
	//only ever sees a bounding box
	AuExpKn5::Geometry m_Geometry;

	AuExpKn5::Model m_Model;

	//What the floor pan came out as, for the report
	int m_FloorPanQuads = 0;
	float m_FloorPanY = 0.0f;

	//Brake and suspension counts, and whether Automation asked for the suspension to be
	//mirrored - all for the report, so an empty result is never ambiguous
	int m_BrakeChunks = 0;
	int m_DiscChunks = 0;
	int m_SuspChunks = 0;
	bool m_SuspMirrorFlag[2] = { false, false };
	//Counted separately because the two halves are moved for DIFFERENT reasons: suspension
	//is shifted into the body's space and left there, brakes are anchored on their own hub
	//How far the rim had to move to sit concentric with its tyre
	//What the tyre and rim MATRICES say, per axle, so the true wheel plane can be read off
	//the report instead of inferred. x, y, z in metres.
	float m_TyreMatrix[2][3] = { { 0, 0, 0 }, { 0, 0, 0 } };
	float m_RimMatrix[2][3] = { { 0, 0, 0 }, { 0, 0, 0 } };
	float m_TyreWidthSdk[2] = { 0.0f, 0.0f };
	bool m_WheelMatrixKnown[2] = { false, false };

	//One disc mesh name per corner, for brakes.ini's [DISCS_GRAPHICS]
	std::string m_DiscMeshName[4];

	float m_RimShift[2] = { 0.0f, 0.0f };
	float m_RimShiftX[2] = { 0.0f, 0.0f };
	bool m_RimShiftKnown[2] = { false, false };

	int m_SuspMoved = 0;
	int m_BrakesAnchored = 0;

	//Second-of-a-pair triangles removed because an identical face was already there
	int m_CoincidentDropped = 0;

	int m_PaintShopEntries = 0;

	int m_LodConfigPaint = 0;
	int m_LodConfigStickers = 0;

	int m_MergedBefore = 0;
	int m_MergedAfter = 0;

	std::wstring m_SoundDonor;
	bool m_SoundSilent = false;
	size_t m_SoundGuidsPatched = 0;
	bool m_KeptSoundScript = false;
	int m_SoundEvents = 0;
	bool m_SoundMapOwn = false;
	bool m_SoundReplacedOld = false;
	bool m_SoundKept = false;

	//What the user typed in the Steering Lock box, or 0 for "work it out"
	float m_SteerLock = 0.0f;

	//What the tyre matrices said the wheelbase was, the band it was judged against, and
	//whether it won. Kept for the report: a rejected measurement used to vanish silently.
	float m_WheelbaseMeasured = 0.0f;
	bool m_WheelbaseTaken = false;

	//Finest surface detail worth keeping, in METRES. Anything smaller is welded away by
	//SimplifyParts. Zero switches that off entirely.
	float m_MeshDetail = 0.002f;

	//Engine capacity in litres, from the Lua - picks the shortlist of banks to borrow from
	float m_EngineLitres = 0.0f;

	//And the limiter, which decides the shortlist - a bank has no sound above its own top
	float m_EngineRpmLimit = 0.0f;
	bool m_EngineTurbo = false;
	int m_EngineCylinders = 0;
	std::wstring m_CylindersFrom;

	//Typed in by the user; empty means work it out
	std::wstring m_SoundDonorAsked;
	std::wstring m_DonorReason;
	std::wstring m_DonorRefused;
	float m_DonorRpm = 0.0f;
	bool m_SoundRpmShort = false;

	//What arrived on AddEngineSamples, for the report
	int m_SamplesOffered = 0;
	int m_SamplesWritten = 0;
	unsigned int m_SampleRate = 0;
	double m_SampleSeconds = 0.0;
	std::string m_SampleLayout = "not called";

	//Triangles either side of SimplifyParts, for the report
	unsigned int m_SimplifyBefore = 0;
	unsigned int m_SimplifyAfter = 0;

	//Triangles left untouched because the fixture is one whose detail IS the point - see
	//IsDetailCritical. `m_SimplifyAll` is the escape hatch: a `!` after the mesh detail figure.
	unsigned int m_SimplifyProtected = 0;

	//Collapses refused because they would have pushed a vertex off its own surface - see the
	//z-fighting note in SimplifyParts.
	unsigned int m_SimplifyHeld = 0;
	bool m_SimplifyAll = false;

	//Engine, exhaust and chassis, counted before the merge takes their names away
	unsigned int m_ExtraChunks[3] = { 0, 0, 0 };
	unsigned int m_ExtraVerts[3] = { 0, 0, 0 };

	//How far the brake assembly had to move to sit on the wheel centre. Large numbers here
	//mean Automation's matrix put it somewhere odd, which is worth seeing.
	float m_BrakeAnchorX = 0.0f, m_BrakeAnchorY = 0.0f, m_BrakeAnchorZ = 0.0f;

	//The brake hub's height per axle, which is the best ground datum the car offers
	float m_BrakeHubY[2] = { 0.0f, 0.0f };
	float m_BrakeHubX[2] = { 0.0f, 0.0f };
	float m_BrakeInboardShift = 0.0f;

	//How far the worst rotor had to move to sit on the axle it spins about - see RebaseCorners
	float m_DiscRecentred = 0.0f;
	unsigned int m_DiscsRecentred = 0;

	//The calipers opened to fit their discs - see RebaseCorners
	unsigned int m_CalipersOpened = 0;
	float m_CaliperOpenInboard = 0.0f;
	float m_CaliperOpenOutboard = 0.0f;
	unsigned int m_CaliperFacesDropped = 0;
	bool m_BrakeHubKnown[2] = { false, false };
	bool m_GroundFromHub = false;
	bool m_GroundFromHubMatrix = false;

	//The tyre matrix is the only datum source present on EVERY car - no brake meshes with
	//custom suspension, and one car arrived with no body mesh either.
	bool m_GroundFromTyreMatrix = false;

	//[axle][0 = brake hub, 1 = suspension, 2 = disc, 3 = caliper]. The hub and the
	//suspension are here because one placed correctly and the other did not, and having the
	//two matrices side by side is what settled it. The disc and the caliper joined them when
	//a caliper came through the rim and the report could not say whether it was Automation's
	//size or our placement.
	//4 = tyre, 5 = rim. Those two are used exactly as Automation delivers them and their
	//matrices are read for the translation alone, so a SCALE hiding in one would never show
	//up anywhere - which is what a wheel of the right diameter and the wrong depth looks like.
	//What the VERTICES actually measure, as captured, before anything is done to them.
	//GetMin/GetMax is a claim; this is the thing itself, and on the rim the two disagree.
	float m_CornerVertMin[2][6][3] = {};
	float m_CornerVertMax[2][6][3] = {};
	bool m_CornerVertKnown[2][6] = {};

	float m_CornerMatrix[2][6][16] = {};
	float m_CornerRawMin[2][6][3] = {};
	float m_CornerRawMax[2][6][3] = {};
	bool m_CornerMatrixKnown[2][6] = {};

	//What the body mesh actually measured, so its vertical datum can be checked
	bool m_ModelMeasured = false;
	float m_ModelMinY = 0.0f, m_ModelMaxY = 0.0f, m_ModelMinZ = 0.0f, m_ModelMaxZ = 0.0f;
	float m_ModelMinX = 0.0f, m_ModelMaxX = 0.0f;

	std::vector<std::pair<std::wstring, std::string>> m_PendingFiles;

	unsigned int m_FixtureCount = 0;

	//THE SDK CALLS AddFixtureMeshes "a (single) fixture" AND IT IS NOT ONE. Grouping by call was
	//tried on the strength of that wording: every call on both test cars carried exactly one
	//mesh, the in-group index came out 0 on every name, and the Rolypoly's 571 stayed 571. So
	//Automation calls it once per MESH and the call order carries no fixture boundaries. There
	//is nothing in this API that says which meshes belong to one fixture - which is why a
	//marker's list position has to be resolved by WHERE the fixture sits.

	//How many triangles the collision shell came out at, for the report. The installed
	//fleet's median is 96 and its p90 176, so a number far outside that is worth a look.
	int m_ColliderTriangles = 0;

	//Tank capacity in litres, as typed on the exporter page. Automation models neither the
	//capacity nor the tank's position, so this is the owner's number rather than a measurement.
	float m_FuelTankLitres = 75.0f;

	//AC's litres per real litre of what this car burns - see FuelProperties in the script
	float m_FuelVolumeScale = 1.0f;

	//How the driver was hidden, for the report - the two routes behave very differently.
	std::wstring m_DriverHiddenBy;

	//An axle whose tyre matrix puts the wheel on the CENTRELINE - a three-wheeler. AC has no
	//three-wheel support, so the pair simply overlaps; see the plane guard for the measurement.
	bool m_SingleWheelAxle[2] = { false, false };

	//Automation's own answer for where each wheel sits, and whether it vouched for what was
	//measured - both for the report, which is where a track that looks wrong gets diagnosed.
	float m_WheelPlaneExpect[2] = { 0.0f, 0.0f };
	bool m_WheelPlaneVouched[2] = { false, false };

	//The floor pan against the lowest fixture. Their difference is the mudflap question.
	float m_FloorShell = 0.0f;
	float m_FloorParts = 0.0f;
	bool m_FloorShellKnown = false;

	//The body's own placement, which everything placed by its matrix is rebased by so that
	//it lands in the body's raw space - the space the ground correction is calibrated on
	float m_BodyOffsetX = 0.0f, m_BodyOffsetY = 0.0f, m_BodyOffsetZ = 0.0f;

	float m_ShadowQuadX = 0.0f, m_ShadowQuadZ = 0.0f;

	//Each axle's tyre radius as MEASURED off its mesh, indexed front, rear. Automation
	//reports one radius for the whole car and it is wrong on a staggered one.
	float m_TyreMeshRadius[2] = { 0.0f, 0.0f };

	//And the RIM's, measured the same way. Automation states a rim SIZE in inches, which is
	//the nominal bead diameter and not what the mesh actually is.
	float m_RimMeshRadius[2] = { 0.0f, 0.0f };

	//Automation's rake sliders, -999 when the table was not found at all.
	float m_RakeFront = -999.0f, m_RakeRear = -999.0f;

	//The angle actually applied to the body, for the report
	float m_RakeApplied = 0.0f;

	//The slider rake in metres, scaled by the Lua - see RakeSliderHeight there
	float m_RakeSliderHeight = 0.0f;

	//The whole of it, not just the translation. Only the translation is ever USED, which is
	//correct if and only if the other nine numbers are the identity - so they get reported
	//rather than assumed.
	float m_BodyMatrix[16] = { 0.0f };
	bool m_BodyMatrixKnown = false;

	//How many meshes arrived under a BODY prefix. The extents are taken from the first and
	//the offset from the last, so anything above one means those two disagree.
	int m_BodyMeshCount = 0;

	//The body's rotation and scale, undone. Points come back through the inverse and normals
	//through the transpose; both are the identity when the body is placed by a plain
	//translation, which is the ordinary case.
	float m_BodyInv[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
	float m_BodyNrm[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
	bool m_BodyRotated = false;

	//Largest departure of the body's 3x3 from the identity, for the report
	float m_BodyRotWorst = 0.0f;

	//Takes a point that has already had the body's translation subtracted and undoes the
	//rest of the body's placement. Unit-agnostic, so it serves both the centimetre and the
	//metre callers.
	void BodyUnrotate(float& x, float& y, float& z) const;
	void BodyUnrotateNormal(float& x, float& y, float& z) const;

	//A fixture as captured: its chunks are still in the fixture's own local space, and
	//this is the matrix that puts them on the car
	struct PendingFixture
	{
		size_t firstPart = 0, endPart = 0;
		float matrix[16];
		std::string label;

		//THE NUMBER IN THE MESH NAME. `label` is only the sanitised TYPE - the instance number
		//lives in the prefix - so parsing the label for it always came back -1, which left the
		//placement map empty and the position match unable to run at all.
		int meshIndex = -1;

		//Half the diagonal of THIS mesh's own bounding box, in centimetres. Not taken from
		//m_FixtureBounds, which keeps one box per TYPE and would give every 3D fixture on the
		//car the size of whichever one arrived first.
		float reach = 0.0f;
	};

	std::vector<PendingFixture> m_PendingFixtures;

	//Which reading of the placement matrices won the fit, for the report
	std::string m_PlacementChoice;

	//Where each kind of fixture actually landed, for the report
	struct FixtureBounds
	{
		float minX = 0, maxX = 0, minY = 0, maxY = 0, minZ = 0, maxZ = 0;
		unsigned int meshes = 0;
		bool any = false;

		//The mesh as it ARRIVES, before any placement. If a fixture turns up already the
		//size and shape it ends up on the car, Automation conformed it before export and
		//the matrix must not be re-applied. If it turns up as a small template, the matrix
		//is doing the work. The two cases need opposite handling and look alike once placed.
		float rawMinX = 0, rawMaxX = 0, rawMinY = 0, rawMaxY = 0, rawMinZ = 0, rawMaxZ = 0;
		bool rawAny = false;
	};

	std::map<std::string, FixtureBounds> m_FixtureBounds;

	//Every aero device on the car, ONE ENTRY PER FIXTURE - not one per kind.
	//
	//m_FixtureBounds above unions every instance of a kind into a single box, which is fine
	//for a report and useless for aero: a car with a canard on the nose and a wing on the
	//tail would give one box spanning the whole car and a "centre" somewhere over the roof.
	//There is no limit on how many wings someone can bolt on, so each is kept on its own and
	//they are grouped by which half of the car they sit in.
	struct AeroDevice
	{
		float minX = 0, maxX = 0, minY = 0, maxY = 0, minZ = 0, maxZ = 0;

		//Which kind of fixture this box came from, so the report can tell a lip from a wing
		std::string label;

		//WHICH WAY THE PIPE POINTS, in AC's space, for an exhaust. Measured, not assumed:
		//flames.ini used to say "straight back" for every car, which is right for a rear tip
		//and fires a side pipe's flame into the rear tyre from 27 cm away.
		float dirX = 0.0f, dirY = 0.0f, dirZ = -1.0f;
		bool dirKnown = false;
	};

	std::vector<AeroDevice> m_AeroDevices;

	//Every exhaust fixture, one box each, for data/flames.ini. Same reasoning as the aero
	//devices: a car with a pipe each side would give one union box centred between them,
	//and the flame would come out of the number plate.
	std::vector<AeroDevice> m_ExhaustTips;

	//The END of each exhaust LINE, taken from the path AddExhaust hands over. Used only when
	//no EFT_EXHAUST fixture exists - a car can have pipes without having that fixture.
	std::vector<AeroDevice> m_ExhaustPathTips;

	//One entry per path, xyz triples in metres, aligned index-for-index with the tips
	//above. Kept as the PATHS rather than the meshes because the meshes are behind the
	//export-exhaust checkbox and these are not.
	std::vector<std::vector<float> > m_ExhaustPaths;

	//Aligned with the two above: did Automation say this line ends at a tip?
	std::vector<bool> m_ExhaustPathOutlet;

	//For the report - how many paths ended inside the system and were dropped, and whether
	//Automation's flag decided it or the geometric test had to
	int m_ExhaustPathsDropped = 0;
	bool m_ExhaustDroppedByFlag = false;


	//The shift lights and dash screen Automation's race interiors carry
	void WriteDigitalInstruments();

	int m_DashLeds = 0;
	bool m_DashScreen = false;

	//The instrument panel itself, and the canvas CSP paints onto it
	void MeasureDashScreen(int part);
	static std::string ScreenMaterialBase(const std::string& name);
	void WriteDashScreen();

	//The warning lamps Automation's modular dash carries, driven from the car's own state
	void WriteTellTales();
	void WriteHandbrakeParts();
	void WriteCameras();
	std::vector<std::string> m_TellTales;
	unsigned int m_TellTalesUnknown = 0;


	std::string m_ScreenMesh;

	//EVERY mesh wearing the dash's material, each one sampling its own corner of the same
	//canvas - a whole panel, or the split pieces some dashes are built from
	std::vector<std::string> m_ScreenMeshes;

	//ONE ENTRY PER DASH PANEL, each a comma-joined mesh list - see where they are grouped.
	//A car with two instrument panels gets two scriptable displays; the first is the main one,
	//which is also what m_ScreenMesh holds.
	std::vector<std::string> m_ScreenPanels;
	int m_ScreenW = 0;
	int m_ScreenH = 0;

	//The shared flame textures, without which a car that has flames.ini crashes the game
	bool CopyFlameTextures();

	//The file that makes those flames count as the second version
	void WriteFlamePresets();

	//The live reflections, and every mesh that was considered for one
	void ResolveMirrorFixtures();
	//EVERY PAINT'S FLAKE, keyed by the tint its materials wear - see PaintFlakes in the script.
	//Applied to the materials after the merge, because a material is the only thing this side
	//knows about; Automation's paints never reach it.
	std::map<unsigned int, float> m_PaintFlakes;
	void ApplyPaintFlakes();
	unsigned int m_PaintFlakesApplied = 0;

	//AND EVERY PAINT'S SHINE AND ROUGHNESS, keyed the same way - see PaintShine in the script
	std::map<unsigned int, float> m_PaintShine;
	std::map<unsigned int, float> m_PaintRough;

	//How many meshes make up the cabin - the rain is told to leave them alone
	unsigned int m_InteriorMeshes = 0;

	void ChooseMirrors();
	void LayMirrorUVs(AuExpKn5::MeshPart& part, float centreX);
	void WriteMirrorsIni();
	std::vector<std::string> m_MirrorMeshes;

	//CSP's Android Auto head unit, on the fixture the car painted `AC_INFO`. The positions come
	//from the script like the mirrors'; SetupInfotainment picks the screen mesh and re-maps it
	//before the model is written, and WriteExtConfig names it afterwards.
	std::set<int> m_InfoPositions;
	int m_InfoW = 0;
	int m_InfoH = 0;
	std::string m_InfoReport;
	void SetupInfotainment();

	int m_MirrorCount = 0;
	std::vector<std::string> m_MirrorCandidates;

	std::wstring m_FlameTextureSource;
	unsigned long long m_FlameTextureBytes = 0;

	//What Automation says reaches the road, for the report
	std::wstring m_DrivetrainEfficiency;

	//CSP's backfire flames, written from those boxes
	void WriteFlamesIni();

	int m_FlameCount = 0;
	bool m_FlamesFromPath = false;

	//Where each flame ended up pointing and whether it had to be steered off a wheel, so the
	//report can be checked against the car rather than taken on trust
	std::wstring m_FlameNote;

	//One raw matrix per kind of fixture, so the convention can be worked out from real
	//numbers rather than guessed if the fitting picks wrongly
	std::map<std::string, std::vector<float> > m_FixtureMatrixSample;

	//The front tyre, in the same space as the body
	bool m_TyreMeasured = false;
	float m_TyreMinY = 0.0f, m_TyreMaxY = 0.0f, m_TyreDiameter = 0.0f;


	std::vector<const AuCarExpTexture*> m_AllImages;

	std::map<std::wstring, int> m_MeshNameCounts;
};


